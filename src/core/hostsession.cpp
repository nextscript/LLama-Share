#include "hostsession.h"

#include <QJsonArray>

using namespace std::chrono_literals;
using protocol::Type;

HostSession::HostSession(QObject *parent) : QObject(parent)
{
    connect(&m_signaling, &SignalingClient::connected, this, [this] {
        QJsonObject hello{{QStringLiteral("t"), QStringLiteral("host")}, {QStringLiteral("v"), 1}};
        if (!m_config.signalingSecret.isEmpty())
            hello.insert(QStringLiteral("secret"), m_config.signalingSecret);
        m_signaling.send(hello);
    });
    connect(&m_signaling, &SignalingClient::received, this, &HostSession::handleSignaling);
    connect(&m_signaling, &SignalingClient::closed, this, &HostSession::signalingClosed);
    m_reconnect.setSingleShot(true);
    connect(&m_reconnect, &QTimer::timeout, this, &HostSession::connectSignaling);
    m_serverTimer.setInterval(10s);
    connect(&m_serverTimer, &QTimer::timeout, this, &HostSession::checkServer);
}

HostSession::~HostSession()
{
    blockSignals(true);
    cleanupPeer();
}

void HostSession::start(const HostConfig &config)
{
    if (m_state == State::Starting || m_state == State::Active)
        return;
    cleanupPeer();
    m_config = config;
    m_server.configure(config.serverUrl, config.apiKey);
    m_probe.configure(config.serverUrl, config.apiKey);
    m_serverReachable = true;
    m_invitation.reset();
    m_invitePending = false;
    m_reconnectDelay = 1000;
    m_state = State::Starting;
    connectSignaling();
    Q_EMIT changed();
}

void HostSession::connectSignaling()
{
    m_signaling.open(m_config.signalingUrl);
}

void HostSession::stop()
{
    if (m_state != State::Starting && m_state != State::Active)
        return;
    m_state = State::Ended;
    m_reconnect.stop();
    m_serverTimer.stop();
    m_invitation.reset();
    m_invitePending = false;
    m_hosted = false;
    // Closing deletes the session on the service along with open invitations.
    m_signaling.send({{QStringLiteral("t"), QStringLiteral("revoke")}});
    m_signaling.flushAndClose();
    dropGuest(QStringLiteral("The host has stopped sharing."));
    Q_EMIT changed();
}

void HostSession::disconnectGuest()
{
    if (!m_link)
        return;
    m_signaling.send({{QStringLiteral("t"), QStringLiteral("kick")}});
    dropGuest(QStringLiteral("The host has disconnected you."));
    Q_EMIT changed();
}

void HostSession::requestInvitation()
{
    if (m_state != State::Active || m_link)
        return;
    if (m_invitation && QDateTime::currentDateTimeUtc().addSecs(15) < m_inviteExpires) {
        Q_EMIT invitationReady(m_invitation->toLink(), m_inviteExpires);
        return;
    }
    if (!m_hosted) {
        Q_EMIT notice(QStringLiteral("The signaling service is currently not connected."));
        return;
    }
    if (std::exchange(m_invitePending, true))
        return;
    m_invitation = Invitation::create(m_config.signalingUrl);
    m_inviteExpires = {};
    m_signaling.send({{QStringLiteral("t"), QStringLiteral("invite")},
                      {QStringLiteral("hash"), QString::fromLatin1(m_invitation->tokenHash())},
                      {QStringLiteral("ttl"), m_config.inviteTtlSeconds}});
}

void HostSession::handleSignaling(const QString &type, const QJsonObject &message)
{
    if (type == QLatin1String("hosted")) {
        m_hosted = true;
        m_reconnectDelay = 1000;
        if (m_state == State::Starting) {
            m_state = State::Active;
            m_serverTimer.start();
            checkServer();
        }
        Q_EMIT changed();
    } else if (type == QLatin1String("invited")) {
        if (!std::exchange(m_invitePending, false) || !m_invitation)
            return;
        m_inviteExpires = QDateTime::currentDateTimeUtc().addSecs(
            message[QLatin1String("ttl")].toInt());
        Q_EMIT invitationReady(m_invitation->toLink(), m_inviteExpires);
    } else if (type == QLatin1String("guest")) {
        if (m_state != State::Active || m_link || !m_invitation)
            return;
        m_acceptedKey = m_invitation->key;
        m_invitation.reset(); // used up
        startPeer(message[QLatin1String("ice")].toArray());
    } else if (type == QLatin1String("signal")) {
        if (m_link)
            m_link->handleSignal(message[QLatin1String("d")].toObject());
    } else if (type == QLatin1String("guest-left")) {
        // After connecting, the guest closes its signaling itself. Before that it is an abort.
        if (m_link && !m_link->isOpen()) {
            cleanupPeer();
            Q_EMIT changed();
        }
    } else if (type == QLatin1String("error")) {
        m_invitePending = false;
        Q_EMIT notice(message[QLatin1String("message")].toString());
        if (m_state == State::Starting) {
            m_signaling.flushAndClose();
            m_state = State::Idle;
            Q_EMIT changed();
        }
    }
}

void HostSession::signalingClosed(const QString &reason)
{
    m_hosted = false;
    m_invitePending = false;
    m_invitation.reset(); // the service no longer knows it
    if (m_state == State::Starting) {
        m_state = State::Idle;
        Q_EMIT notice(reason);
    } else if (m_state == State::Active) {
        // An existing peer connection keeps running. Only new invitations need the service.
        if (m_link && !m_link->isOpen())
            cleanupPeer();
        m_reconnect.start(m_reconnectDelay);
        m_reconnectDelay = qMin(m_reconnectDelay * 2, 30000);
    }
    Q_EMIT changed();
}

