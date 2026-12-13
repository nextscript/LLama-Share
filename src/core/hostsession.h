#pragma once

#include "hostbridge.h"
#include "iceconfig.h"
#include "invitation.h"
#include "llamaserver.h"
#include "peerlink.h"
#include "signalingclient.h"

#include <QDateTime>
#include <QObject>
#include <QTimer>

#include <optional>

struct HostConfig {
    QUrl serverUrl;
    QByteArray apiKey;
    QByteArray guestKey;       // fixed key for the guest's local API, empty = random token per session
    QString model;
    ShareLimits limits;
    QUrl signalingUrl;
    QString signalingSecret;   // only needed if the service restricts hosts
    IceConfig ice;
    int inviteTtlSeconds = 600;
};

// One share: one model, at most one guest.
class HostSession : public QObject
{
    Q_OBJECT
public:
    enum class State { Idle, Starting, Active, Ended };
    Q_ENUM(State)

    explicit HostSession(QObject *parent = nullptr);
    ~HostSession() override;

    void start(const HostConfig &config);
    void stop();
    void disconnectGuest();

    // Returns the open invitation or requests a new one; result via invitationReady().
    void requestInvitation();

    State state() const { return m_state; }
    bool serverReachable() const { return m_serverReachable; }
    bool signalingOnline() const { return m_hosted; }
    bool hasGuest() const { return m_guestReady; }
    bool guestConnecting() const { return m_link && !m_guestReady; }
    QString guestName() const { return m_guestName; }
    PeerLink::Path path() const { return m_path; }
    int activeRequests() const { return m_bridge ? m_bridge->activeCount() : 0; }
    int waitingRequests() const { return m_bridge ? m_bridge->waitingCount() : 0; }
    const HostConfig &config() const { return m_config; }

Q_SIGNALS:
    void changed();
    void invitationReady(const QString &link, const QDateTime &expiresAt);
    void notice(const QString &text);        // notices and errors for the UI

private:
    void connectSignaling();
    void handleSignaling(const QString &type, const QJsonObject &message);
    void signalingClosed(const QString &reason);
    void startPeer(const QJsonArray &iceServers);
    void handleFrame(const QByteArray &data);
    void updatePath();
    void dropGuest(const QString &message);  // ends the peer session gracefully
    void cleanupPeer();
    void checkServer();

    HostConfig m_config;
    State m_state = State::Idle;
    SignalingClient m_signaling;
    LlamaServer m_server;
    LlamaServer m_probe;                     // separate channel so that checks do not interfere
    HostBridge *m_bridge = nullptr;
    PeerLink *m_link = nullptr;
    std::optional<Invitation> m_invitation;  // open and not used yet
    QDateTime m_inviteExpires;
    QByteArray m_acceptedKey;
    bool m_invitePending = false;
    bool m_hosted = false;
    bool m_serverReachable = true;
    bool m_guestReady = false;
    bool m_remoteRelay = false;
    PeerLink::Path m_path = PeerLink::Path::Unknown;
    QString m_guestName;
    QTimer m_reconnect;
    QTimer m_serverTimer;
    int m_reconnectDelay = 1000;
};
