#include "guestcontext.h"

#include "mcpmanager.h"
#include "mcppeerbridge.h"
#include "transfermanager.h"

#include <QJsonDocument>

using namespace Qt::StringLiterals;
using protocol::Type;

GuestContext::GuestContext(const QString &id, const Services &services, QObject *parent)
    : QObject(parent), m_id(id), m_services(services), m_name(u"Guest"_s)
{
    m_reservation.setSingleShot(true);
    connect(&m_reservation, &QTimer::timeout, this, &GuestContext::releaseReservation);
    if (services.mcp) {
        m_mcpBridge = new McpPeerBridge(services.mcp, id, this);
        connect(m_mcpBridge, &McpPeerBridge::changed, this, &GuestContext::changed);
    }
}

GuestContext::~GuestContext()
{
    blockSignals(true);
    dropCurrent();
    dispose(m_next);
    if (m_services.transfers)
        m_services.transfers->forget(m_id);
}

void GuestContext::setPermissions(const GuestPermissions &permissions)
{
    m_permissions = permissions;
    if (m_bridge)
        m_bridge->setAllowed(permissions.model);
    if (m_mcpBridge)
        m_mcpBridge->setAllowedTools(permissions.mcpTools);
    if (m_services.transfers)
        m_services.transfers->setAllowed(m_id, permissions.files);
    Q_EMIT changed();
}

void GuestContext::connectPeer(const QByteArray &key, const IceConfig &ice, quint32 generation,
                               const QByteArray &hostNonce)
{
    dispose(m_next);
    m_generation = generation;
    m_next.generation = generation;
    auto *link = new PeerLink(PeerLink::Role::Host, ice, key, this);
    m_next.link = link;
    if (m_state == State::Disconnected) { // a slot is taken again
        m_state = State::Reconnecting;
        m_reservedUntil = {};
    }

    connect(link, &PeerLink::signalReady, this, [this, generation, hostNonce](QJsonObject data) {
        if (!hostNonce.isEmpty() && data["type"_L1] == "offer"_L1)
            data.insert(u"nonce"_s, QString::fromLatin1(hostNonce));
        Q_EMIT signalReady(generation, data);
    });
    connect(link, &PeerLink::opened, this, [this, link] {
        const ShareLimits &limits = m_services.limits;
        QJsonObject features{{u"control"_s, 1}};
        if (m_services.mcp)
            features.insert(u"mcp"_s, 1);
        if (m_services.transfers)
            features.insert(u"files"_s, 1);
        QJsonObject hello{{u"model"_s, m_services.model},
                          {u"contextTokens"_s, limits.contextTokens},
                          {u"maxOutputTokens"_s, limits.maxOutputTokens},
                          {u"maxRequestBytes"_s, limits.maxRequestBytes},
                          {u"guest"_s, m_id},
                          {u"features"_s, features}};
        if (!m_services.guestKey.isEmpty())
            hello.insert(u"apiKey"_s, QString::fromLatin1(m_services.guestKey));
        link->send(protocol::encode(Type::Hello, 0, hello));
    });
    connect(link, &PeerLink::frameReceived, this,
            [this, link](const QByteArray &frame) { handleFrame(link, frame); });
    connect(link, &PeerLink::pathChanged, this, [this, link](PeerLink::Path path) {
        link->send(protocol::encode(Type::Path, 0, QJsonObject{{u"relay"_s, path == PeerLink::Path::Relay}}));
        updatePath();
    });
    connect(link, &PeerLink::channelOpened, this, [this, link](const QString &label) {
        if (link != m_current.link)
            return;
        if (label == QLatin1String(protocol::McpChannel) && m_mcpBridge)
            m_mcpBridge->attach(link);
        else if (label == QLatin1String(protocol::FileControlChannel) && m_services.transfers)
            m_services.transfers->attach(m_id, m_name, link);
    });
    connect(link, &PeerLink::channelMessage, this, [this, link](const QString &label, const QByteArray &data) {
        if (link == m_current.link && label == QLatin1String(protocol::ControlChannel))
            handleControl(data);
    });
    connect(link, &PeerLink::closed, this,
            [this, link](const QString &reason) { linkClosed(link, reason); });
    link->start();
    Q_EMIT changed();
}

