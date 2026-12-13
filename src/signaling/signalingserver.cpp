#include "signalingserver.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QPointer>
#include <QWebSocket>

using namespace std::chrono_literals;

namespace {
constexpr int MaxMessageBytes = 64 * 1024;
constexpr int MaxMessagesPerMinute = 600;
constexpr int MaxOpenInvites = 8;
constexpr qint64 TombstoneMs = 24LL * 3600 * 1000; // how long "used" stays distinguishable

QString str(const char *text)
{
    return QString::fromUtf8(text);
}

QByteArray sha256(const QString &text)
{
    return QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256);
}
} // namespace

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
    if (++it->messages > MaxMessagesPerMinute) {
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
        else
            refuse(socket, str("protocol"), str("Unexpected message."));
        return;
    }

    const std::shared_ptr<Session> session = it->session;
    if (type == QLatin1String("signal")) {
        // After being kicked the guest no longer belongs to the session.
        if (it->isHost || session->guest == socket)
            send(it->isHost ? session->guest : session->host,
                 {{str("t"), str("signal")}, {str("d"), message[QLatin1String("d")].toObject()}});
    } else if (it->isHost && type == QLatin1String("invite")) {
        handleInvite(socket, message);
    } else if (it->isHost && type == QLatin1String("revoke")) {
        revokeInvites(session);
    } else if (it->isHost && type == QLatin1String("kick")) {
        if (QWebSocket *guest = std::exchange(session->guest, nullptr)) {
            send(guest, {{str("t"), str("ended")}});
            guest->close();
        }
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
    Peer &peer = m_peers[socket];
    peer.identifyTimer->stop();
    peer.isHost = true;
    peer.session = std::make_shared<Session>();
    peer.session->host = socket;
    send(socket, {{str("t"), str("hosted")}});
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
        open += invite.state == InviteState::Open && invite.session.lock() == session;
    if (open >= MaxOpenInvites)
        revokeInvites(session);
    m_invites.insert(hash, {session, InviteState::Open, m_clock.elapsed() + ttl * 1000LL});
    send(socket, {{str("t"), str("invited")}, {str("ttl"), ttl}});
}

void SignalingServer::handleJoin(QWebSocket *socket, const QJsonObject &message)
{
    const auto invite = m_invites.find(sha256(message[QLatin1String("token")].toString()).toHex());
    if (invite == m_invites.end()) {
        refuse(socket, str("invite_invalid"), str("This invitation is invalid."));
        return;
    }
    if (invite->state == InviteState::Used) {
        refuse(socket, str("invite_used"), str("This invitation has already been used."));
        return;
    }
    const std::shared_ptr<Session> session = invite->session.lock();
    if (invite->state == InviteState::Revoked || !session || !session->host) {
        refuse(socket, str("invite_revoked"), str("The host has revoked this invitation."));
        return;
    }
    if (m_clock.elapsed() >= invite->expires) {
        refuse(socket, str("invite_expired"), str("This invitation has expired."));
        return;
    }
    if (session->guest) {
        refuse(socket, str("busy"), str("Another guest is currently connecting to this host."));
        return;
    }
    invite->state = InviteState::Used;
    session->guest = socket;
    Peer &peer = m_peers[socket];
    peer.identifyTimer->stop();
    peer.session = session;

    // The service only issues TURN credentials once the invitation is accepted.
    fetchIceServers([session, guest = QPointer(socket)](const QJsonArray &ice) {
        if (!guest || session->guest != guest || !session->host)
            return;
        send(guest, {{str("t"), str("joined")}, {str("ice"), ice}});
        send(session->host, {{str("t"), str("guest")}, {str("ice"), ice}});
    });
}

void SignalingServer::revokeInvites(const std::shared_ptr<Session> &session)
{
    for (Invite &invite : m_invites) {
        if (invite.state == InviteState::Open && invite.session.lock() == session)
            invite.state = InviteState::Revoked;
    }
}

void SignalingServer::dropped(QWebSocket *socket)
{
    const Peer peer = m_peers.take(socket);
    socket->deleteLater();
    if (!peer.session)
        return;
    if (peer.isHost) {
        revokeInvites(peer.session);
        peer.session->host = nullptr;
        if (QWebSocket *guest = std::exchange(peer.session->guest, nullptr)) {
            send(guest, {{str("t"), str("ended")}});
            guest->close();
        }
    } else if (peer.session->guest == socket) {
        peer.session->guest = nullptr;
        send(peer.session->host, {{str("t"), str("guest-left")}});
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
