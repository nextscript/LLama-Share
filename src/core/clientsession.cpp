#include "clientsession.h"

#include <QJsonArray>
#include <QTimer>

using protocol::Type;

ClientSession::ClientSession(QObject *parent) : QObject(parent), m_bridge(&m_http)
{
    connect(&m_signaling, &SignalingClient::connected, this, [this] {
        m_signaling.send({{QStringLiteral("t"), QStringLiteral("join")},
                          {QStringLiteral("v"), 1},
                          {QStringLiteral("token"), QString::fromLatin1(m_invitation.token)}});
    });
    connect(&m_signaling, &SignalingClient::received, this, &ClientSession::handleSignaling);
    connect(&m_signaling, &SignalingClient::closed, this, [this](const QString &reason) {
        // Once the peer connection is up, signaling is no longer needed.
        if (m_state == State::Connecting && !(m_link && m_link->isOpen()))
            end(State::Disconnected, reason);
    });
}

ClientSession::~ClientSession()
{
    blockSignals(true);
    if (m_link)
        m_link->disconnect(this);
}

QString ClientSession::apiUrl() const
{
    return m_state == State::Connected
               ? QStringLiteral("http://127.0.0.1:%1/v1").arg(m_http.port())
               : QString();
}

void ClientSession::start(const ClientConfig &config)
{
    if (m_state == State::Connecting || m_state == State::Connected)
        return;
    m_config = config;
    m_reason.clear();
    const auto invitation = Invitation::parse(config.invitation);
    if (!invitation) {
        m_state = State::InvalidInvitation;
        m_reason = QStringLiteral("This is not a valid invitation link.");
        Q_EMIT changed();
        return;
    }
    m_invitation = *invitation;

    // Secure the port first: a conflict must not use up the one-time invitation.
    if (!m_http.listen(config.port)) {
        m_state = State::Idle;
        m_reason = m_http.portInUse()
                       ? QStringLiteral("Port %1 is already in use.").arg(config.port)
                       : QStringLiteral("Port %1 cannot be opened: %2")
                             .arg(QString::number(config.port), m_http.errorString());
        Q_EMIT changed();
        Q_EMIT portConflict(config.port);
        return;
    }
    m_token = randomToken();
    m_fixedToken = false;
    m_http.setToken(m_token);
    m_state = State::Connecting;
    m_signaling.open(m_invitation.signalingUrl);
    Q_EMIT changed();
}

void ClientSession::stop()
{
    if (m_state != State::Connecting && m_state != State::Connected)
        return;
    if (m_link && m_link->isOpen())
        m_link->send(protocol::encode(Type::Bye, 0));
    end(State::Disconnected, QStringLiteral("Disconnected."));
}

void ClientSession::handleSignaling(const QString &type, const QJsonObject &message)
{
    if (m_state != State::Connecting)
        return;
    if (type == QLatin1String("joined")) {
        if (!m_link)
            startPeer(message[QLatin1String("ice")].toArray());
    } else if (type == QLatin1String("signal")) {
        if (m_link)
            m_link->handleSignal(message[QLatin1String("d")].toObject());
    } else if (type == QLatin1String("ended")) {
        if (!(m_link && m_link->isOpen()))
            end(State::Disconnected, QStringLiteral("The host has stopped sharing."));
    } else if (type == QLatin1String("error")) {
        const bool invitation
            = message[QLatin1String("code")].toString().startsWith(QLatin1String("invite_"));
        end(invitation ? State::InvalidInvitation : State::Disconnected,
            message[QLatin1String("message")].toString());
    }
}

void ClientSession::startPeer(const QJsonArray &iceServers)
{
    IceConfig ice = m_config.ice;
    ice.addServers(iceServers);
    m_link = new PeerLink(PeerLink::Role::Guest, ice, m_invitation.key, this);
    PeerLink *link = m_link;
    m_bridge.setTransport([link](const QByteArray &frame) { link->send(frame); },
                          [link] { return link->canSend(); });
    connect(link, &PeerLink::signalReady, this, [this](const QJsonObject &data) {
        m_signaling.send({{QStringLiteral("t"), QStringLiteral("signal")},
                          {QStringLiteral("d"), data}});
    });
    connect(link, &PeerLink::opened, this, [this, link] {
        link->send(protocol::encode(
            Type::Hello, 0, QJsonObject{{QStringLiteral("name"), m_config.guestName}}));
    });
    connect(link, &PeerLink::frameReceived, this, &ClientSession::handleFrame);
    connect(link, &PeerLink::writable, &m_bridge, &ClientBridge::resume);
    connect(link, &PeerLink::pathChanged, this, [this, link](PeerLink::Path path) {
        link->send(protocol::encode(
            Type::Path, 0, QJsonObject{{QStringLiteral("relay"), path == PeerLink::Path::Relay}}));
        updatePath();
    });
    connect(link, &PeerLink::closed, this,
            [this](const QString &reason) { end(State::Disconnected, reason); });
    link->start();
}

void ClientSession::handleFrame(const QByteArray &data)
{
    const auto frame = protocol::decode(data);
    if (!frame) {
        end(State::Disconnected, QStringLiteral("Received an unintelligible message from the host. "
                                                "Are both sides using the same version?"));
        return;
    }
    switch (frame->type) {
    case Type::Hello: {
        if (m_state != State::Connecting)
            return;
        const QJsonObject hello = frame->json();
        m_model = hello[QLatin1String("model")].toString();
        m_contextTokens = hello[QLatin1String("contextTokens")].toInt();
        m_maxOutputTokens = hello[QLatin1String("maxOutputTokens")].toInt();
        m_http.setMaxBodyBytes(qBound<qint64>(
            0, hello[QLatin1String("maxRequestBytes")].toInteger(), 256LL * 1024 * 1024));
        const QByteArray key = hello[QLatin1String("apiKey")].toString().toUtf8();
        if (isValidGuestKey(key)) {
            m_token = key;
            m_fixedToken = true;
            m_http.setToken(m_token);
        }
        m_bridge.setReady(true);
        m_state = State::Connected;
        m_signaling.flushAndClose();
        updatePath();
        break;
    }
    case Type::Path:
        m_remoteRelay = frame->json()[QLatin1String("relay")].toBool();
        updatePath();
        break;
    case Type::Bye: {
        const QString message = frame->json()[QLatin1String("message")].toString();
        end(State::Disconnected,
            message.isEmpty() ? QStringLiteral("The host has closed the connection.") : message);
        break;
    }
    default:
        m_bridge.handleFrame(*frame);
    }
}

void ClientSession::updatePath()
{
    if (!m_link)
        return;
    m_path = m_remoteRelay ? PeerLink::Path::Relay : m_link->localPath();
    Q_EMIT changed();
}

void ClientSession::end(State state, const QString &reason)
{
    m_state = state;
    m_reason = reason;
    m_bridge.failAll(reason);
    m_bridge.setTransport(nullptr, nullptr);
    m_http.close();
    m_token.clear();
    m_fixedToken = false;
    m_signaling.flushAndClose();
    if (m_link) {
        PeerLink *link = std::exchange(m_link, nullptr);
        link->disconnect(this);
        link->disconnect(&m_bridge);
        // Wait briefly so that a Bye still gets through.
        QTimer::singleShot(link->isOpen() ? 500 : 0, link, &QObject::deleteLater);
    }
    m_remoteRelay = false;
    m_path = PeerLink::Path::Unknown;
    m_model.clear();
    Q_EMIT changed();
}