void GuestContext::handleSignal(quint32 generation, const QJsonObject &data)
{
    if (m_next.link && m_next.generation == generation)
        m_next.link->handleSignal(data);
    else if (m_current.link && m_current.generation == generation)
        m_current.link->handleSignal(data); // candidates may still arrive after opening
}

void GuestContext::handshakeAborted(quint32 generation)
{
    // After connecting, the guest closes its signaling itself. Before that it is an abort.
    if (m_next.link && m_next.generation == generation && !m_next.link->isOpen())
        linkClosed(m_next.link, u"The guest has aborted the connection."_s);
}

void GuestContext::linkClosed(PeerLink *link, const QString &reason)
{
    if (link == m_next.link) {
        dispose(m_next);
        if (!m_current.link)
            connectionLost(reason, false);
    } else if (link == m_current.link) {
        dropCurrent();
        if (!m_next.link)
            connectionLost({}, false);
        else
            m_state = State::Reconnecting;
    }
    Q_EMIT changed();
}

void GuestContext::connectionLost(const QString &reason, bool deliberate)
{
    if (!m_canReconnect) {
        m_state = State::Disconnected;
        Q_EMIT gone(reason);
        return;
    }
    if (deliberate || m_reserveSeconds <= 0) {
        releaseReservation();
        return;
    }
    if (m_state != State::Reconnecting || !m_reservation.isActive()) {
        m_reservation.start(m_reserveSeconds * 1000);
        m_reservedUntil = QDateTime::currentDateTimeUtc().addSecs(m_reserveSeconds);
    }
    m_state = State::Reconnecting;
}

void GuestContext::releaseReservation()
{
    if (m_state == State::Connected || m_state == State::Disconnected || m_next.link)
        return;
    m_reservation.stop();
    m_reservedUntil = {};
    m_state = State::Disconnected;
    Q_EMIT slotLost();
    Q_EMIT changed();
}

void GuestContext::handleFrame(PeerLink *link, const QByteArray &data)
{
    const auto frame = protocol::decode(data);
    if (!frame) {
        Q_EMIT notice(u"%1 disconnected: unintelligible message. Are both sides using the same version?"_s.arg(m_name));
        linkClosed(link, {});
        return;
    }
    Connection &connection = link == m_current.link ? m_current : m_next;
    switch (frame->type) {
    case Type::Hello:
        if (link == m_next.link)
            promote(frame->json());
        break;
    case Type::Path:
        connection.remoteRelay = frame->json()["relay"_L1].toBool();
        updatePath();
        break;
    case Type::Bye:
        if (link == m_current.link) {
            dropCurrent();
            if (m_state == State::Connected)
                m_state = State::Reconnecting;
            if (!m_next.link)
                connectionLost({}, true);
            Q_EMIT changed();
        } else {
            linkClosed(link, {});
        }
        break;
    default:
        if (link == m_current.link && m_bridge)
            m_bridge->handleFrame(*frame);
    }
}

// The guest has identified itself over the new connection: from now on only that one counts.
void GuestContext::promote(const QJsonObject &hello)
{
    dropCurrent();
    m_current = std::exchange(m_next, {});
    m_reservation.stop();
    m_reservedUntil = {};
    m_state = State::Connected;
    const QString name = hello["name"_L1].toString().simplified().left(40);
    if (!name.isEmpty())
        m_name = name;
    const QJsonObject features = hello["features"_L1].toObject();
    m_remoteMcp = features["mcp"_L1].toInt() == 1;
    m_remoteFiles = features["files"_L1].toInt() == 1;

    PeerLink *link = m_current.link;
    m_bridge = new HostBridge(m_services.server, m_services.scheduler, m_services.model, m_services.limits, this);
    m_bridge->setStats(&m_stats);
    m_bridge->setAllowed(m_permissions.model);
    m_bridge->setTransport([link](const QByteArray &frame) { link->send(frame); },
                           [link] { return link->canSend(); });
    connect(link, &PeerLink::writable, m_bridge, &HostBridge::resume);
    connect(m_bridge, &HostBridge::countsChanged, this, &GuestContext::changed);
    connect(m_bridge, &HostBridge::slotChecked, this, [this](bool released) {
        if (!released)
            Q_EMIT notice(u"The llama.cpp slot keeps working after a cancellation. "
                          u"This build apparently releases it with a delay."_s);
    });
    connect(m_bridge, &HostBridge::protocolViolation, this, [this, link](const QString &reason) {
        Q_EMIT notice(u"%1 disconnected: %2"_s.arg(m_name, reason));
        // Do not tear down from within ongoing frame processing.
        QMetaObject::invokeMethod(this, [this, link] {
            if (link == m_current.link)
                disconnectPeer(u"The host has disconnected you."_s, Farewell::Paused);
        }, Qt::QueuedConnection);
    });
    if (m_mcpBridge)
        m_mcpBridge->setPeerName(m_name);
    if (features["control"_L1].toInt() == 1)
        link->openChannel(QLatin1String(protocol::ControlChannel));
    updatePath();
    Q_EMIT changed();
}

