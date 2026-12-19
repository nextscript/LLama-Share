#include "clientsession.h"

#include "mcpmanager.h"
#include "mcppeerbridge.h"
#include "transfermanager.h"

#include <QJsonArray>
#include <QJsonDocument>

using namespace Qt::StringLiterals;
using protocol::Type;

QByteArray SavedAccess::toJson() const
{
    QJsonObject o = credential.toJson();
    o.insert(u"localToken"_s, QString::fromLatin1(localToken));
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

SavedAccess SavedAccess::fromJson(const QByteArray &json)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    return {ReconnectCredential::fromJson(o), o["localToken"_L1].toString().toLatin1()};
}

ClientSession::ClientSession(QObject *parent)
    : QObject(parent), m_bridge(&m_http), m_transfers(new TransferManager(this))
{
    connect(&m_signaling, &SignalingClient::connected, this, [this] {
        if (m_state == State::Reconnecting) {
            m_nonce = randomToken();
            m_signaling.send({{u"t"_s, u"reconnect"_s},
                              {u"v"_s, 1},
                              {u"share"_s, m_access.credential.share},
                              {u"guest"_s, m_access.credential.guest},
                              {u"token"_s, QString::fromLatin1(m_access.credential.token())},
                              {u"nonce"_s, QString::fromLatin1(m_nonce)}});
            return;
        }
        m_joinSent = true;
        m_signaling.send({{u"t"_s, u"join"_s}, {u"v"_s, 1}, {u"token"_s, QString::fromLatin1(m_invitation.token)}});
    });
    connect(&m_signaling, &SignalingClient::received, this, &ClientSession::handleSignaling);
    connect(&m_signaling, &SignalingClient::closed, this, [this](const QString &reason) {
        // Once the peer connection is up, signaling is no longer needed.
        if ((m_state == State::Connecting || m_state == State::Reconnecting) && !(m_link && m_link->isOpen())
            && !retryJoin(reason))
            connectionLost(reason);
    });
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, [this] {
        connectSignaling();
        Q_EMIT changed();
    });
}

ClientSession::~ClientSession()
{
    blockSignals(true);
    if (m_link)
        m_link->disconnect(this);
}

void ClientSession::setMcpManager(McpManager *manager)
{
    m_mcp = manager;
    delete std::exchange(m_mcpBridge, nullptr);
    if (manager) {
        m_mcpBridge = new McpPeerBridge(manager, u"host"_s, this);
        m_mcpBridge->setPeerName(u"Host"_s);
        connect(m_mcpBridge, &McpPeerBridge::changed, this, &ClientSession::changed);
    }
}

QString ClientSession::apiUrl() const
{
    return m_state == State::Connected || m_state == State::Reconnecting
               ? u"http://127.0.0.1:%1/v1"_s.arg(m_http.port())
               : QString();
}

int ClientSession::secondsToNextAttempt() const
{
    return m_retry.isActive() ? int((m_retry.remainingTime() + 999) / 1000) : -1;
}

bool ClientSession::openLocalApi(const QByteArray &token)
{
    if (!m_http.listen(m_config.port)) {
        m_state = State::Idle;
        m_reason = m_http.portInUse()
                       ? u"Port %1 is already in use."_s.arg(m_config.port)
                       : u"Port %1 cannot be opened: %2"_s.arg(QString::number(m_config.port), m_http.errorString());
        Q_EMIT changed();
        Q_EMIT portConflict(m_config.port);
        return false;
    }
    m_token = token;
    m_fixedToken = false;
    m_http.setToken(m_token);
    return true;
}

void ClientSession::start(const ClientConfig &config)
{
    if (m_state == State::Connecting || m_state == State::Connected || m_state == State::Reconnecting)
        return;
    m_config = config;
    m_reason.clear();
    const auto invitation = Invitation::parse(config.invitation);
    if (!invitation) {
        m_state = State::InvalidInvitation;
        m_reason = u"This is not a valid invitation link."_s;
        Q_EMIT changed();
        return;
    }
    m_invitation = *invitation;
    // Secure the port first: a conflict must not use up the one-time invitation.
    if (!openLocalApi(randomToken()))
        return;
    forgetAccess();
    m_attempt = 0;
    m_state = State::Connecting;
    m_joinSent = false;
    m_joinClock.start();
    connectSignaling();
    Q_EMIT changed();
}

