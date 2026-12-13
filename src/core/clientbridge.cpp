#include "clientbridge.h"

#include <QJsonObject>

using protocol::Type;

namespace {
// How much may pile up when the agent does not read its response.
constexpr qint64 MaxUnsent = 32LL * 1024 * 1024;
}

ClientBridge::ClientBridge(LocalHttpServer *server, QObject *parent) : QObject(parent)
{
    setTransport(nullptr, nullptr);
    connect(server, &LocalHttpServer::requestReady, this, &ClientBridge::accept);
}

void ClientBridge::setTransport(std::function<void(const QByteArray &)> send,
                                std::function<bool()> canSend)
{
    m_send = send ? std::move(send) : [](const QByteArray &) {};
    m_canSend = canSend ? std::move(canSend) : [] { return false; };
}

void ClientBridge::accept(HttpExchange *exchange)
{
    const bool models = exchange->path() == "/v1/models";
    const bool chat = exchange->path() == "/v1/chat/completions";
    if (!models && !chat) {
        exchange->respondError(404, QStringLiteral("not_found"),
                               QStringLiteral("This route is not shared."));
        return;
    }
    if (exchange->method() != (models ? "GET" : "POST")) {
        exchange->respondError(405, QStringLiteral("method_not_allowed"),
                               QStringLiteral("Method not allowed."));
        return;
    }
    if (!m_ready) {
        exchange->respondError(503, QStringLiteral("not_connected"),
                               QStringLiteral("Not connected to the host."));
        return;
    }

    const quint32 id = m_nextId++;
    m_requests.insert(id, {exchange});
    connect(exchange, &HttpExchange::clientGone, this, [this, id] {
        if (m_requests.remove(id)) {
            m_uploads.removeAll(id);
            m_send(protocol::encode(Type::Cancel, id));
        }
    });
    m_send(protocol::encode(
        Type::Request, id,
        QJsonObject{{QStringLiteral("method"), QString::fromLatin1(exchange->method())},
                    {QStringLiteral("path"), QString::fromLatin1(exchange->path())},
                    {QStringLiteral("length"), models ? 0 : qint64(exchange->body().size())}}));
    if (chat) {
        m_uploads.append(id);
        resume();
    }
}

void ClientBridge::resume()
{
    // One chunk per upload in turn, so that a large context does not hold up the others.
    while (!m_uploads.isEmpty() && m_canSend()) {
        const quint32 id = m_uploads.takeFirst();
        const auto it = m_requests.find(id);
        if (it == m_requests.end() || !it->exchange)
            continue;
        const QByteArray &body = it->exchange->body();
        const QByteArray chunk = body.mid(it->uploaded, protocol::ChunkSize);
        if (!chunk.isEmpty())
            m_send(protocol::encode(Type::RequestBody, id, chunk));
        it->uploaded += chunk.size();
        if (it->uploaded < body.size()) {
            m_uploads.append(id);
        } else {
            m_send(protocol::encode(Type::RequestEnd, id));
            it->exchange->clearBody();
        }
    }
}

void ClientBridge::handleFrame(const protocol::Frame &frame)
{
    const auto it = m_requests.constFind(frame.id);
    if (it == m_requests.cend() || !it->exchange)
        return; // already aborted
    HttpExchange *exchange = it->exchange;
    const auto forget = [&] {
        m_uploads.removeAll(frame.id);
        m_requests.remove(frame.id);
    };
    switch (frame.type) {
    case Type::ResponseHead: {
        const QJsonObject head = frame.json();
        const int status = head[QLatin1String("status")].toInt();
        exchange->begin(status >= 200 && status <= 599 ? status : 502,
                        head[QLatin1String("contentType")].toString().toLatin1());
        break;
    }
    case Type::ResponseBody:
        if (exchange->unsentBytes() > MaxUnsent) {
            forget();
            m_send(protocol::encode(Type::Cancel, frame.id));
            exchange->abort();
            return;
        }
        exchange->write(frame.payload);
        break;
    case Type::ResponseEnd:
        forget();
        exchange->finish();
        break;
    case Type::Error: {
        forget();
        if (exchange->headersSent()) {
            exchange->abort();
            return;
        }
        const QJsonObject error = frame.json();
        const int status = error[QLatin1String("status")].toInt();
        exchange->respondError(status >= 400 && status <= 599 ? status : 502,
                               error[QLatin1String("code")].toString(),
                               error[QLatin1String("message")].toString());
        break;
    }
    default:
        break;
    }
}

void ClientBridge::failAll(const QString &message)
{
    m_ready = false;
    m_uploads.clear();
    const auto requests = std::exchange(m_requests, {});
    for (const Request &request : requests) {
        if (!request.exchange)
            continue;
        if (request.exchange->headersSent())
            request.exchange->abort();
        else
            request.exchange->respondError(502, QStringLiteral("connection_lost"), message);
    }
}