void GuestContext::handleControl(const QByteArray &data)
{
    const QJsonObject message = QJsonDocument::fromJson(data).object();
    const QString type = message["t"_L1].toString();
    if (type == "ready"_L1) {
        // Only now does the guest know who it is. The other channels depend on that.
        Q_EMIT ready();
        if (m_remoteMcp && m_mcpBridge)
            m_current.link->openChannel(QLatin1String(protocol::McpChannel));
        if (m_remoteFiles && m_services.transfers) {
            m_current.link->openChannel(QLatin1String(protocol::FileControlChannel));
            m_current.link->openChannel(QLatin1String(protocol::FileDataChannel));
        }
    } else if (type == "credential-ack"_L1) {
        // Handed over: from now on only the new one is valid.
        const QByteArray hash = message["hash"_L1].toString().toLatin1();
        const bool known = std::any_of(credentials.begin(), credentials.end(),
                                       [&](const auto &c) { return c.tokenHash() == hash; });
        if (known) {
            credentials.removeIf([&](const auto &c) { return c.tokenHash() != hash; });
            m_canReconnect = true;
            Q_EMIT credentialAccepted();
            Q_EMIT changed();
        }
    }
}

void GuestContext::sendCredential(const ReconnectCredential &credential)
{
    if (!m_current.link)
        return;
    QJsonObject message = credential.toJson();
    message.insert(u"t"_s, u"credential"_s);
    m_current.link->sendOn(QLatin1String(protocol::ControlChannel),
                           QJsonDocument(message).toJson(QJsonDocument::Compact));
}

void GuestContext::updatePath()
{
    if (!m_current.link)
        return;
    // It counts as relayed as soon as one side sees a relay candidate in the selected pair.
    m_path = m_current.remoteRelay ? PeerLink::Path::Relay : m_current.link->localPath();
    Q_EMIT changed();
}

void GuestContext::disconnectPeer(const QString &message, Farewell farewell)
{
    const QString reason = farewell == Farewell::Paused    ? u"paused"_s
                           : farewell == Farewell::Revoked ? u"revoked"_s
                                                           : u"ended"_s;
    if (m_bridge)
        m_bridge->shutdown(message);
    if (PeerLink *link = m_current.link; link && link->isOpen()) {
        link->send(protocol::encode(Type::Bye, 0, QJsonObject{{u"message"_s, message}, {u"reason"_s, reason}}));
        m_current.link = nullptr;
        link->disconnect(this);
        link->setParent(parent()); // still deliver errors and the goodbye, even if the guest is removed
        QTimer::singleShot(1500, link, &QObject::deleteLater);
    }
    dispose(m_next);
    dropCurrent();
    m_reservation.stop();
    m_reservedUntil = {};
    m_state = State::Disconnected;
    Q_EMIT slotLost();
    Q_EMIT changed();
}

void GuestContext::dropCurrent()
{
    if (m_bridge) {
        m_bridge->disconnect(this);
        m_bridge->dropAll();
        m_bridge->setStats(nullptr);
        m_bridge->deleteLater();
        m_bridge = nullptr;
    }
    if (m_mcpBridge)
        m_mcpBridge->detach();
    if (m_services.transfers)
        m_services.transfers->detach(m_id);
    dispose(m_current);
    m_path = PeerLink::Path::Unknown;
}

void GuestContext::dispose(Connection &connection)
{
    if (connection.link) {
        connection.link->disconnect();
        connection.link->deleteLater();
    }
    connection = {};
}