void ClientSession::resume(const ClientConfig &config, const SavedAccess &access)
{
    if (m_state == State::Connecting || m_state == State::Connected || m_state == State::Reconnecting)
        return;
    m_config = config;
    m_reason.clear();
    if (!access.isValid()) {
        m_state = State::Disconnected;
        m_reason = u"The saved access has expired. Please ask the host for a new invitation."_s;
        forgetAccess();
        Q_EMIT changed();
        return;
    }
    if (!openLocalApi(access.localToken))
        return;
    m_access = access;
    m_attempt = 1;
    m_state = State::Reconnecting;
    connectSignaling();
    Q_EMIT changed();
}

void ClientSession::reconnectNow()
{
    if (m_state == State::Reconnecting) {
        if (m_retry.isActive()) {
            m_retry.stop();
            connectSignaling();
            Q_EMIT changed();
        }
    } else if (m_state == State::Disconnected) {
        resume(m_config, SavedAccess(m_access));
    }
}

void ClientSession::setAutoReconnect(bool enabled)
{
    m_config.reconnect.enabled = enabled;
    if (!enabled && m_state == State::Reconnecting)
        end(State::Disconnected, u"Disconnected."_s);
}

void ClientSession::connectSignaling()
{
    m_signaling.open(m_state == State::Reconnecting ? m_access.credential.signalingUrl : m_invitation.signalingUrl);
}

void ClientSession::stop()
{
    if (m_state != State::Connecting && m_state != State::Connected && m_state != State::Reconnecting)
        return;
    if (m_link && m_link->isOpen())
        m_link->send(protocol::encode(Type::Bye, 0));
    end(State::Disconnected, u"Disconnected."_s);
}

void ClientSession::handleSignaling(const QString &type, const QJsonObject &message)
{
    if (m_state != State::Connecting && m_state != State::Reconnecting)
        return;
    if (type == "joined"_L1) {
        m_generation = quint32(message["gen"_L1].toInteger());
        if (!m_link)
            startPeer(message["ice"_L1].toArray());
    } else if (type == "signal"_L1) {
        if (!m_link)
            return;
        const QJsonObject data = message["d"_L1].toObject();
        if (m_state == State::Reconnecting && data["type"_L1] == "offer"_L1)
            m_link->setKey(m_access.credential.connectionKey(m_generation, m_nonce,
                                                             data["nonce"_L1].toString().toLatin1()));
        m_link->handleSignal(data);
    } else if (type == "ended"_L1) {
        if (m_link && m_link->isOpen())
            return;
        const bool revoked = message["reason"_L1] == "revoked"_L1;
        forgetAccess();
        end(State::Disconnected, revoked ? u"The host has revoked your access."_s
                                         : u"The host has stopped sharing."_s);
    } else if (type == "error"_L1) {
        const QString code = message["code"_L1].toString();
        const QString text = message["message"_L1].toString();
        if (m_state == State::Reconnecting) {
            // Only these may improve by waiting. Everything else needs a new invitation.
            if (code == "host_offline"_L1 || code == "busy"_L1 || code == "rate_limit"_L1) {
                connectionLost(text);
                return;
            }
            forgetAccess();
            end(State::Disconnected, code == "version"_L1 || code == "protocol"_L1
                                         ? u"This signaling service does not support reconnecting."_s
                                         : text);
            return;
        }
        end(code.startsWith("invite_"_L1) ? State::InvalidInvitation : State::Disconnected, text);
    }
}

