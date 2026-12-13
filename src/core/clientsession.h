#pragma once

#include "clientbridge.h"
#include "iceconfig.h"
#include "invitation.h"
#include "localhttpserver.h"
#include "peerlink.h"
#include "signalingclient.h"

#include <QObject>

struct ClientConfig {
    QString invitation;
    QString guestName;
    quint16 port = 8787;
    IceConfig ice;
};

// A guest's connection: redeem the invitation, establish WebRTC, offer the local API.
class ClientSession : public QObject
{
    Q_OBJECT
public:
    enum class State { Idle, Connecting, Connected, Disconnected, InvalidInvitation };
    Q_ENUM(State)

    explicit ClientSession(QObject *parent = nullptr);
    ~ClientSession() override;

    void start(const ClientConfig &config);
    void stop();

    State state() const { return m_state; }
    QString reason() const { return m_reason; } // reason for the disconnect or the invalid invitation
    PeerLink::Path path() const { return m_path; }
    QString model() const { return m_model; }
    int contextTokens() const { return m_contextTokens; }
    int maxOutputTokens() const { return m_maxOutputTokens; }
    QByteArray token() const { return m_token; }
    bool hasFixedToken() const { return m_fixedToken; } // set by the host, stays the same across sessions
    QString apiUrl() const;                     // empty unless the API is running

Q_SIGNALS:
    void changed();
    void portConflict(quint16 port);            // the invitation has not been used up yet

private:
    void handleSignaling(const QString &type, const QJsonObject &message);
    void startPeer(const QJsonArray &iceServers);
    void handleFrame(const QByteArray &data);
    void updatePath();
    void end(State state, const QString &reason);

    ClientConfig m_config;
    Invitation m_invitation;
    State m_state = State::Idle;
    QString m_reason;
    SignalingClient m_signaling;
    LocalHttpServer m_http;
    ClientBridge m_bridge;
    PeerLink *m_link = nullptr;
    bool m_remoteRelay = false;
    PeerLink::Path m_path = PeerLink::Path::Unknown;
    QString m_model;
    int m_contextTokens = 0;
    int m_maxOutputTokens = 0;
    QByteArray m_token;
    bool m_fixedToken = false;
};
