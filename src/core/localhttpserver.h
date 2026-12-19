#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

class LocalHttpServer;

// An HTTP request with its response. Each connection carries exactly one request
// (Connection: close). This makes a close by the agent unambiguously a cancellation.
class HttpExchange : public QObject
{
    Q_OBJECT
public:
    QByteArray method() const { return m_method; }
    QByteArray path() const { return m_path; }
    const QByteArray &body() const { return m_body; }
    QByteArray header(const QByteArray &lowerCaseName) const { return m_headers.value(lowerCaseName); }
    void clearBody() { m_body = QByteArray(); }

    void respond(int status, const QByteArray &contentType, const QByteArray &body,
                 const QByteArray &extraHeaders = {});
    void respondError(int status, const QString &code, const QString &message);

    // Chunked response. Without finish() the agent sees an aborted response.
    void begin(int status, const QByteArray &contentType, const QByteArray &extraHeaders = {});
    void write(const QByteArray &data);
    void finish();
    void abort();

    bool headersSent() const { return m_headersSent; }
    qint64 unsentBytes() const;

Q_SIGNALS:
    void clientGone(); // the agent closed before the end of the response

private:
    friend class LocalHttpServer;
    HttpExchange(LocalHttpServer *server, QTcpSocket *socket);

    void readMore();
    bool parseHead();
    void parseChunked();
    void refuse(int status, const QString &code, const QString &message);
    void ready();
    void close();

    LocalHttpServer *m_server;
    QPointer<QTcpSocket> m_socket;
    QTimer m_timeout;
    QTimer m_drain; // runs until a rejected request stops sending
    QByteArray m_buffer;
    QByteArray m_method;
    QByteArray m_path;
    QHash<QByteArray, QByteArray> m_headers;
    QByteArray m_body;
    qint64 m_contentLength = 0;
    bool m_chunkedBody = false;
    bool m_http10 = false;
    bool m_headDone = false;
    bool m_requestDone = false;
    bool m_headersSent = false;
    bool m_responseDone = false;
};

// Small HTTP/1.1 server for loopback that checks the Host header and bearer token.
// It deliberately grants no CORS access.
class LocalHttpServer : public QObject
{
    Q_OBJECT
public:
    explicit LocalHttpServer(QObject *parent = nullptr);

    bool listen(quint16 port); // 127.0.0.1, 0 = any free port
    void close();
    quint16 port() const { return m_port; }
    bool portInUse() const { return m_server.serverError() == QAbstractSocket::AddressInUseError; }
    QString errorString() const { return m_server.errorString(); }

    void setToken(const QByteArray &token) { m_token = token; }
    void setMaxBodyBytes(qint64 bytes) { m_maxBody = bytes; }
    // Name of the environment variable in the message about a wrong token.
    void setTokenVariable(const QString &name) { m_tokenVariable = name; }

Q_SIGNALS:
    void requestReady(HttpExchange *exchange);

private:
    friend class HttpExchange;
    static constexpr int MaxConnections = 64;

    QTcpServer m_server;
    QByteArray m_token;
    QString m_tokenVariable = QStringLiteral("LLAMA_SHARE_TOKEN");
    qint64 m_maxBody = 16LL * 1024 * 1024;
    quint16 m_port = 0;
    int m_connections = 0;
};