void HostSession::startPeer(const QJsonArray &iceServers)
{
    IceConfig ice = m_config.ice;
    ice.addServers(iceServers);

    m_bridge = new HostBridge(&m_server, m_config.model, m_config.limits, this);
    m_link = new PeerLink(PeerLink::Role::Host, ice, m_acceptedKey, this);
    PeerLink *link = m_link;
    m_bridge->setTransport([link](const QByteArray &frame) { link->send(frame); },
                           [link] { return link->canSend(); });

    connect(m_bridge, &HostBridge::countsChanged, this, &HostSession::changed);
    connect(m_bridge, &HostBridge::slotChecked, this, [this](bool released) {
        if (!released)
            Q_EMIT notice(QStringLiteral("The llama.cpp slot keeps working after a cancellation. "
                                         "This build apparently releases it with a delay."));
    });
    connect(m_bridge, &HostBridge::protocolViolation, this, [this](const QString &reason) {
        Q_EMIT notice(QStringLiteral("Guest disconnected: %1").arg(reason));
        // Do not tear down from within ongoing frame processing.
        QMetaObject::invokeMethod(this, &HostSession::disconnectGuest, Qt::QueuedConnection);
    });
    connect(link, &PeerLink::signalReady, this, [this](const QJsonObject &data) {
        m_signaling.send({{QStringLiteral("t"), QStringLiteral("signal")}, {QStringLiteral("d"), data}});
    });
    connect(link, &PeerLink::opened, this, [this, link] {
        QJsonObject hello{{QStringLiteral("model"), m_config.model},
                          {QStringLiteral("contextTokens"), m_config.limits.contextTokens},
                          {QStringLiteral("maxOutputTokens"), m_config.limits.maxOutputTokens},
                          {QStringLiteral("maxRequestBytes"), m_config.limits.maxRequestBytes}};
        if (!m_config.guestKey.isEmpty())
            hello.insert(QStringLiteral("apiKey"), QString::fromLatin1(m_config.guestKey));
        link->send(protocol::encode(Type::Hello, 0, hello));
    });
    connect(link, &PeerLink::frameReceived, this, &HostSession::handleFrame);
    connect(link, &PeerLink::writable, m_bridge, &HostBridge::resume);
    connect(link, &PeerLink::pathChanged, this, [this, link](PeerLink::Path path) {
        link->send(protocol::encode(
            Type::Path, 0, QJsonObject{{QStringLiteral("relay"), path == PeerLink::Path::Relay}}));
        updatePath();
    });
    connect(link, &PeerLink::closed, this, [this](const QString &reason) {
        const bool wasReady = m_guestReady;
        cleanupPeer();
        m_signaling.send({{QStringLiteral("t"), QStringLiteral("kick")}});
        if (!wasReady)
            Q_EMIT notice(reason);
        Q_EMIT changed();
    });
    link->start();
    Q_EMIT changed();
}

void HostSession::handleFrame(const QByteArray &data)
{
    if (!m_bridge)
        return;
    const auto frame = protocol::decode(data);
    if (!frame) {
        Q_EMIT notice(QStringLiteral("Guest disconnected: unintelligible message. "
                                     "Are both sides using the same version?"));
        disconnectGuest();
        return;
    }
    switch (frame->type) {
    case Type::Hello: {
        QString name = frame->json()[QLatin1String("name")].toString().simplified().left(40);
        m_guestName = name.isEmpty() ? QStringLiteral("Guest") : name;
        m_guestReady = true;
        updatePath();
        Q_EMIT changed();
        break;
    }
    case Type::Path:
        m_remoteRelay = frame->json()[QLatin1String("relay")].toBool();
        updatePath();
        break;
    case Type::Bye:
        cleanupPeer();
        Q_EMIT changed();
        break;
    default:
        m_bridge->handleFrame(*frame);
    }
}

void HostSession::updatePath()
{
    if (!m_link)
        return;
    // It counts as relayed as soon as one side sees a relay candidate in the selected pair.
    m_path = m_remoteRelay ? PeerLink::Path::Relay : m_link->localPath();
    Q_EMIT changed();
}

void HostSession::dropGuest(const QString &message)
{
    if (!m_link)
        return;
    PeerLink *link = m_link;
    const bool open = link->isOpen();
    if (m_bridge)
        m_bridge->shutdown(message);
    if (open)
        link->send(protocol::encode(Type::Bye, 0, QJsonObject{{QStringLiteral("message"), message}}));
    m_link = nullptr;
    link->disconnect(this);
    cleanupPeer();
    if (open) {
        // Still deliver errors and the goodbye. From now on only the timer owns the link.
        QTimer::singleShot(1500, link, &QObject::deleteLater);
    } else {
        link->deleteLater();
    }
}

void HostSession::cleanupPeer()
{
    if (m_bridge) {
        m_bridge->disconnect(this);
        m_bridge->dropAll();
        m_bridge->deleteLater();
        m_bridge = nullptr;
    }
    if (m_link) {
        m_link->disconnect(this);
        m_link->deleteLater();
        m_link = nullptr;
    }
    m_guestReady = false;
    m_remoteRelay = false;
    m_path = PeerLink::Path::Unknown;
    m_guestName.clear();
    m_acceptedKey.clear();
}

void HostSession::checkServer()
{
    m_probe.fetchModels([this](const QList<LlamaModel> &, const QString &error) {
        const bool reachable = error.isEmpty();
        if (reachable != m_serverReachable && m_state == State::Active) {
            m_serverReachable = reachable;
            Q_EMIT changed();
        }
    });
}