void ClientSession::startPeer(const QJsonArray &iceServers)
{
    IceConfig ice = m_config.ice;
    ice.addServers(iceServers);
    // When reconnecting, the key only exists once the host's nonce has arrived. Until then nothing matches.
    m_link = new PeerLink(PeerLink::Role::Guest, ice,
                          m_state == State::Reconnecting ? randomToken() : m_invitation.key, this);
    m_helloSeen = m_readySent = false;
    PeerLink *link = m_link;
    m_bridge.setTransport([link](const QByteArray &frame) { link->send(frame); },
                          [link] { return link->canSend(); });
    connect(link, &PeerLink::signalReady, this, [this](const QJsonObject &data) {
        m_signaling.send({{u"t"_s, u"signal"_s}, {u"d"_s, data}});
    });
    connect(link, &PeerLink::opened, this, [this, link] {
        QJsonObject features{{u"control"_s, 1}};
        if (m_mcpBridge && m_config.shareMcp)
            features.insert(u"mcp"_s, 1);
        if (m_config.shareFiles)
            features.insert(u"files"_s, 1);
        link->send(protocol::encode(Type::Hello, 0, QJsonObject{{u"name"_s, m_config.guestName},
                                                                {u"features"_s, features}}));
    });
    connect(link, &PeerLink::frameReceived, this, &ClientSession::handleFrame);
    connect(link, &PeerLink::writable, &m_bridge, &ClientBridge::resume);
    connect(link, &PeerLink::pathChanged, this, [this, link](PeerLink::Path path) {
        link->send(protocol::encode(Type::Path, 0, QJsonObject{{u"relay"_s, path == PeerLink::Path::Relay}}));
        updatePath();
    });
    connect(link, &PeerLink::channelOpened, this, [this, link](const QString &label) {
        if (label == QLatin1String(protocol::ControlChannel))
            sendReady();
        else if (label == QLatin1String(protocol::McpChannel) && m_mcpBridge && m_config.shareMcp)
            m_mcpBridge->attach(link);
        else if (label == QLatin1String(protocol::FileControlChannel) && m_config.shareFiles)
            m_transfers->attach(m_guestId, u"Host"_s, link);
    });
    connect(link, &PeerLink::channelMessage, this, [this](const QString &label, const QByteArray &data) {
        if (label == QLatin1String(protocol::ControlChannel))
            handleControl(data);
    });
    connect(link, &PeerLink::closed, this, [this](const QString &reason) { connectionLost(reason); });
    link->start();
}

void ClientSession::handleFrame(const QByteArray &data)
{
    const auto frame = protocol::decode(data);
    if (!frame) {
        end(State::Disconnected, u"Received an unintelligible message from the host. "
                                 "Are both sides using the same version?"_s);
        return;
    }
    switch (frame->type) {
    case Type::Hello:
        if (!m_helloSeen && (m_state == State::Connecting || m_state == State::Reconnecting))
            handleHello(frame->json());
        break;
    case Type::Path:
        m_remoteRelay = frame->json()["relay"_L1].toBool();
        updatePath();
        break;
    case Type::Bye: {
        const QJsonObject bye = frame->json();
        const QString message = bye["message"_L1].toString();
        if (bye["reason"_L1] != "paused"_L1)
            forgetAccess();
        end(State::Disconnected, message.isEmpty() ? u"The host has closed the connection."_s : message);
        break;
    }
    default:
        m_bridge.handleFrame(*frame);
    }
}

void ClientSession::handleHello(const QJsonObject &hello)
{
    m_helloSeen = true;
    m_model = hello["model"_L1].toString();
    m_contextTokens = hello["contextTokens"_L1].toInt();
    m_maxOutputTokens = hello["maxOutputTokens"_L1].toInt();
    m_guestId = hello["guest"_L1].toString().left(64);
    m_http.setMaxBodyBytes(qBound<qint64>(0, hello["maxRequestBytes"_L1].toInteger(), 256LL * 1024 * 1024));
    const QByteArray key = hello["apiKey"_L1].toString().toUtf8();
    if (isValidGuestKey(key)) {
        m_token = key;
        m_fixedToken = true;
        m_http.setToken(m_token);
    }
    m_bridge.setReady(true);
    m_state = State::Connected;
    m_attempt = 0;
    m_reason.clear();
    m_signaling.flushAndClose();
    sendReady();
    updatePath();
}

