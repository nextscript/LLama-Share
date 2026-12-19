#pragma once

#include "hostbridge.h"
#include "peerlink.h"
#include "reconnectpolicy.h"

#include <QDateTime>
#include <QObject>
#include <QSet>
#include <QTimer>

#include <optional>

class McpManager;
class McpPeerBridge;
class TransferManager;

// What the host allows a single guest. Nothing beyond the model and file offers is allowed by default.
struct GuestPermissions {
    bool model = true;
    bool files = true;          // the guest may offer files; every one still has to be accepted
    QSet<QString> mcpTools;     // "server/tool"; the tool must also be approved for sharing
};

// One guest of a share: its identity, its connection and everything that belongs only to it.
// A reconnect first builds a second connection. It replaces the old one once the guest has proven
// itself over it. Late signals of the old connection therefore never hit the new one.
class GuestContext : public QObject
{
    Q_OBJECT
public:
    enum class State { Connecting, Connected, Reconnecting, Disconnected };
    Q_ENUM(State)

    struct Services {
        LlamaServer *server = nullptr;
        InferenceScheduler *scheduler = nullptr;
        McpManager *mcp = nullptr;              // null = feature off
        TransferManager *transfers = nullptr;   // null = feature off
        QString model;
        ShareLimits limits;
        QByteArray guestKey;
    };

    GuestContext(const QString &id, const Services &services, QObject *parent = nullptr);
    ~GuestContext() override;

    QString id() const { return m_id; }
    QString shortId() const { return m_id.left(4); }
    QString name() const { return m_name; }
    State state() const { return m_state; }
    quint32 generation() const { return m_generation; }
    PeerLink::Path path() const { return m_path; }
    bool holdsSlot() const { return m_state != State::Disconnected; }
    bool canReconnect() const { return m_canReconnect; }
    QDateTime reservedUntil() const { return m_reservedUntil; }
    const InferenceStats &stats() const { return m_stats; }
    int activeRequests() const { return m_bridge ? m_bridge->activeCount() : 0; }
    int waitingRequests() const { return m_bridge ? m_bridge->waitingCount() : 0; }
    McpPeerBridge *mcpBridge() const { return m_mcpBridge; }

    GuestPermissions permissions() const { return m_permissions; }
    void setPermissions(const GuestPermissions &permissions);

    // hostNonce is empty for a first connection with an invitation.
    void connectPeer(const QByteArray &key, const IceConfig &ice, quint32 generation, const QByteArray &hostNonce);
    void handleSignal(quint32 generation, const QJsonObject &data);
    void handshakeAborted(quint32 generation);  // the guest has left the signaling service

    // A pause means: the guest keeps its access, but does not return on its own.
    enum class Farewell { Paused, Ended, Revoked };
    void disconnectPeer(const QString &message, Farewell farewell);
    void releaseReservation();                  // Reconnecting → Disconnected

    void sendCredential(const ReconnectCredential &credential);
    QList<ReconnectCredential> credentials;     // valid ones; several while a new one is being handed over

Q_SIGNALS:
    void changed();
    void signalReady(quint32 generation, const QJsonObject &data);
    void ready();                               // connected, the control channel is available
    void credentialAccepted();                  // the previous ones are no longer valid
    void slotLost();                            // now Disconnected
    void gone(const QString &reason);           // cannot return: the context can be removed
    void notice(const QString &text);

private:
    struct Connection {
        PeerLink *link = nullptr;
        quint32 generation = 0;
        bool remoteRelay = false;
    };

    void linkClosed(PeerLink *link, const QString &reason);
    void handleFrame(PeerLink *link, const QByteArray &data);
    void handleControl(const QByteArray &data);
    void promote(const QJsonObject &hello);
    void dropCurrent();
    static void dispose(Connection &connection);
    void connectionLost(const QString &reason, bool deliberate);
    void updatePath();

    QString m_id;
    Services m_services;
    QString m_name;
    State m_state = State::Connecting;
    quint32 m_generation = 0;
    Connection m_current;
    Connection m_next;
    HostBridge *m_bridge = nullptr;
    McpPeerBridge *m_mcpBridge = nullptr;
    PeerLink::Path m_path = PeerLink::Path::Unknown;
    GuestPermissions m_permissions;
    InferenceStats m_stats;
    bool m_canReconnect = false;
    bool m_remoteMcp = false;
    bool m_remoteFiles = false;
    QDateTime m_reservedUntil;

    friend class HostSession;
    int m_reserveSeconds = 120;
    QTimer m_reservation;
};
