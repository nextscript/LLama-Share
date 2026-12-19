#include "localhttpserver.h"

#include "invitation.h"
#include "protocol.h"

#include <QHostAddress>
#include <QNetworkProxy>

using namespace std::chrono_literals;

namespace {
constexpr qsizetype MaxHead = 64 * 1024;

QByteArray reasonPhrase(int status)
{
    switch (status) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 413: return "Content Too Large";
    case 421: return "Misdirected Request";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    default: return "Status";
    }
}

// Values supplied by the host must not inject additional headers.
QByteArray safeHeaderValue(QByteArray value)
{
    for (char &c : value) {
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e)
            c = ' ';
    }
    return value.trimmed();
}
} // namespace

HttpExchange::HttpExchange(LocalHttpServer *server, QTcpSocket *socket)
    : QObject(server), m_server(server), m_socket(socket)
{
    socket->setParent(this);
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    m_timeout.setSingleShot(true);
    m_timeout.start(30s);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        if (m_responseDone || m_headersSent)
            abort();
        else
            refuse(408, QStringLiteral("timeout"),
                   QStringLiteral("The request did not arrive completely."));
    });
    m_drain.setSingleShot(true);
    m_drain.setInterval(1s);
    connect(&m_drain, &QTimer::timeout, socket, &QTcpSocket::disconnectFromHost);
    connect(socket, &QTcpSocket::readyRead, this, &HttpExchange::readMore);
    connect(socket, &QTcpSocket::disconnected, this, [this] {
        if (m_requestDone && !std::exchange(m_responseDone, true))
            Q_EMIT clientGone();
        m_responseDone = true;
        deleteLater();
    });
}

void HttpExchange::readMore()
{
    if (m_responseDone || m_requestDone) {
        m_socket->readAll(); // discard the rest of a rejected request
        if (m_drain.isActive())
            m_drain.start();
        return;
    }
    m_buffer += m_socket->readAll();
    if (!m_headDone && !parseHead())
        return;
    if (m_chunkedBody) {
        parseChunked();
        return;
    }
    m_body += m_buffer;
    m_buffer.clear();
    if (m_body.size() >= m_contentLength) {
        m_body.truncate(m_contentLength);
        ready();
    }
}

bool HttpExchange::parseHead()
{
    const qsizetype end = m_buffer.indexOf("\r\n\r\n");
    if (end > MaxHead || (end < 0 && m_buffer.size() > MaxHead)) {
        refuse(431, QStringLiteral("headers_too_large"),
               QStringLiteral("The HTTP headers are too large."));
        return false;
    }
    if (end < 0)
        return false;
    const QList<QByteArray> lines = m_buffer.left(end).split('\n');
    m_buffer.remove(0, end + 4);
    m_headDone = true;

    const auto bad = [this] {
        refuse(400, QStringLiteral("bad_request"), QStringLiteral("Invalid HTTP request."));
        return false;
    };
    const QList<QByteArray> requestLine = lines[0].trimmed().split(' ');
    if (requestLine.size() != 3 || !requestLine[2].startsWith("HTTP/1."))
        return bad();
    m_method = requestLine[0];
    m_path = requestLine[1].split('?').first();
    m_http10 = requestLine[2] == "HTTP/1.0";

    QByteArray host, authorization;
    bool hostSeen = false, lengthSeen = false, expectContinue = false;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const qsizetype colon = lines[i].indexOf(':');
        if (colon <= 0)
            return bad();
        const QByteArray name = lines[i].left(colon).toLower();
        const QByteArray value = lines[i].mid(colon + 1).trimmed();
        m_headers.insert(name, value);
        if (name == "host") {
            if (std::exchange(hostSeen, true))
                return bad();
            host = value.toLower();
        } else if (name == "authorization") {
            authorization = value;
        } else if (name == "content-length") {
            bool ok = false;
            m_contentLength = value.toLongLong(&ok);
            if (!ok || m_contentLength < 0 || std::exchange(lengthSeen, true))
                return bad();
        } else if (name == "transfer-encoding") {
            if (value.toLower() != "chunked")
                return bad();
            m_chunkedBody = true;
        } else if (name == "expect") {
            expectContinue = value.toLower() == "100-continue";
        }
    }
    if (m_chunkedBody && lengthSeen)
        return bad();

    // Protection against DNS rebinding: only our own loopback address is a valid host.
    const QByteArray port = QByteArray::number(m_server->port());
    if (host != "127.0.0.1:" + port && host != "localhost:" + port) {
        refuse(421, QStringLiteral("invalid_host"), QStringLiteral("Invalid Host header."));
        return false;
    }
    if (m_server->m_token.isEmpty() || authorization.left(7).toLower() != "bearer "
        || !constantTimeEquals(authorization.mid(7).trimmed(), m_server->m_token)) {
        refuse(401, QStringLiteral("invalid_api_key"),
               QStringLiteral("The local API token is missing or wrong. It belongs in the environment "
                              "variable %1. Llama Share shows the current one.").arg(m_server->m_tokenVariable));
        return false;
    }
    if (m_contentLength > m_server->m_maxBody) {
        refuse(413, QStringLiteral("request_too_large"),
               QStringLiteral("The request exceeds the limit of %1 MiB.")
                   .arg(m_server->m_maxBody / (1024 * 1024)));
        return false;
    }
    if (expectContinue)
        m_socket->write("HTTP/1.1 100 Continue\r\n\r\n");
    return true;
}

