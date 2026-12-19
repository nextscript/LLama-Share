#include "hostsession.h"

#include "transfermanager.h"

#include <QJsonArray>

#include <algorithm>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

HostSession::HostSession(QObject *parent) : QObject(parent), m_transfers(new TransferManager(this))
{
    connect(&m_signaling, &SignalingClient::connected, this, [this] {
        // A service from 0.1.0 ignores the new fields and answers without "multi".
        QJsonObject hello{{u"t"_s, u"host"_s}, {u"v"_s, 1}, {u"multi"_s, true}, {u"maxGuests"_s, m_config.maxGuests}};
        if (!m_config.signalingSecret.isEmpty())
            hello.insert(u"secret"_s, m_config.signalingSecret);
        if (!m_resume.isEmpty()) {
            hello.insert(u"share"_s, m_share);
            hello.insert(u"resume"_s, m_resume);
        }
        m_signaling.send(hello);
    });
    connect(&m_signaling, &SignalingClient::received, this, &HostSession::handleSignaling);
    connect(&m_signaling, &SignalingClient::closed, this, &HostSession::signalingClosed);
    connect(&m_scheduler, &InferenceScheduler::changed, this, &HostSession::changed);
    m_reconnect.setSingleShot(true);
    connect(&m_reconnect, &QTimer::timeout, this, &HostSession::connectSignaling);
    m_serverTimer.setInterval(10s);
    connect(&m_serverTimer, &QTimer::timeout, this, &HostSession::housekeeping);
}

HostSession::~HostSession()
{
    blockSignals(true);
    m_scheduler.disconnect(this);
    qDeleteAll(std::exchange(m_guests, {}));
}

void HostSession::start(const HostConfig &config)
{
    if (m_state == State::Starting || m_state == State::Active)
        return;
    m_config = config;
    m_config.maxGuests = qMax(1, config.maxGuests);
    m_server.configure(config.serverUrl, config.apiKey);
    m_probe.configure(config.serverUrl, config.apiKey);
    m_serverReachable = true;
    m_multi = true;
    m_share.clear();
    m_resume.clear();
    m_invitations.clear();
    m_reconnectDelay = 1000;
    m_state = State::Starting;
    setQueueLimits(config.limits.maxActive, config.limits.maxQueued, config.limits.maxQueuedTotal); // may already report a change
    connectSignaling();
    Q_EMIT changed();
}

void HostSession::connectSignaling()
{
    m_signaling.open(m_config.signalingConnectUrl.isEmpty() ? m_config.signalingUrl : m_config.signalingConnectUrl);
}

void HostSession::stop()
{
    if (m_state != State::Starting && m_state != State::Active)
        return;
    m_state = State::Ended;
    m_reconnect.stop();
    m_serverTimer.stop();
    leaveSignaling();
    const QList<GuestContext *> guests = m_guests;
    for (GuestContext *guest : guests) {
        guest->disconnect(this);
        guest->disconnectPeer(u"The host has stopped sharing."_s, GuestContext::Farewell::Ended);
        removeGuest(guest);
    }
    Q_EMIT changed();
}

// Deletes the room on the service along with open invitations and reconnect rights.
void HostSession::leaveSignaling()
{
    m_invitations.clear();
    m_hosted = false;
    m_share.clear();
    m_resume.clear();
    m_signaling.send({{u"t"_s, u"revoke"_s}});
    if (m_multi)
        m_signaling.send({{u"t"_s, u"end"_s}});
    m_signaling.flushAndClose();
}

void HostSession::moveSignaling(const QUrl &url, const QUrl &connectUrl)
{
    if (m_state != State::Active)
        return;
    leaveSignaling();
    m_config.signalingUrl = url;
    m_config.signalingConnectUrl = connectUrl;
    m_multi = true;
    m_reconnectDelay = 1000;
    m_reconnect.stop();
    // The close of the old connection must be out before the socket is reused.
    QTimer::singleShot(0, this, [this, url] {
        if (m_state == State::Active && m_config.signalingUrl == url)
            connectSignaling();
    });
    Q_EMIT changed();
}

void HostSession::setMaxGuests(int count)
{
    m_config.maxGuests = qMax(1, count);
    if (m_hosted && m_multi)
        m_signaling.send({{u"t"_s, u"limit"_s}, {u"max"_s, m_config.maxGuests}});
    Q_EMIT changed();
}

void HostSession::setQueueLimits(int maxActive, int maxQueuedPerGuest, int maxQueuedTotal)
{
    m_scheduler.setLimits({maxActive, maxQueuedPerGuest, maxQueuedTotal, m_config.limits.queueTimeoutSeconds});
}

