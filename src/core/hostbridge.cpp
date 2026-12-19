#include "hostbridge.h"

#include "llamaserver.h"
#include "requestfilter.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QRegularExpression>

using protocol::Type;

HostBridge::HostBridge(LlamaServer *server, InferenceScheduler *scheduler, const QString &model,
                       const ShareLimits &limits, QObject *parent)
    : QObject(parent), m_server(server), m_scheduler(scheduler), m_model(model), m_limits(limits)
{
    setTransport(nullptr, nullptr);
}

HostBridge::~HostBridge()
{
    blockSignals(true);
    dropAll();
}

void HostBridge::setTransport(std::function<void(const QByteArray &)> send,
                              std::function<bool()> canSend)
{
    m_send = send ? std::move(send) : [](const QByteArray &) {};
    m_canSend = canSend ? std::move(canSend) : [] { return false; };
}

void HostBridge::setAllowed(bool allowed)
{
    m_allowed = allowed;
    if (allowed)
        return;
    const QList<quint32> ids = m_requests.keys();
    for (const quint32 id : ids)
        failRequest(id, 403, QStringLiteral("not_permitted"),
                    QStringLiteral("The host has withdrawn your access to the model."));
}

int HostBridge::activeCount() const
{
    int count = 0;
    for (const Request &request : m_requests)
        count += request.state == State::Active;
    return count;
}

int HostBridge::waitingCount() const
{
    return int(m_requests.size()) - activeCount();
}

void HostBridge::handleFrame(const protocol::Frame &frame)
{
    if (m_shutDown)
        return;
    switch (frame.type) {
    case Type::Request:
        beginRequest(frame);
        return;
    case Type::RequestBody: {
        // Unknown IDs are normal: the request was rejected while the guest was still sending.
        const auto it = m_requests.find(frame.id);
        if (it == m_requests.end())
            return;
        if (it->state != State::Uploading) {
            Q_EMIT protocolViolation(QStringLiteral("Data after the end of a request."));
            return;
        }
        if (it->body.size() + frame.payload.size() > it->announced) {
            failRequest(frame.id, 413, QStringLiteral("request_too_large"),
                        QStringLiteral("The request is larger than announced."));
            return;
        }
        it->body += frame.payload;
        return;
    }
    case Type::RequestEnd:
        finishUpload(frame.id);
        return;
    case Type::Cancel:
        if (m_requests.contains(frame.id)) {
            const bool wasActive = m_requests[frame.id].state == State::Active;
            remove(frame.id);
            if (wasActive)
                checkSlot(0, ++m_slotGeneration);
        }
        return;
    default:
        Q_EMIT protocolViolation(QStringLiteral("Unexpected message type."));
    }
}

void HostBridge::beginRequest(const protocol::Frame &frame)
{
    if (frame.id <= m_lastId) {
        Q_EMIT protocolViolation(QStringLiteral("Request ID was reused."));
        return;
    }
    m_lastId = frame.id;

    const auto refuse = [&](int status, const QString &code, const QString &message) {
        m_send(protocol::encodeError(frame.id, status, code, message));
    };
    const QJsonObject head = frame.json();
    const QString method = head[QLatin1String("method")].toString();
    const QString path = head[QLatin1String("path")].toString();

    if (path == QLatin1String("/v1/models")) {
        if (method != QLatin1String("GET")) {
            refuse(405, QStringLiteral("method_not_allowed"), QStringLiteral("Method not allowed."));
            return;
        }
        m_send(protocol::encode(Type::ResponseHead, frame.id,
                                QJsonObject{{QStringLiteral("status"), 200},
                                            {QStringLiteral("contentType"),
                                             QStringLiteral("application/json")}}));
        m_send(protocol::encode(Type::ResponseBody, frame.id, modelsBody()));
        m_send(protocol::encode(Type::ResponseEnd, frame.id));
        return;
    }
    if (path != QLatin1String("/v1/chat/completions")) {
        refuse(404, QStringLiteral("not_found"), QStringLiteral("This route is not shared."));
        return;
    }
    if (method != QLatin1String("POST")) {
        refuse(405, QStringLiteral("method_not_allowed"), QStringLiteral("Method not allowed."));
        return;
    }
    if (!m_allowed) {
        refuse(403, QStringLiteral("not_permitted"),
               QStringLiteral("The host has not given you access to the model."));
        return;
    }
    const qint64 length = head[QLatin1String("length")].toInteger(-1);
    if (length < 0 || length > m_limits.maxRequestBytes) {
        refuse(413, QStringLiteral("request_too_large"),
               QStringLiteral("The request exceeds the limit of %1 MiB.")
                   .arg(m_limits.maxRequestBytes / (1024 * 1024)));
        return;
    }
    // The upload already takes a slot so that memory use stays bounded.
    const auto admission = m_scheduler->admit(this, frame.id);
    if (admission != InferenceScheduler::Admission::Ok) {
        refuse(429, QStringLiteral("queue_full"),
               admission == InferenceScheduler::Admission::Full
                   ? QStringLiteral("The host's queue is full.")
                   : QStringLiteral("You already have too many requests waiting at the host."));
        return;
    }
    Request request;
    request.announced = length;
    m_requests.insert(frame.id, request);
    Q_EMIT countsChanged();
}

