#include "signalingserver.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QPointer>
#include <QRandomGenerator>
#include <QWebSocket>

using namespace std::chrono_literals;

namespace {
constexpr int MaxMessageBytes = 64 * 1024;
constexpr int MaxMessagesPerMinute = 600;
constexpr int MaxHostMessagesPerMinute = 6000; // serves several handshakes at once
constexpr int MaxOpenInvites = 8;
constexpr int MaxRoomInvites = 32;
constexpr int MaxGuestLimit = 64;
constexpr int MaxKnownGuests = 1000;    // identities per room, including disconnected ones
constexpr qint64 TombstoneMs = 24LL * 3600 * 1000; // how long "used" stays distinguishable

QString str(const char *text)
{
    return QString::fromUtf8(text);
}

QByteArray sha256(const QString &text)
{
    return QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256);
}

QString randomId(int bytes)
{
    QByteArray raw(bytes, Qt::Uninitialized);
    for (char &c : raw)
        c = char(QRandomGenerator::system()->generate() & 0xff);
    return QString::fromLatin1(raw.toHex());
}

bool isHash(const QByteArray &text)
{
    return text.size() == 64 && QByteArray::fromHex(text).size() == 32;
}
} // namespace

int SignalingServer::Session::usedSlots() const
{
    int count = 0;
    for (const Guest &guest : guests)
        count += guest.slot;
    return count;
}

SignalingServer::SignalingServer(const SignalingConfig &config, QObject *parent)
    : QObject(parent), m_config(config),
      m_server(QStringLiteral("LlamaShare"),
               config.useTls ? QWebSocketServer::SecureMode : QWebSocketServer::NonSecureMode)
{
    m_clock.start();
    if (config.useTls)
        m_server.setSslConfiguration(config.tls);
    m_server.setMaxPendingConnections(100);
    connect(&m_server, &QWebSocketServer::newConnection, this, [this] {
        while (QWebSocket *socket = m_server.nextPendingConnection())
            accept(socket);
    });
    m_housekeeping.setInterval(60s);
    connect(&m_housekeeping, &QTimer::timeout, this, &SignalingServer::housekeeping);
    m_housekeeping.start();
}

SignalingServer::~SignalingServer()
{
    for (auto it = m_peers.begin(); it != m_peers.end(); ++it)
        it.key()->disconnect(this);
}

bool SignalingServer::listen(QString *error)
{
    if (m_server.listen(m_config.address, m_config.port))
        return true;
    if (error)
        *error = m_server.errorString();
    return false;
}