GuestContext *HostSession::guest(const QString &id) const
{
    const auto it = std::find_if(m_guests.begin(), m_guests.end(), [&](auto *g) { return g->id() == id; });
    return it == m_guests.end() ? nullptr : *it;
}

int HostSession::connectedGuests() const
{
    return int(std::count_if(m_guests.begin(), m_guests.end(),
                             [](auto *g) { return g->state() == GuestContext::State::Connected; }));
}

int HostSession::usedSlots() const
{
    return int(std::count_if(m_guests.begin(), m_guests.end(), [](auto *g) { return g->holdsSlot(); }));
}

void HostSession::disconnectGuest(const QString &id)
{
    if (GuestContext *context = guest(id)) {
        context->disconnectPeer(u"The host has disconnected you."_s, GuestContext::Farewell::Paused);
        if (!context->canReconnect())
            removeGuest(context);
        Q_EMIT changed();
    }
}

void HostSession::revokeGuest(const QString &id)
{
    if (GuestContext *context = guest(id)) {
        // Block first, so that a fast reconnect has no chance.
        m_signaling.send({{u"t"_s, u"kick"_s}, {u"guest"_s, id}});
        context->credentials.clear();
        context->disconnect(this);
        context->disconnectPeer(u"The host has revoked your access."_s, GuestContext::Farewell::Revoked);
        removeGuest(context);
        Q_EMIT changed();
    }
}

void HostSession::requestInvitation()
{
    if (m_state != State::Active)
        return;
    if (!m_hosted) {
        Q_EMIT notice(u"The signaling service is currently not connected."_s);
        return;
    }
    if (!m_multi) {
        // The old service only knows one guest and does not say which invitation was used.
        if (usedSlots() > 0) {
            Q_EMIT notice(u"This signaling service only supports one guest. Please update it."_s);
            return;
        }
        if (!m_invitations.isEmpty()) {
            const PendingInvitation &open = m_invitations.first();
            if (!open.expires.isValid())
                return; // already requested
            if (QDateTime::currentDateTimeUtc().addSecs(15) < open.expires) {
                Q_EMIT invitationReady(open.invitation.toLink(), open.expires);
                return;
            }
            m_invitations.clear();
        }
    }
    const Invitation invitation = Invitation::create(m_config.signalingUrl);
    m_invitations.insert(invitation.tokenHash(), {invitation, {}});
    m_signaling.send({{u"t"_s, u"invite"_s},
                      {u"hash"_s, QString::fromLatin1(invitation.tokenHash())},
                      {u"ttl"_s, m_config.inviteTtlSeconds}});
}

void HostSession::revokeInvitation(const QByteArray &id)
{
    if (!m_invitations.remove(id))
        return;
    m_signaling.send({{u"t"_s, u"revoke"_s}, {u"hash"_s, QString::fromLatin1(id)}});
    Q_EMIT changed();
}

QList<HostSession::OpenInvitation> HostSession::invitations() const
{
    QList<OpenInvitation> result;
    for (auto it = m_invitations.begin(); it != m_invitations.end(); ++it) {
        if (it->expires > QDateTime::currentDateTimeUtc())
            result.append({it.key(), it->invitation.toLink(), it->expires});
    }
    std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) { return a.expires < b.expires; });
    return result;
}

void HostSession::handleSignaling(const QString &type, const QJsonObject &message)
{
    if (type == "hosted"_L1) {
        hosted(message);
    } else if (type == "invited"_L1) {
        auto it = m_invitations.find(message["hash"_L1].toString().toLatin1());
        if (it == m_invitations.end() && !m_multi)
            it = m_invitations.begin();
        if (it == m_invitations.end() || it->expires.isValid())
            return;
        it->expires = QDateTime::currentDateTimeUtc().addSecs(message["ttl"_L1].toInt());
        Q_EMIT invitationReady(it->invitation.toLink(), it->expires);
        Q_EMIT changed();
    } else if (type == "guest"_L1) {
        guestArrived(message);
    } else if (type == "signal"_L1 || type == "guest-left"_L1) {
        GuestContext *context = m_multi ? guest(message["guest"_L1].toString()) : m_guests.value(0);
        if (!context)
            return;
        const quint32 generation = m_multi ? quint32(message["gen"_L1].toInteger()) : context->generation();
        if (type == "signal"_L1)
            context->handleSignal(generation, message["d"_L1].toObject());
        else
            context->handshakeAborted(generation);
    } else if (type == "error"_L1) {
        if (message["code"_L1] == "resume_invalid"_L1) {
            // The service has restarted or we were away for too long: register as a new share.
            m_share.clear();
            m_resume.clear();
            m_invitations.clear();
            return; // the service closes the connection, signalingClosed() continues
        }
        m_invitations.removeIf([](const auto &it) { return !it.value().expires.isValid(); });
        Q_EMIT notice(message["message"_L1].toString());
        if (m_state == State::Starting) {
            m_signaling.flushAndClose();
            m_state = State::Idle;
        }
        Q_EMIT changed();
    }
}

