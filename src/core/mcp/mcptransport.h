#pragma once

#include "mcpconfig.h"
#include "processtree.h"

#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QObject>
#include <QPointer>

#include <functional>
#include <memory>

class QNetworkReply;

// Carries JSON-RPC messages to one MCP server and back. Everything is asynchronous.
class McpTransport : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    using Failed = std::function<void(const QString &reason)>;

    virtual void open() = 0;
    // failed is called if this one message could not be delivered.
    virtual void send(const QByteArray &message, Failed failed) = 0;
    virtual void initialized(const QString &protocolVersion) { Q_UNUSED(protocolVersion) }
    virtual QString diagnostics() const { return {}; } // for the owner only, never for the peer

    static McpTransport *create(const McpServerConfig &config, QObject *parent);

Q_SIGNALS:
    void opened();
    void received(const QByteArray &message);
    void closed(const QString &reason);     // at most once
};

// One local process, one JSON message per line. No shell is involved.
class McpStdioTransport : public McpTransport
{
    Q_OBJECT
public:
    McpStdioTransport(const McpServerConfig &config, QObject *parent);
    ~McpStdioTransport() override;

    void open() override;
    void send(const QByteArray &message, Failed failed) override;
    QString diagnostics() const override { return QString::fromUtf8(m_errors); }

private:
    void readLines();
    void fail(const QString &reason);

    McpServerConfig m_config;
    QProcess *m_process;
    std::unique_ptr<ProcessTree> m_tree;
    QByteArray m_buffer;
    QByteArray m_errors;                    // end of stderr
    bool m_closed = false;
};

// Streamable HTTP. Answers arrive as JSON or as an event stream.
class McpHttpTransport : public McpTransport
{
    Q_OBJECT
public:
    McpHttpTransport(const McpServerConfig &config, QObject *parent);
    ~McpHttpTransport() override;

    void open() override;
    void send(const QByteArray &message, Failed failed) override;
    void initialized(const QString &protocolVersion) override;

private:
    struct Stream {
        QByteArray buffer;
        QByteArray data;
        bool overflow = false;
    };

    QNetworkRequest request() const;
    void listen();                          // notifications outside of requests
    void announced();
    void parseEvents(Stream &stream, const QByteArray &chunk);
    void fail(const QString &reason);

    McpServerConfig m_config;
    QNetworkAccessManager m_network;
    QByteArray m_session;
    QByteArray m_version;
    // Every message has its own connection, so they could overtake each other. Nothing may arrive before
    // the notification that completes the handshake.
    enum class Phase { Handshake, Announce, Announcing, Open } m_phase = Phase::Handshake;
    QList<std::pair<QByteArray, Failed>> m_held;
    int m_listenAttempts = 0;
    bool m_closed = false;
};
