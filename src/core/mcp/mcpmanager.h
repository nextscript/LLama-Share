#pragma once

#include "mcpclient.h"

#include <QDateTime>
#include <QObject>
#include <QSet>

#include <optional>

class McpPeerBridge;

// Owns the configured MCP servers and decides who may call which tool.
// The local agent uses the servers' main connections. Every peer gets its own connection to a server,
// so that nobody ends up in someone else's session.
class McpManager : public QObject
{
    Q_OBJECT
public:
    struct Confirmation {
        quint64 id = 0;
        QString peer;
        QString server;
        QString tool;
        QByteArray arguments;
    };
    struct LastCall {
        QDateTime when;
        bool ok = false;
        qint64 milliseconds = 0;
        QString error;
    };

    static constexpr int MaxCalls = 16;
    static constexpr int MaxCallsPerPeer = 4;
    static constexpr int ConfirmationSeconds = 120;

    explicit McpManager(QObject *parent = nullptr);
    ~McpManager() override;

    // Off: no server runs and nothing is offered. The configuration is kept.
    void setActive(bool active);
    bool isActive() const { return m_active; }

    void setServers(const QList<McpServerConfig> &servers); // replaces everything, for loading
    const QList<McpServerConfig> &servers() const { return m_servers; }
    const McpServerConfig *server(const QString &id) const;
    McpClient *client(const QString &id) const { return m_clients.value(id); }
    // An existing server with this ID is replaced. Its connection starts anew.
    void putServer(const McpServerConfig &config);
    void removeServer(const QString &id);
    void setEnabled(const QString &id, bool enabled);
    void reconnect(const QString &id);
    void setShare(const QString &server, const QString &tool, std::optional<McpShare> share);
    int readyServers() const;

    static QString toolId(const QString &server, const QString &tool) { return server + u'/' + tool; }
    const McpTool *findTool(const QString &server, const QString &tool) const;
    std::optional<McpShare> shareOf(const QString &server, const QString &tool) const;
    LastCall lastCall(const QString &toolId) const { return m_lastCalls.value(toolId); }

    // peer == nullptr: the owner's own agent or test call. done is called exactly once.
    quint64 call(McpPeerBridge *peer, const QString &server, const QString &tool, const QByteArray &arguments,
                 McpClient::Done done, McpClient::Progress progress = {});
    void cancelCall(quint64 id);                    // without done
    void answerConfirmation(quint64 id, bool allow);

    const QList<McpPeerBridge *> &peers() const { return m_peers; }

Q_SIGNALS:
    void changed();                                 // states, for the UI
    void toolsChanged();                            // local tools or approvals
    void configChanged();                           // has to be saved
    void peersChanged();                            // tools offered by peers
    void listChanged(const QString &what);
    void confirmationNeeded(const McpManager::Confirmation &confirmation);
    void confirmationClosed(quint64 id);            // answered, cancelled or expired

private:
    friend class McpPeerBridge;
    struct Call {
        McpPeerBridge *peer = nullptr;
        QString server;
        QString tool;
        QByteArray arguments;
        McpClient::Done done;
        McpClient::Progress progress;
        QPointer<McpClient> client;
        quint64 request = 0;
        bool confirming = false;
        QElapsedTimer clock;
    };

    void addPeer(McpPeerBridge *peer);
    void removePeer(McpPeerBridge *peer);
    void dropPeerCalls(McpPeerBridge *peer);        // the peer is gone: results are worthless
    McpClient *createClient(const McpServerConfig &config);
    void closeServer(const QString &id);
    void startCall(quint64 id);
    void runCall(quint64 id);
    void finishCall(quint64 id, const McpReply &reply);
    void enforceApprovals();
    void retryLater(const QString &id);

    QList<McpServerConfig> m_servers;
    QHash<QString, McpClient *> m_clients;
    QHash<QString, int> m_retries;
    QHash<std::pair<McpPeerBridge *, QString>, McpClient *> m_peerClients;
    QList<McpPeerBridge *> m_peers;
    QHash<quint64, Call> m_calls;
    QHash<QString, LastCall> m_lastCalls;
    quint64 m_nextCall = 1;
    bool m_active = false;
};