// Tells the host that its Hello has been processed. Only then does it open the other channels.
void ClientSession::sendReady()
{
    if (m_helloSeen && !m_readySent && m_link
        && m_link->sendOn(QLatin1String(protocol::ControlChannel), R"({"t":"ready"})"))
        m_readySent = true;
}

void ClientSession::handleControl(const QByteArray &data)
{
    const QJsonObject message = QJsonDocument::fromJson(data).object();
    if (message["t"_L1] != "credential"_L1)
        return;
    const ReconnectCredential credential = ReconnectCredential::fromJson(message);
    if (!credential.isValid() || credential.guest != m_guestId)
        return;
    m_access = {credential, m_token};
    Q_EMIT accessChanged(); // store first, then confirm: after that the previous one no longer works
    m_link->sendOn(QLatin1String(protocol::ControlChannel),
                   QJsonDocument(QJsonObject{{u"t"_s, u"credential-ack"_s},
                                             {u"hash"_s, QString::fromLatin1(credential.tokenHash())}})
                       .toJson(QJsonDocument::Compact));
    Q_EMIT changed();
}

void ClientSession::updatePath()
{
    if (!m_link)
        return;
    m_path = m_remoteRelay ? PeerLink::Path::Relay : m_link->localPath();
    Q_EMIT changed();
}

// The service was never reached, so the invitation is still unused and trying again is safe.
bool ClientSession::retryJoin(const QString &reason)
{
    const int patience = m_config.joinPatienceMs.value_or(m_invitation.signalingUrl.scheme() == "wss"_L1 ? 90000 : 0);
    if (m_state != State::Connecting || m_joinSent || m_joinClock.elapsed() >= patience)
        return false;
    m_reason = reason;
    m_retry.start(2000);
    Q_EMIT changed();
    return true;
}

void ClientSession::connectionLost(const QString &reason)
{
    if (!m_access.isValid() || !m_config.reconnect.enabled) {
        if (m_state == State::Reconnecting && !m_access.isValid())
            forgetAccess();
        end(State::Disconnected, reason);
        return;
    }
    // Requests that have already begun are not repeated: the agent has to decide that.
    m_bridge.failAll(u"The connection to the host was interrupted. Reconnecting."_s);
    m_bridge.setTransport(nullptr, nullptr);
    m_signaling.flushAndClose();
    dropLink(false);
    m_state = State::Reconnecting;
    m_reason = reason;
    m_retry.start(m_config.reconnect.delay(++m_attempt));
    Q_EMIT changed();
}

void ClientSession::forgetAccess()
{
    if (m_access.credential.secret.isEmpty())
        return;
    m_access = {};
    Q_EMIT accessChanged();
}

void ClientSession::dropLink(bool lingering)
{
    if (m_mcpBridge)
        m_mcpBridge->detach();
    m_transfers->detach(m_guestId);
    if (m_link) {
        PeerLink *link = std::exchange(m_link, nullptr);
        link->disconnect(this);
        link->disconnect(&m_bridge);
        // Wait briefly so that a Bye still gets through.
        QTimer::singleShot(lingering && link->isOpen() ? 500 : 0, link, &QObject::deleteLater);
    }
    m_remoteRelay = false;
    m_path = PeerLink::Path::Unknown;
}

void ClientSession::end(State state, const QString &reason)
{
    m_state = state;
    m_reason = reason;
    m_retry.stop();
    m_attempt = 0;
    m_bridge.failAll(reason);
    m_bridge.setTransport(nullptr, nullptr);
    m_http.close();
    m_token.clear();
    m_fixedToken = false;
    m_signaling.flushAndClose();
    dropLink(true);
    if (!m_access.isValid())
        m_transfers->forget(m_guestId);
    m_model.clear();
    Q_EMIT changed();
}