void SignalingServer::send(QWebSocket *socket, const QJsonObject &message)
{
    if (socket)
        socket->sendTextMessage(
            QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
}

void SignalingServer::refuse(QWebSocket *socket, const QString &code, const QString &message)
{
    send(socket, {{str("t"), str("error")}, {str("code"), code}, {str("message"), message}});
    socket->close(QWebSocketProtocol::CloseCodePolicyViolated);
}

void SignalingServer::accept(QWebSocket *socket)
{
    if (m_peers.size() >= m_config.maxConnections) {
        socket->abort();
        socket->deleteLater();
        return;
    }
    socket->setParent(this);
    socket->setMaxAllowedIncomingMessageSize(MaxMessageBytes);
    socket->setMaxAllowedIncomingFrameSize(MaxMessageBytes);

    Peer peer;
    peer.identifyTimer = new QTimer(socket);
    peer.identifyTimer->setSingleShot(true);
    connect(peer.identifyTimer, &QTimer::timeout, socket, [socket] { socket->abort(); });
    peer.identifyTimer->start(10s);
    m_peers.insert(socket, peer);

    connect(socket, &QWebSocket::textMessageReceived, this,
            [this, socket](const QString &text) { handle(socket, text); });
    connect(socket, &QWebSocket::pong, this, [this, socket] {
        if (const auto it = m_peers.find(socket); it != m_peers.end())
            it->alive = true;
    });
    connect(socket, &QWebSocket::disconnected, this, [this, socket] { dropped(socket); });
}

void SignalingServer::handle(QWebSocket *socket, const QString &text)
{
    const auto it = m_peers.find(socket);
    if (it == m_peers.end())
        return;
    it->alive = true;
    if (++it->messages > (it->isHost ? MaxHostMessagesPerMinute : MaxMessagesPerMinute)) {
        refuse(socket, str("rate_limit"), str("Too many messages."));
        return;
    }
    const QJsonObject message = QJsonDocument::fromJson(text.toUtf8()).object();
    const QString type = message[QLatin1String("t")].toString();

    if (!it->session) {
        // The role is fixed by the first message and never changes after that.
        if (message[QLatin1String("v")].toInt() != 1)
            refuse(socket, str("version"), str("This version of Llama Share is not supported."));
        else if (type == QLatin1String("host"))
            handleHost(socket, message);
        else if (type == QLatin1String("join"))
            handleJoin(socket, message);
        else if (type == QLatin1String("reconnect"))
            handleReconnect(socket, message);
        else
            refuse(socket, str("protocol"), str("Unexpected message."));
        return;
    }

    const std::shared_ptr<Session> session = it->session;
    if (type == QLatin1String("signal")) {
        const QJsonObject data = message[QLatin1String("d")].toObject();
        if (!it->isHost) {
            // After being kicked or replaced, the socket no longer belongs to the guest.
            const auto guest = session->guests.constFind(it->guest);
            if (guest == session->guests.cend() || guest->socket != socket)
                return;
            QJsonObject out{{str("t"), str("signal")}, {str("d"), data}};
            if (session->multi()) {
                out.insert(str("guest"), it->guest);
                out.insert(str("gen"), qint64(it->generation));
            }
            send(session->host, out);
            return;
        }
        auto guest = session->guests.constBegin();
        if (session->multi()) {
            guest = session->guests.constFind(message[QLatin1String("guest")].toString());
            if (guest != session->guests.cend() && guest->generation != message[QLatin1String("gen")].toInteger())
                return; // belongs to an older connection
        }
        if (guest != session->guests.cend())
            send(guest->socket, {{str("t"), str("signal")}, {str("d"), data}});
    } else if (it->isHost && type == QLatin1String("invite")) {
        handleInvite(socket, message);
    } else if (it->isHost && type == QLatin1String("revoke")) {
        revokeInvites(session, message[QLatin1String("hash")].toString().toLatin1());
    } else if (it->isHost && session->multi()) {
        handleRoom(socket, type, message);
    } else if (it->isHost && type == QLatin1String("kick")) {
        const QStringList guests = session->guests.keys();
        for (const QString &guest : guests)
            dismiss(session, guest, {});
    } else {
        refuse(socket, str("protocol"), str("Unexpected message."));
    }
}

// Everything only a host with several guests may send.
void SignalingServer::handleRoom(QWebSocket *socket, const QString &type, const QJsonObject &message)
{
    const std::shared_ptr<Session> session = m_peers[socket].session;
    const QString guest = message[QLatin1String("guest")].toString();
    if (type == QLatin1String("kick")) {
        // The verifiers stay, so that a returning guest learns why it is rejected.
        if (const auto it = session->guests.find(guest); it != session->guests.end()) {
            it->revoked = true;
            it->slot = false;
            dismiss(session, guest, str("revoked"));
        }
    } else if (type == QLatin1String("release")) {
        if (const auto it = session->guests.find(guest); it != session->guests.end()) {
            it->slot = false;
            if (it->verifiers.isEmpty())
                dismiss(session, guest, {}); // cannot come back
        }
    } else if (type == QLatin1String("credential")) {
        if (guest.size() != 32 || (!session->guests.contains(guest) && session->guests.size() >= MaxKnownGuests))
            return;
        QList<QByteArray> verifiers;
        const QJsonArray hashes = message[QLatin1String("hashes")].toArray();
        for (const QJsonValue &hash : hashes) {
            if (isHash(hash.toString().toLatin1()) && verifiers.size() < 4)
                verifiers.append(hash.toString().toLatin1());
        }
        Guest &entry = session->guests[guest];
        entry.verifiers = verifiers;
        entry.generation = qMax(entry.generation, quint32(message[QLatin1String("gen")].toInteger()));
    } else if (type == QLatin1String("refuse")) {
        // Rejects a single connection attempt. Access and an existing connection stay as they are.
        const auto it = session->guests.find(guest);
        if (it == session->guests.end() || it->generation != quint32(message[QLatin1String("gen")].toInteger()))
            return;
        it->slot = message[QLatin1String("held")].toBool();
        if (QWebSocket *attempt = std::exchange(it->socket, nullptr))
            refuse(attempt, str("reconnect_denied"), str("The saved access is no longer valid. Please ask the host for a new invitation."));
    } else if (type == QLatin1String("slots")) {
        // After an outage the host knows better who is still connected.
        const QJsonArray held = message[QLatin1String("guests")].toArray();
        for (auto it = session->guests.begin(); it != session->guests.end(); ++it)
            it->slot = held.contains(it.key()) || it->socket;
    } else if (type == QLatin1String("limit")) {
        session->maxGuests = qBound(1, message[QLatin1String("max")].toInt(1), MaxGuestLimit);
    } else if (type == QLatin1String("end")) {
        endSession(session);
    } else {
        refuse(socket, str("protocol"), str("Unexpected message."));
    }
}

void SignalingServer::handleHost(QWebSocket *socket, const QJsonObject &message)
{
    if (!m_config.hostSecret.isEmpty()
        && sha256(message[QLatin1String("secret")].toString()) != sha256(m_config.hostSecret)) {
        refuse(socket, str("host_secret"),
               str("The signaling service requires a valid host secret (see Settings)."));
        return;
    }
    if (!message[QLatin1String("multi")].toBool()) {
        Peer &peer = m_peers[socket];
        peer.identifyTimer->stop();
        peer.isHost = true;
        peer.session = std::make_shared<Session>();
        peer.session->host = socket;
        send(socket, {{str("t"), str("hosted")}});
        return;
    }

    std::shared_ptr<Session> session;
    QString resume = message[QLatin1String("resume")].toString();
    const bool resumed = !resume.isEmpty();
    if (resumed) {
        session = room(message[QLatin1String("share")].toString());
        // The ID alone proves nothing: every guest knows it.
        if (!session || session->resumeHash != sha256(resume)) {
            refuse(socket, str("resume_invalid"), str("The share is no longer known to the signaling service."));
            return;
        }
        if (QWebSocket *old = std::exchange(session->host, nullptr)) {
            m_peers[old].session.reset();
            QMetaObject::invokeMethod(old, [old] { old->abort(); }, Qt::QueuedConnection);
        }
    } else {
        session = std::make_shared<Session>();
        session->share = randomId(16);
        resume = randomId(32);
        session->resumeHash = sha256(resume);
        m_rooms.insert(session->share, session);
    }
    session->host = socket;
    session->maxGuests = qBound(1, message[QLatin1String("maxGuests")].toInt(1), MaxGuestLimit);
    Peer &peer = m_peers[socket];
    peer.identifyTimer->stop();
    peer.isHost = true;
    peer.session = session;
    send(socket, {{str("t"), str("hosted")}, {str("multi"), true}, {str("share"), session->share},
                  {str("resume"), resume}, {str("resumed"), resumed}});
}

void SignalingServer::handleInvite(QWebSocket *socket, const QJsonObject &message)
{
    const std::shared_ptr<Session> session = m_peers[socket].session;
    const QByteArray hash = message[QLatin1String("hash")].toString().toLatin1();
    const int ttl = qBound(1, message[QLatin1String("ttl")].toInt(600), m_config.maxInviteTtlSeconds);
    if (hash.size() != 64 || m_invites.contains(hash)) {
        refuse(socket, str("protocol"), str("Invalid invitation."));
        return;
    }
    int open = 0;
    for (const Invite &invite : std::as_const(m_invites))
        open += invite.state == InviteState::Open && m_clock.elapsed() < invite.expires
                && invite.session.lock() == session;
    if (session->multi() && open >= MaxRoomInvites) {
        send(socket, {{str("t"), str("error")}, {str("code"), str("invite_limit")},
                      {str("hash"), QString::fromLatin1(hash)},
                      {str("message"), str("Too many open invitations. Please revoke one first.")}});
        return;
    }
    if (!session->multi() && open >= MaxOpenInvites)
        revokeInvites(session);
    m_invites.insert(hash, {session, InviteState::Open, m_clock.elapsed() + ttl * 1000LL});
    send(socket, {{str("t"), str("invited")}, {str("hash"), QString::fromLatin1(hash)}, {str("ttl"), ttl}});
}

void SignalingServer::handleJoin(QWebSocket *socket, const QJsonObject &message)
{
    const QByteArray hash = sha256(message[QLatin1String("token")].toString()).toHex();
    const auto invite = m_invites.find(hash);
    if (invite == m_invites.end()) {
        refuse(socket, str("invite_invalid"), str("This invitation is invalid."));
        return;
    }
    if (invite->state == InviteState::Used) {
        refuse(socket, str("invite_used"), str("This invitation has already been used."));
        return;
    }
    const std::shared_ptr<Session> session = invite->session.lock();
    if (invite->state == InviteState::Revoked || !session || (!session->host && !session->multi())) {
        refuse(socket, str("invite_revoked"), str("The host has revoked this invitation."));
        return;
    }
    if (m_clock.elapsed() >= invite->expires) {
        refuse(socket, str("invite_expired"), str("This invitation has expired."));
        return;
    }
    if (!session->host) {
        refuse(socket, str("host_offline"), str("The host is currently not reachable. Please try again shortly."));
        return;
    }
    // A full host does not use up the invitation.
    if (session->usedSlots() >= session->maxGuests || session->guests.size() >= MaxKnownGuests) {
        refuse(socket, str("busy"), session->multi()
                                        ? str("The host's guest limit has been reached. The invitation remains valid.")
                                        : str("Another guest is currently connecting to this host."));
        return;
    }
    invite->state = InviteState::Used;
    admit(socket, session, randomId(16), {{str("hash"), QString::fromLatin1(hash)}});
}

void SignalingServer::handleReconnect(QWebSocket *socket, const QJsonObject &message)
{
    const std::shared_ptr<Session> session = room(message[QLatin1String("share")].toString());
    if (!session) {
        refuse(socket, str("share_unknown"), str("This share no longer exists. Please ask the host for a new invitation."));
        return;
    }
    const QString guest = message[QLatin1String("guest")].toString();
    const QByteArray verifier = sha256(message[QLatin1String("token")].toString()).toHex();
    const auto it = session->guests.constFind(guest);
    if (it == session->guests.cend() || !it->verifiers.contains(verifier)) {
        refuse(socket, str("reconnect_denied"), str("The saved access is no longer valid. Please ask the host for a new invitation."));
        return;
    }
    if (it->revoked) {
        refuse(socket, str("revoked"), str("The host has revoked your access."));
        return;
    }
    if (!session->host) {
        refuse(socket, str("host_offline"), str("The host is currently not reachable."));
        return;
    }
    if (!it->slot && session->usedSlots() >= session->maxGuests) {
        refuse(socket, str("busy"), str("The host's guest limit has been reached."));
        return;
    }
    admit(socket, session, guest, {{str("credential"), QString::fromLatin1(verifier)},
                                   {str("nonce"), message[QLatin1String("nonce")].toString().left(64)}});
}

void SignalingServer::admit(QWebSocket *socket, const std::shared_ptr<Session> &session, const QString &guest,
                            const QJsonObject &hostInfo)
{
    Guest &entry = session->guests[guest];
    if (QWebSocket *old = std::exchange(entry.socket, socket))
        old->close();
    entry.slot = true;
    const quint32 generation = ++entry.generation;
    Peer &peer = m_peers[socket];
    peer.identifyTimer->stop();
    peer.session = session;
    peer.guest = guest;
    peer.generation = generation;

    // The service only issues TURN credentials once the guest is admitted.
    fetchIceServers([session, guest, generation, hostInfo, socket = QPointer(socket)](const QJsonArray &ice) {
        const auto it = session->guests.constFind(guest);
        if (!socket || it == session->guests.cend() || it->socket != socket || it->generation != generation
            || !session->host)
            return;
        QJsonObject joined{{str("t"), str("joined")}, {str("ice"), ice}};
        QJsonObject arrived{{str("t"), str("guest")}, {str("ice"), ice}};
        if (session->multi()) {
            for (QJsonObject *out : {&joined, &arrived}) {
                out->insert(str("guest"), guest);
                out->insert(str("gen"), qint64(generation));
            }
            for (auto info = hostInfo.begin(); info != hostInfo.end(); ++info)
                arrived.insert(info.key(), info.value());
        }
        send(socket, joined);
        send(session->host, arrived);
    });
}

// Ends the guest's handshake. Without a reason its identity is forgotten as well.
void SignalingServer::dismiss(const std::shared_ptr<Session> &session, const QString &guest, const QString &reason)
{
    const auto it = session->guests.find(guest);
    if (it == session->guests.end())
        return;
    QWebSocket *socket = std::exchange(it->socket, nullptr);
    if (reason.isEmpty())
        session->guests.erase(it);
    if (socket) {
        send(socket, {{str("t"), str("ended")}, {str("reason"), reason}});
        socket->close();
    }
}

void SignalingServer::endSession(const std::shared_ptr<Session> &session)
{
    revokeInvites(session);
    m_rooms.remove(session->share);
    const QStringList guests = session->guests.keys();
    for (const QString &guest : guests)
        dismiss(session, guest, {});
}

// Finds a room and forgets it if its host has been gone for too long.
std::shared_ptr<SignalingServer::Session> SignalingServer::room(const QString &share)
{
    const std::shared_ptr<Session> session = m_rooms.value(share);
    if (session && !session->host && m_clock.elapsed() - session->hostLostAt > m_config.hostGraceMs) {
        endSession(session);
        return nullptr;
    }
    return session;
}

void SignalingServer::revokeInvites(const std::shared_ptr<Session> &session, const QByteArray &hash)
{
    for (auto it = m_invites.begin(); it != m_invites.end(); ++it) {
        if (it->state == InviteState::Open && it->session.lock() == session && (hash.isEmpty() || it.key() == hash))
            it->state = InviteState::Revoked;
    }
}

void SignalingServer::dropped(QWebSocket *socket)
{
    const Peer peer = m_peers.take(socket);
    socket->deleteLater();
    const std::shared_ptr<Session> session = peer.session;
    if (!session)
        return;
    if (peer.isHost) {
        if (session->host != socket)
            return;
        session->host = nullptr;
        session->hostLostAt = m_clock.elapsed();
        if (!session->multi() || !m_rooms.contains(session->share)) {
            endSession(session);
            return;
        }
        // The room waits for the host. Handshakes cannot continue without it.
        for (Guest &guest : session->guests) {
            if (QWebSocket *waiting = std::exchange(guest.socket, nullptr))
                refuse(waiting, str("host_offline"), str("The host is currently not reachable."));
        }
        return;
    }
    const auto it = session->guests.find(peer.guest);
    if (it == session->guests.end() || it->socket != socket)
        return;
    it->socket = nullptr;
    if (!session->multi()) {
        session->guests.erase(it);
        send(session->host, {{str("t"), str("guest-left")}});
    } else {
        send(session->host, {{str("t"), str("guest-left")}, {str("guest"), peer.guest},
                             {str("gen"), qint64(peer.generation)}});
    }
}

void SignalingServer::fetchIceServers(std::function<void(const QJsonArray &)> done)
{
    if (m_config.turnKeyId.isEmpty() || m_config.turnApiToken.isEmpty()) {
        done(m_config.staticIceServers);
        return;
    }
    QNetworkRequest request(QUrl(
        str("https://rtc.live.cloudflare.com/v1/turn/keys/%1/credentials/generate-ice-servers")
            .arg(QString::fromLatin1(QUrl::toPercentEncoding(m_config.turnKeyId)))));
    request.setHeader(QNetworkRequest::ContentTypeHeader, str("application/json"));
    request.setRawHeader("Authorization", "Bearer " + m_config.turnApiToken.toUtf8());
    request.setTransferTimeout(5000);
    const QByteArray body = QJsonDocument(QJsonObject{{str("ttl"), m_config.turnTtlSeconds}})
                                .toJson(QJsonDocument::Compact);
    QNetworkReply *reply = m_network.post(request, body);
    connect(reply, &QNetworkReply::finished, this, [this, reply, done = std::move(done)] {
        reply->deleteLater();
        QJsonArray ice = m_config.staticIceServers;
        const QJsonArray issued = QJsonDocument::fromJson(reply->readAll())
                                      .object()[QLatin1String("iceServers")].toArray();
        // The direct path often works without TURN anyway, so do not abort.
        if (issued.isEmpty())
            qWarning("Did not receive TURN credentials (HTTP %d)",
                     reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
        for (const QJsonValue &server : issued)
            ice.append(server);
        done(ice);
    });
}

void SignalingServer::housekeeping()
{
    const qint64 now = m_clock.elapsed();
    m_invites.removeIf([now](const auto &it) { return now > it.value().expires + TombstoneMs; });

    const QStringList shares = m_rooms.keys();
    for (const QString &share : shares)
        room(share); // ends it if necessary

    const QList<QWebSocket *> sockets = m_peers.keys();
    for (QWebSocket *socket : sockets) {
        const auto it = m_peers.find(socket);
        if (it == m_peers.end())
            continue;
        it->messages = 0;
        if (!std::exchange(it->alive, false))
            socket->abort();
        else
            socket->ping();
    }
}
