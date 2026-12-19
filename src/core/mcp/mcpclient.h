#pragma once

#include "mcptransport.h"

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QTimer>

#include <functional>

// A discovered tool. The JSON parts stay exactly as the server wrote them.
struct McpTool {
    QString name;
    QString title;
    QString description;
    QByteArray inputSchema;
    QByteArray definition;      // whole entry from tools/list
    // Claims of the server. They are shown, but never decide about permissions.
    bool claimsReadOnly = false;
    bool claimsDestructive = false;

    static bool parse(const QByteArray &definition, McpTool *tool);
};

struct McpReply {
    bool ok = false;
    QByteArray result;          // JSON
    int code = 0;               // JSON-RPC error
    QString message;
};

// Connection to one MCP server as a client: handshake, tool discovery, calls.
class McpClient : public QObject
{
    Q_OBJECT
public:
    enum class State { Off, Connecting, Ready, Failed };
    Q_ENUM(State)
    using Done = std::function<void(const McpReply &)>;
    using Progress = std::function<void(const QByteArray &params)>;

    explicit McpClient(const McpServerConfig &config, QObject *parent = nullptr);
    ~McpClient() override;

    void open();
    void close();

    // done is called exactly once, unless the client is destroyed. Nothing is ever repeated.
    quint64 request(const QString &method, const QByteArray &params, Done done, Progress progress = {});
    quint64 callTool(const QString &tool, const QByteArray &arguments, Done done, Progress progress = {});
    void cancel(quint64 id);
    void refreshTools();

    State state() const { return m_state; }
    QString error() const { return m_error; }
    QString diagnostics() const { return m_transport ? m_transport->diagnostics() : m_lastDiagnostics; }
    QString serverName() const { return m_serverName; }
    QString protocolVersion() const { return m_protocol; }
    const QList<McpTool> &tools() const { return m_tools; }
    bool hasCapability(const char *name) const { return m_capabilities.contains(QLatin1String(name)); }
    const McpServerConfig &config() const { return m_config; }

    static QStringList supportedVersions();

Q_SIGNALS:
    void stateChanged();
    void toolsChanged();
    void listChanged(const QString &what);  // "prompts" or "resources"

private:
    struct Pending {
        Done done;
        Progress progress;
        qint64 deadline = 0;
        bool handshake = false;
    };

    void initialize();
    void receive(const QByteArray &message);
    void finish(quint64 id, const McpReply &reply);
    void loadTools(const QByteArray &cursor, QList<McpTool> found, int page);
    void fail(const QString &reason);
    void shutDown(const QString &reason);

    McpServerConfig m_config;
    McpTransport *m_transport = nullptr;
    State m_state = State::Off;
    QString m_error;
    QString m_lastDiagnostics;
    QString m_serverName;
    QString m_protocol;
    QStringList m_capabilities;
    QList<McpTool> m_tools;
    QHash<quint64, Pending> m_pending;
    quint64 m_nextId = 1;
    bool m_loadingTools = false;
    bool m_toolsOutdated = false;
    QElapsedTimer m_clock;
    QTimer m_timeouts;
    QTimer m_refresh;
};