void HttpExchange::parseChunked()
{
    qsizetype pos = 0; // trim only at the end, otherwise every chunk costs a copy
    const auto bad = [this] {
        refuse(400, QStringLiteral("bad_request"), QStringLiteral("Invalid HTTP request."));
    };
    for (;;) {
        const qsizetype lineEnd = m_buffer.indexOf("\r\n", pos);
        if (lineEnd < 0) {
            if (m_buffer.size() - pos > 1024)
                return bad();
            break;
        }
        bool ok = false;
        const qint64 size = m_buffer.mid(pos, lineEnd - pos).split(';').first().trimmed().toLongLong(&ok, 16);
        if (!ok || size < 0)
            return bad();
        if (size > m_server->m_maxBody - m_body.size()) {
            refuse(413, QStringLiteral("request_too_large"),
                   QStringLiteral("The request exceeds the limit of %1 MiB.")
                       .arg(m_server->m_maxBody / (1024 * 1024)));
            return;
        }
        if (size == 0) {
            ready(); // trailers are ignored
            return;
        }
        const qsizetype next = lineEnd + 2 + size + 2;
        if (m_buffer.size() < next)
            break;
        m_body.append(m_buffer.constData() + lineEnd + 2, size);
        pos = next;
    }
    m_buffer.remove(0, pos);
}

void HttpExchange::ready()
{
    m_requestDone = true;
    m_buffer.clear();
    m_timeout.stop();
    Q_EMIT m_server->requestReady(this);
}

void HttpExchange::refuse(int status, const QString &code, const QString &message)
{
    m_buffer.clear();
    respondError(status, code, message);
}

void HttpExchange::respond(int status, const QByteArray &contentType, const QByteArray &body,
                           const QByteArray &extraHeaders)
{
    if (m_responseDone || m_headersSent || !m_socket)
        return;
    m_headersSent = true;
    m_socket->write("HTTP/1.1 " + QByteArray::number(status) + ' ' + reasonPhrase(status)
                    + "\r\nContent-Type: " + safeHeaderValue(contentType)
                    + "\r\nContent-Length: " + QByteArray::number(body.size())
                    + "\r\nCache-Control: no-store\r\nConnection: close\r\n" + extraHeaders + "\r\n"
                    + body);
    close();
}

void HttpExchange::respondError(int status, const QString &code, const QString &message)
{
    QByteArray extra;
    if (status == 401)
        extra = "WWW-Authenticate: Bearer\r\n";
    else if (status == 429)
        extra = "Retry-After: 5\r\n";
    else if (status == 503)
        extra = "Retry-After: 3\r\n";
    respond(status, "application/json; charset=utf-8", protocol::openAiError(status, code, message),
            extra);
}

void HttpExchange::begin(int status, const QByteArray &contentType, const QByteArray &extraHeaders)
{
    if (m_responseDone || m_headersSent || !m_socket)
        return;
    m_headersSent = true;
    m_socket->write("HTTP/1.1 " + QByteArray::number(status) + ' ' + reasonPhrase(status)
                    + "\r\nContent-Type: " + safeHeaderValue(contentType)
                    + "\r\nCache-Control: no-store\r\nConnection: close\r\n" + extraHeaders
                    + (m_http10 ? QByteArray() : QByteArray("Transfer-Encoding: chunked\r\n"))
                    + "\r\n");
}

void HttpExchange::write(const QByteArray &data)
{
    if (m_responseDone || !m_headersSent || !m_socket || data.isEmpty())
        return;
    if (m_http10)
        m_socket->write(data);
    else
        m_socket->write(QByteArray::number(data.size(), 16) + "\r\n" + data + "\r\n");
}

void HttpExchange::finish()
{
    if (m_responseDone || !m_socket)
        return;
    if (!m_http10)
        m_socket->write("0\r\n\r\n");
    close();
}

void HttpExchange::close()
{
    m_responseDone = true;
    m_timeout.start(30s);
    if (m_requestDone) {
        m_socket->disconnectFromHost(); // sends all data first
        return;
    }
    // The agent may still be sending. Closing immediately would discard the response via RST.
    m_socket->flush();
    m_drain.start();
}

void HttpExchange::abort()
{
    m_responseDone = true;
    if (m_socket)
        m_socket->abort();
    deleteLater();
}

qint64 HttpExchange::unsentBytes() const
{
    return m_socket ? m_socket->bytesToWrite() : 0;
}

LocalHttpServer::LocalHttpServer(QObject *parent) : QObject(parent)
{
    m_server.setProxy(QNetworkProxy::NoProxy);
    connect(&m_server, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket *socket = m_server.nextPendingConnection()) {
            if (m_connections >= MaxConnections) {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            ++m_connections;
            auto *exchange = new HttpExchange(this, socket);
            connect(exchange, &QObject::destroyed, this, [this] { --m_connections; });
            if (socket->bytesAvailable() > 0)
                exchange->readMore();
        }
    });
}

bool LocalHttpServer::listen(quint16 port)
{
    const bool ok = m_server.listen(QHostAddress::LocalHost, port);
    m_port = ok ? m_server.serverPort() : 0;
    return ok;
}

void LocalHttpServer::close()
{
    m_server.close();
}