void HostBridge::finishUpload(quint32 id)
{
    const auto it = m_requests.find(id);
    if (it == m_requests.end() || it->state != State::Uploading)
        return;
    if (it->body.size() != it->announced) {
        failRequest(id, 400, QStringLiteral("invalid_request"),
                    QStringLiteral("The request arrived incomplete."));
        return;
    }
    const FilterResult result = filterChatRequest(it->body, m_model, m_limits.maxOutputTokens);
    if (!result.ok()) {
        failRequest(id, result.status, result.code, result.message);
        return;
    }
    it->body = result.body;
    it->state = State::Waiting;
    it->clock.start();
    m_scheduler->enqueue(
        this, id, [this, id] { startUpstream(id); },
        [this, id] {
            failRequest(id, 503, QStringLiteral("queue_timeout"),
                        QStringLiteral("The request waited too long in the host's queue."));
        });
    Q_EMIT countsChanged();
}

void HostBridge::startUpstream(quint32 id)
{
    const auto it = m_requests.find(id);
    if (it == m_requests.end())
        return;
    Request &request = *it;
    request.state = State::Active;
    request.queuedMs = request.clock.restart();
    Q_EMIT countsChanged();

    QNetworkRequest upstream = m_server->request(QStringLiteral("/v1/chat/completions"));
    upstream.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    // Qt repeats a POST if a reused connection has just been closed.
    // With a fresh connection no generation is started twice.
    m_server->network()->clearConnectionCache();
    QNetworkReply *reply = m_server->network()->post(upstream, request.body);
    reply->setReadBufferSize(protocol::LowWaterMark);
    request.reply = reply;
    request.body.clear();

    connect(reply, &QNetworkReply::metaDataChanged, this, [this, id] { pumpReply(id); });
    connect(reply, &QNetworkReply::readyRead, this, [this, id] { pumpReply(id); });
    connect(reply, &QNetworkReply::finished, this, [this, id] { pumpReply(id); });
}