void HostSession::hosted(const QJsonObject &message)
{
    const QString oldShare = m_share;
    m_multi = message["multi"_L1].toBool();
    m_share = message["share"_L1].toString();
    m_resume = message["resume"_L1].toString();
    m_hosted = true;
    m_signalingProblem.clear();
    m_reconnectDelay = 1000;
    if (m_state == State::Starting) {
        m_state = State::Active;
        m_serverTimer.start();
        housekeeping();
        if (!m_multi)
            Q_EMIT notice(u"The signaling service is an older version: only one guest and no automatic reconnect."_s);
    } else if (m_multi) {
        const bool sameRoom = !oldShare.isEmpty() && oldShare == m_share;
        const QList<GuestContext *> guests = m_guests;
        for (GuestContext *guest : guests) {
            if (sameRoom) {
                publishCredentials(guest);
            } else if (guest->state() == GuestContext::State::Connected) {
                // The old access belongs to the old room. The new one goes over the existing connection.
                guest->credentials.clear();
                guest->m_canReconnect = false;
                if (m_config.allowReconnect)
                    issueCredential(guest);
            } else {
                removeGuest(guest); // only has the old access and can no longer find us
            }
        }
        QJsonArray held;
        for (const GuestContext *guest : std::as_const(m_guests)) {
            if (guest->holdsSlot())
                held.append(guest->id());
        }
        m_signaling.send({{u"t"_s, u"slots"_s}, {u"guests"_s, held}});
        m_signaling.send({{u"t"_s, u"limit"_s}, {u"max"_s, m_config.maxGuests}});
    }
    Q_EMIT changed();
}

void HostSession::guestArrived(const QJsonObject &message)
{
    if (m_state != State::Active)
        return;
    IceConfig ice = m_config.ice;
    ice.addServers(message["ice"_L1].toArray());
    const QString id = m_multi ? message["guest"_L1].toString() : QString::fromLatin1(randomToken(16).toHex().left(32));
    const quint32 generation = m_multi ? quint32(message["gen"_L1].toInteger()) : 1;

    const QByteArray credentialHash = message["credential"_L1].toString().toLatin1();
    if (credentialHash.isEmpty()) {
        auto it = m_invitations.find(message["hash"_L1].toString().toLatin1());
        if (it == m_invitations.end() && !m_multi)
            it = m_invitations.begin();
        if (it == m_invitations.end() || guest(id) || (!m_multi && !m_guests.isEmpty())) {
            m_signaling.send({{u"t"_s, u"kick"_s}, {u"guest"_s, id}});
            return;
        }
        const QByteArray key = it->invitation.key;
        m_invitations.erase(it); // used up
        addGuest(id)->connectPeer(key, ice, generation, {});
        return;
    }

    GuestContext *context = guest(id);
    const ReconnectCredential *credential = nullptr;
    if (context) {
        for (const ReconnectCredential &candidate : std::as_const(context->credentials)) {
            if (candidate.isValid() && candidate.tokenHash() == credentialHash)
                credential = &candidate;
        }
    }
    const QByteArray guestNonce = message["nonce"_L1].toString().toLatin1();
    if (!credential || guestNonce.size() < 22 || generation <= context->generation()) {
        m_signaling.send({{u"t"_s, u"refuse"_s}, {u"guest"_s, id}, {u"gen"_s, qint64(generation)},
                          {u"held"_s, context && context->holdsSlot()}});
        return;
    }
    const QByteArray hostNonce = randomToken();
    context->connectPeer(credential->connectionKey(generation, guestNonce, hostNonce), ice, generation, hostNonce);
}

