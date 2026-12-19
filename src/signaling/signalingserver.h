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
    int hostGraceMs = 120 * 1000;   // how long a room waits for its host to return
};

// Relays session joins, SDP and ICE candidates between a host and its guests.
// Model requests never pass through this service. Everything is kept in memory only.
//
// A host that announces "multi" gets a room with a share ID and several guests. The service counts
// the slots, the host decides when one becomes free again: a guest closes its socket here as soon as
// its WebRTC connection is up. Hosts without "multi" (0.1.0) keep the old behavior with one guest.
class SignalingServer : public QObject
{
    Q_OBJECT
public:
    explicit SignalingServer(const SignalingConfig &config, QObject *parent = nullptr);
    ~SignalingServer() override;

    bool listen(QString *error = nullptr);
    quint16 port() const { return m_server.serverPort(); }

private:
    struct Guest {
        QWebSocket *socket = nullptr;   // only during the handshake
        quint32 generation = 0;         // increases with every connection attempt
        bool slot = false;
        bool revoked = false;
        QList<QByteArray> verifiers;    // SHA-256 of the reconnect tokens
    };
    struct Session {
        QString share;                  // empty for old hosts
        QByteArray resumeHash;
        int maxGuests = 1;
        QWebSocket *host = nullptr;
        qint64 hostLostAt = 0;
        QHash<QString, Guest> guests;

        bool multi() const { return !share.isEmpty(); }
        int usedSlots() const;
    };
    struct Peer {
        std::shared_ptr<Session> session;
        bool isHost = false;
        QString guest;
        quint32 generation = 0;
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
    void handleRoom(QWebSocket *socket, const QString &type, const QJsonObject &message);
    void handleJoin(QWebSocket *socket, const QJsonObject &message);
    void handleReconnect(QWebSocket *socket, const QJsonObject &message);
    void admit(QWebSocket *socket, const std::shared_ptr<Session> &session, const QString &guest,
               const QJsonObject &hostInfo);
    void dismiss(const std::shared_ptr<Session> &session, const QString &guest, const QString &reason);
    void endSession(const std::shared_ptr<Session> &session);
    std::shared_ptr<Session> room(const QString &share);
    void revokeInvites(const std::shared_ptr<Session> &session, const QByteArray &hash = {});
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
    QHash<QString, std::shared_ptr<Session>> m_rooms; // key: share ID
    QElapsedTimer m_clock;               // independent of system time changes
    QTimer m_housekeeping;
};