void HostBridge::pumpReply(quint32 id)
{
    const auto it = m_requests.find(id);
    if (it == m_requests.end() || !it->reply)
        return;
    QNetworkReply *reply = it->reply;

    if (!it->headSent) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status < 200) {
            if (reply->isFinished()) {
                failRequest(id, 502, QStringLiteral("upstream_unreachable"),
                            QStringLiteral("The host's llama.cpp server is unreachable."));
            }
            return;
        }
        if (status == 401 || status == 403 || (status >= 300 && status < 400)) {
            // Do not pass this on: the agent would otherwise think its own token is wrong.
            failRequest(id, 502, QStringLiteral("upstream_rejected"),
                        QStringLiteral("The host's llama.cpp server rejected the request."));
            return;
        }
        it->headSent = true;
        if (m_stats) {
            m_stats->lastQueueMs = it->queuedMs;
            m_stats->lastFirstByteMs = it->clock.elapsed();
        }
        m_send(protocol::encode(
            Type::ResponseHead, id,
            QJsonObject{{QStringLiteral("status"), status},
                        {QStringLiteral("contentType"),
                         reply->header(QNetworkRequest::ContentTypeHeader).toString()}}));
    }

    while (reply->bytesAvailable() > 0) {
        if (!m_canSend())
            return; // resume() continues; until then TCP back-pressure holds the upstream
        const QByteArray chunk = reply->read(protocol::ChunkSize);
        if (chunk.isEmpty())
            break;
        it->sentBytes += chunk.size();
        if (it->sentBytes > m_limits.maxResponseBytes) {
            failRequest(id, 502, QStringLiteral("response_too_large"),
                        QStringLiteral("The response exceeds the host's output limit."));
            return;
        }
        it->tail = (it->tail + chunk).right(4096);
        m_send(protocol::encode(Type::ResponseBody, id, chunk));
    }

    if (!reply->isFinished())
        return;
    // An HTTP error status is a normal response. A transport error means: response incomplete.
    const auto error = reply->error();
    const bool transportError = error != QNetworkReply::NoError
                                && error < QNetworkReply::ContentAccessDenied;
    if (transportError) {
        failRequest(id, 502, QStringLiteral("upstream_interrupted"),
                    QStringLiteral("The llama.cpp server's response was interrupted."));
    } else {
        m_send(protocol::encode(Type::ResponseEnd, id));
        if (m_stats) {
            ++m_stats->requests;
            m_stats->lastTotalMs = it->clock.elapsed();
            static const QRegularExpression prompt(QStringLiteral("\"prompt_tokens\":\\s*(\\d{1,12})"));
            static const QRegularExpression completion(QStringLiteral("\"completion_tokens\":\\s*(\\d{1,12})"));
            const QString tail = QString::fromUtf8(it->tail);
            m_stats->promptTokens += prompt.match(tail).captured(1).toLongLong();
            m_stats->completionTokens += completion.match(tail).captured(1).toLongLong();
        }
        remove(id);
    }
}

void HostBridge::resume()
{
    const QList<quint32> ids = m_requests.keys();
    for (const quint32 id : ids)
        pumpReply(id);
}

void HostBridge::failRequest(quint32 id, int status, const QString &code, const QString &message)
{
    m_send(protocol::encodeError(id, status, code, message));
    remove(id);
}

void HostBridge::remove(quint32 id)
{
    const Request request = m_requests.take(id);
    m_scheduler->release(this, id);
    if (request.reply) {
        // abort() closes the TCP connection; that is how llama-server notices the cancellation.
        request.reply->disconnect(this);
        request.reply->abort();
        request.reply->deleteLater();
    }
    Q_EMIT countsChanged();
}

void HostBridge::shutdown(const QString &message)
{
    m_shutDown = true;
    m_scheduler->releaseAll(this);
    const QList<quint32> ids = m_requests.keys();
    for (const quint32 id : ids)
        failRequest(id, 503, QStringLiteral("share_ended"), message);
}

void HostBridge::dropAll()
{
    m_shutDown = true;
    m_scheduler->releaseAll(this);
    const QList<quint32> ids = m_requests.keys();
    for (const quint32 id : ids)
        remove(id);
}

void HostBridge::checkSlot(int attempt, int generation)
{
    // If the next request starts in the meantime, it rightly occupies the slot: the check then ends.
    QTimer::singleShot(250, this, [this, attempt, generation] {
        if (generation != m_slotGeneration || m_scheduler->active() > 0)
            return;
        m_server->fetchIdle(m_model, [this, attempt, generation, guard = QPointer(this)](std::optional<bool> idle) {
            if (!guard || generation != m_slotGeneration || m_scheduler->active() > 0 || !idle)
                return;
            if (*idle)
                Q_EMIT slotChecked(true);
            else if (attempt >= 20)
                Q_EMIT slotChecked(false);
            else
                checkSlot(attempt + 1, generation);
        });
    });
}

QByteArray HostBridge::modelsBody() const
{
    const QJsonObject model{
        {QStringLiteral("id"), m_model},
        {QStringLiteral("object"), QStringLiteral("model")},
        {QStringLiteral("created"), QDateTime::currentSecsSinceEpoch()},
        {QStringLiteral("owned_by"), QStringLiteral("llama-share")},
        {QStringLiteral("meta"), QJsonObject{{QStringLiteral("n_ctx"), m_limits.contextTokens}}}};
    return QJsonDocument(QJsonObject{{QStringLiteral("object"), QStringLiteral("list")},
                                     {QStringLiteral("data"), QJsonArray{model}}})
        .toJson(QJsonDocument::Compact);
}