GuestContext *HostSession::addGuest(const QString &id)
{
    GuestContext::Services services;
    services.server = &m_server;
    services.scheduler = &m_scheduler;
    services.mcp = m_config.shareMcp ? m_mcp : nullptr;
    services.transfers = m_config.shareFiles ? m_transfers : nullptr;
    services.model = m_config.model;
    services.limits = m_config.limits;
    services.guestKey = m_config.guestKey;
    auto *guest = new GuestContext(id, services, this);
    guest->m_reserveSeconds = m_config.reserveSeconds;
    m_guests.append(guest);

    connect(guest, &GuestContext::changed, this, &HostSession::changed);
    connect(guest, &GuestContext::notice, this, &HostSession::notice);
    connect(guest, &GuestContext::signalReady, this, [this, guest](quint32 generation, const QJsonObject &data) {
        QJsonObject message{{u"t"_s, u"signal"_s}, {u"d"_s, data}};
        if (m_multi) {
            message.insert(u"guest"_s, guest->id());
            message.insert(u"gen"_s, qint64(generation));
        }
        m_signaling.send(message);
    });
    connect(guest, &GuestContext::ready, this, [this, guest] {
        if (m_multi && m_config.allowReconnect)
            issueCredential(guest);
    });
    connect(guest, &GuestContext::credentialAccepted, this, [this, guest] { publishCredentials(guest); });
    connect(guest, &GuestContext::slotLost, this, [this, guest] {
        if (m_multi)
            m_signaling.send({{u"t"_s, u"release"_s}, {u"guest"_s, guest->id()}});
    });
    connect(guest, &GuestContext::gone, this, [this, guest](const QString &reason) {
        if (!reason.isEmpty())
            Q_EMIT notice(reason);
        removeGuest(guest);
        Q_EMIT changed();
    });
    return guest;
}

void HostSession::removeGuest(GuestContext *guest)
{
    if (!m_guests.removeOne(guest))
        return;
    if (m_multi)
        m_signaling.send({{u"t"_s, u"kick"_s}, {u"guest"_s, guest->id()}});
    else
        m_signaling.send({{u"t"_s, u"kick"_s}});
    guest->disconnect(this);
    guest->deleteLater(); // the call may come from one of its signals
}

void HostSession::issueCredential(GuestContext *guest)
{
    ReconnectCredential credential;
    credential.share = m_share;
    credential.guest = guest->id();
    credential.signalingUrl = m_config.signalingUrl;
    credential.secret = randomToken();
    credential.expires = QDateTime::currentDateTimeUtc().addSecs(m_config.credentialHours * 3600LL);
    // The previous one stays valid until the guest has confirmed the new one. Otherwise an
    // interruption at the wrong moment would lock it out.
    while (guest->credentials.size() > 1)
        guest->credentials.removeFirst();
    guest->credentials.append(credential);
    publishCredentials(guest);
    guest->sendCredential(credential);
}

void HostSession::publishCredentials(const GuestContext *guest)
{
    QJsonArray hashes;
    for (const ReconnectCredential &credential : guest->credentials)
        hashes.append(QString::fromLatin1(credential.tokenHash()));
    m_signaling.send({{u"t"_s, u"credential"_s}, {u"guest"_s, guest->id()},
                      {u"gen"_s, qint64(guest->generation())}, {u"hashes"_s, hashes}});
}

void HostSession::signalingClosed(const QString &reason)
{
    m_hosted = false;
    m_signalingProblem = reason;
    if (m_state == State::Starting) {
        m_state = State::Idle;
        Q_EMIT notice(reason);
    } else if (m_state == State::Active) {
        // Existing peer connections keep running. Only new ones need the service.
        // Our room waits for us there, including its invitations. The old service forgets them.
        if (!m_multi)
            m_invitations.clear();
        m_reconnect.start(m_reconnectDelay);
        m_reconnectDelay = qMin(m_reconnectDelay * 2, 30000);
    }
    Q_EMIT changed();
}

void HostSession::housekeeping()
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    m_invitations.removeIf([&now](const auto &it) { return it.value().expires.isValid() && it.value().expires < now; });
    const QList<GuestContext *> guests = m_guests;
    for (GuestContext *guest : guests) {
        if (guest->credentials.isEmpty())
            continue;
        const qint64 left = now.secsTo(guest->credentials.last().expires);
        if (guest->state() == GuestContext::State::Connected) {
            if (left < m_config.credentialHours * 1800LL) // half of the validity has passed
                issueCredential(guest);
        } else if (left <= 0) {
            removeGuest(guest);
        }
    }
    m_probe.fetchModels([this](const QList<LlamaModel> &, const QString &error) {
        const bool reachable = error.isEmpty();
        if (reachable != m_serverReachable && m_state == State::Active) {
            m_serverReachable = reachable;
            Q_EMIT changed();
        }
    });
}
