#pragma once

#include "localhttpserver.h"
#include "mcpclient.h"
#include "mcppeerbridge.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>

class McpManager;

// MCP server for the coding agent on this computer (Streamable HTTP on 127.0.0.1 with a token).
// Offers the tools of all local servers plus those that connected devices have shared, under
// unique names. It only passes calls on. The agent alone decides when a tool is called.
class McpLocalGateway : public QObject
{
    Q_OBJECT
public:
    struct Tool {
        QString name;               // for the agent
        QByteArray definition;      // entry for tools/list
        QPointer<McpPeerBridge> peer; // null = local
        QString server;
        QString tool;
    };

    explicit McpLocalGateway(McpManager *manager, QObject *parent = nullptr);
    ~McpLocalGateway() override;

    bool listen(quint16 port, const QByteArray &token); // 0 = any free port
    void close();
    bool isListening() const { return m_listening; }
    QString url() const;            // empty unless listening
    QByteArray token() const { return m_token; }
    QString errorString() const { return m_http.errorString(); }
    void setArtifactFolder(const QString &folder) { m_artifacts = folder; } // images etc. from local tools

    QList<Tool> tools() const;

Q_SIGNALS:
    void changed();

private:
    struct Session {
        QElapsedTimer lastUse;
        QList<QPointer<HttpExchange>> streams;
    };
    using Reply = std::function<void(const QByteArray &resultOrError, bool isError)>;

    void handle(HttpExchange *exchange);
    void handleMessage(HttpExchange *exchange, const QByteArray &session, const QByteArray &body);
    void initialize(HttpExchange *exchange, const QByteArray &id, const QByteArray &body);
    void callTool(HttpExchange *exchange, const QByteArray &session, const QByteArray &id, const QByteArray &params);
    // Collects a list ("prompts", "resources", "resourceTemplates") from all local servers.
    void collect(const QString &method, const char *key, std::function<void(const QByteArray &)> done);
    void getPrompt(const QByteArray &params, Reply reply);
    void readResource(const QByteArray &params, Reply reply);
    void notifyAll(const QByteArray &method);
    static void sendResult(HttpExchange *exchange, const QByteArray &id, const QByteArray &result, bool isError);

    McpManager *m_manager;
    LocalHttpServer m_http;
    QByteArray m_token;
    QString m_artifacts;
    bool m_listening = false;
    QHash<QByteArray, Session> m_sessions;
    QHash<QByteArray, std::function<void()>> m_running; // session + request ID → cancel
    QHash<QByteArray, QString> m_resourceOwners;        // URI → server
    QTimer m_toolsTimer;
    QTimer m_keepAlive;
};
