#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSslConfiguration>
#include <QTimer>
#include <QWebSocketServer>

#include <functional>
#include <memory>

struct SignalingConfig {
    QHostAddress address = QHostAddress(QHostAddress::LocalHost);
    quint16 port = 8790;
    bool useTls = false;            // without TLS: loopback or behind a TLS proxy
    QSslConfiguration tls;
    QString hostSecret;             // if set, hosts need this secret
    QJsonArray staticIceServers;    // e.g. your own coturn
    QString turnKeyId;              // Cloudflare Realtime
    QString turnApiToken;
    int turnTtlSeconds = 12 * 3600;
    int maxInviteTtlSeconds = 24 * 3600;
    int maxConnections = 1000;
};

// Relays session joins, SDP and ICE candidates between a host and its guest.
// Model requests never pass through this service. Everything is kept in memory only.
class SignalingServer : public QObject
{
    Q_OBJECT
public:
    explicit SignalingServer(const SignalingConfig &config, QObject *parent = nullptr);
    ~SignalingServer() override;

    bool listen(QString *error = nullptr);
    quint16 port() const { return m_server.serverPort(); }

private:
    struct Session {
        QWebSocket *host = nullptr;
        QWebSocket *guest = nullptr;
    };
    struct Peer {
        std::shared_ptr<Session> session;
        bool isHost = false;
        bool alive = true;
        int messages = 0;
        QTimer *identifyTimer = nullptr;
    };
    enum class InviteState { Open, Used, Revoked };
    struct Invite {
        std::weak_ptr<Session> session;
        InviteState state = InviteState::Open;
        qint64 expires = 0;         // m_clock, milliseconds
    };

    void accept(QWebSocket *socket);
    void handle(QWebSocket *socket, const QString &text);
    void handleHost(QWebSocket *socket, const QJsonObject &message);
    void handleInvite(QWebSocket *socket, const QJsonObject &message);
    void handleJoin(QWebSocket *socket, const QJsonObject &message);
    void revokeInvites(const std::shared_ptr<Session> &session);
    void dropped(QWebSocket *socket);
    void fetchIceServers(std::function<void(const QJsonArray &)> done);
    void housekeeping();

    static void send(QWebSocket *socket, const QJsonObject &message);
    static void refuse(QWebSocket *socket, const QString &code, const QString &message);

    SignalingConfig m_config;
    QWebSocketServer m_server;
    QNetworkAccessManager m_network;
    QHash<QWebSocket *, Peer> m_peers;
    QHash<QByteArray, Invite> m_invites; // key: SHA-256 of the token
    QElapsedTimer m_clock;               // independent of system time changes
    QTimer m_housekeeping;
};
