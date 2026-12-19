#pragma once

#include "guestcontext.h"
#include "iceconfig.h"
#include "invitation.h"
#include "llamaserver.h"
#include "signalingclient.h"

#include <QDateTime>
#include <QMap>
#include <QObject>
#include <QTimer>

struct HostConfig {
    QUrl serverUrl;
    QByteArray apiKey;
    QByteArray guestKey;       // fixed key for the guest's local API, empty = random token per session
    QString model;
    ShareLimits limits;
    QUrl signalingUrl;         // what guests use
    QUrl signalingConnectUrl;  // the host's own, shorter way there, empty = signalingUrl
    QString signalingSecret;   // only needed if the service restricts hosts
    IceConfig ice;
    int inviteTtlSeconds = 600;
    int maxGuests = 4;
    bool allowReconnect = true;
    int reserveSeconds = 120;  // how long a lost guest keeps its slot
    int credentialHours = 24;
    bool shareMcp = true;      // only makes the channel available, tools are approved individually
    bool shareFiles = true;
};

// One share: one model for several guests that come and go independently of each other.
class HostSession : public QObject
{
    Q_OBJECT
public:
    enum class State { Idle, Starting, Active, Ended };
    Q_ENUM(State)

    struct OpenInvitation {
        QByteArray id;
        QString link;
        QDateTime expires;
    };

    explicit HostSession(QObject *parent = nullptr);
    ~HostSession() override;

    void setMcpManager(McpManager *manager) { m_mcp = manager; } // before start()
    TransferManager *transfers() const { return m_transfers; }

    void start(const HostConfig &config);
    void stop();
    void setMaxGuests(int count);            // does not disconnect anyone
    void setQueueLimits(int maxActive, int maxQueuedPerGuest, int maxQueuedTotal);
    // Registers the share with another signaling service. Connected guests stay and learn the new address.
    void moveSignaling(const QUrl &url, const QUrl &connectUrl = {});

    // Creates a new one-time invitation; result via invitationReady().
    void requestInvitation();
    void revokeInvitation(const QByteArray &id);
    QList<OpenInvitation> invitations() const;

    QList<GuestContext *> guests() const { return m_guests; }
    GuestContext *guest(const QString &id) const;
    void disconnectGuest(const QString &id); // the guest may return with its access
    void revokeGuest(const QString &id);     // for good

    State state() const { return m_state; }
    bool serverReachable() const { return m_serverReachable; }
    bool signalingOnline() const { return m_hosted; }
    QString signalingProblem() const { return m_signalingProblem; } // last reason while offline
    bool supportsManyGuests() const { return m_multi; } // false = signaling service 0.1.0
    int maxGuests() const { return m_multi ? m_config.maxGuests : 1; }
    int connectedGuests() const;
    int usedSlots() const;
    bool hasGuest() const { return connectedGuests() > 0; }
    bool guestConnecting() const { return usedSlots() > connectedGuests(); }
    int activeRequests() const { return m_scheduler.active(); }
    int waitingRequests() const { return m_scheduler.waiting(); }
    const HostConfig &config() const { return m_config; }

Q_SIGNALS:
    void changed();
    void invitationReady(const QString &link, const QDateTime &expiresAt);
    void notice(const QString &text);        // notices and errors for the UI

private:
    struct PendingInvitation {
        Invitation invitation;
        QDateTime expires;                   // invalid until the service has confirmed
    };

    void connectSignaling();
    void handleSignaling(const QString &type, const QJsonObject &message);
    void signalingClosed(const QString &reason);
    void hosted(const QJsonObject &message);
    void guestArrived(const QJsonObject &message);
    GuestContext *addGuest(const QString &id);
    void removeGuest(GuestContext *guest);
    void issueCredential(GuestContext *guest);
    void publishCredentials(const GuestContext *guest);
    void leaveSignaling();
    void housekeeping();

    HostConfig m_config;
    State m_state = State::Idle;
    SignalingClient m_signaling;
    LlamaServer m_server;
    LlamaServer m_probe;                     // separate channel so that checks do not interfere
    InferenceScheduler m_scheduler;
    McpManager *m_mcp = nullptr;
    TransferManager *m_transfers;
    QList<GuestContext *> m_guests;
    QMap<QByteArray, PendingInvitation> m_invitations; // key: hash of the token
    QString m_share;
    QString m_resume;                        // proves to the service that this is our room
    bool m_multi = true;
    bool m_hosted = false;
    QString m_signalingProblem;
    bool m_serverReachable = true;
    QTimer m_reconnect;
    QTimer m_serverTimer;
    int m_reconnectDelay = 1000;
};
