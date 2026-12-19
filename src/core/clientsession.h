#pragma once

#include "clientbridge.h"
#include "iceconfig.h"
#include "invitation.h"
#include "localhttpserver.h"
#include "peerlink.h"
#include "reconnectpolicy.h"
#include "signalingclient.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <optional>

class McpManager;
class McpPeerBridge;
class TransferManager;

struct ClientConfig {
    QString invitation;
    QString guestName;
    quint16 port = 8787;
    IceConfig ice;
    ReconnectPolicy reconnect;
    bool shareMcp = true;      // only makes the channel available, tools are approved individually
    bool shareFiles = true;
    // How long to retry until the signaling service is reached for the first time. A new public address
    // (Quick Tunnel) comes and goes for a while. Default: 90 s for wss://, no retry on the home network.
    std::optional<int> joinPatienceMs;
};

// Everything a guest needs to return after an app restart. Contains secrets.
struct SavedAccess {
    ReconnectCredential credential;
    QByteArray localToken;     // the agent's configuration stays valid

    bool isValid() const { return credential.isValid() && isValidGuestKey(localToken); }
    QByteArray toJson() const;
    static SavedAccess fromJson(const QByteArray &json);
};

// A guest's connection: redeem the invitation, establish WebRTC, offer the local API.
// After an interruption it returns with the access the host has issued. Port and token of the
// local API stay the same meanwhile, requests are answered with 503.
class ClientSession : public QObject
{
    Q_OBJECT
public:
    enum class State { Idle, Connecting, Connected, Reconnecting, Disconnected, InvalidInvitation };
    Q_ENUM(State)

    explicit ClientSession(QObject *parent = nullptr);
    ~ClientSession() override;

    void setMcpManager(McpManager *manager);    // before start()
    McpPeerBridge *mcpBridge() const { return m_mcpBridge; }
    TransferManager *transfers() const { return m_transfers; }

    void start(const ClientConfig &config);
    void resume(const ClientConfig &config, const SavedAccess &access); // without an invitation
    void stop();
    void reconnectNow();
    void setAutoReconnect(bool enabled);

    State state() const { return m_state; }
    QString reason() const { return m_reason; } // reason for the disconnect or the invalid invitation
    bool canReconnect() const { return m_access.isValid(); }
    int reconnectAttempt() const { return m_attempt; }
    int secondsToNextAttempt() const;           // -1 = an attempt is running
    const SavedAccess &access() const { return m_access; }

    PeerLink::Path path() const { return m_path; }
    QString model() const { return m_model; }
    int contextTokens() const { return m_contextTokens; }
    int maxOutputTokens() const { return m_maxOutputTokens; }
    QByteArray token() const { return m_token; }
    bool hasFixedToken() const { return m_fixedToken; } // set by the host, stays the same across sessions
    QString apiUrl() const;                     // empty unless the API is running
    QString guestId() const { return m_guestId; }

Q_SIGNALS:
    void changed();
    void portConflict(quint16 port);            // the invitation has not been used up yet
    void accessChanged();                       // access() is new or has become invalid

private:
    bool openLocalApi(const QByteArray &token);
    void connectSignaling();
    void handleSignaling(const QString &type, const QJsonObject &message);
    void startPeer(const QJsonArray &iceServers);
    void handleFrame(const QByteArray &data);
    void handleHello(const QJsonObject &hello);
    void handleControl(const QByteArray &data);
    void sendReady();
    void updatePath();
    bool retryJoin(const QString &reason);
    void connectionLost(const QString &reason);
    void forgetAccess();
    void dropLink(bool lingering);
    void end(State state, const QString &reason);

    ClientConfig m_config;
    Invitation m_invitation;
    SavedAccess m_access;
    State m_state = State::Idle;
    QString m_reason;
    SignalingClient m_signaling;
    LocalHttpServer m_http;
    ClientBridge m_bridge;
    PeerLink *m_link = nullptr;
    McpManager *m_mcp = nullptr;
    McpPeerBridge *m_mcpBridge = nullptr;
    TransferManager *m_transfers;
    QTimer m_retry;
    QElapsedTimer m_joinClock;
    bool m_joinSent = false;    // the invitation may have been used up
    int m_attempt = 0;
    QByteArray m_nonce;
    quint32 m_generation = 0;
    bool m_helloSeen = false;
    bool m_readySent = false;
    bool m_remoteRelay = false;
    PeerLink::Path m_path = PeerLink::Path::Unknown;
    QString m_guestId;
    QString m_model;
    int m_contextTokens = 0;
    int m_maxOutputTokens = 0;
    QByteArray m_token;
    bool m_fixedToken = false;
};
