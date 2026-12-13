#include "llamaserver.h"

#include "invitation.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QUrlQuery>

LlamaServer::LlamaServer(QObject *parent) : QObject(parent)
{
    m_network.setProxy(QNetworkProxy::NoProxy);
    m_network.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
}

std::optional<QUrl> LlamaServer::normalizeUrl(const QString &text)
{
    QString input = text.trimmed();
    if (!input.contains(QLatin1String("://")))
        input.prepend(QLatin1String("http://"));
    QUrl url(input, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("http") || !isLoopbackHost(url.host())
        || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment())
        return std::nullopt;
    QString path = url.path();
    while (path.endsWith(u'/'))
        path.chop(1);
    if (path.endsWith(QLatin1String("/v1")))
        path.chop(3);
    url.setPath(path);
    return url;
}

void LlamaServer::configure(const QUrl &baseUrl, const QByteArray &apiKey)
{
    m_baseUrl = baseUrl;
    m_apiKey = apiKey;
}

QNetworkRequest LlamaServer::request(const QString &path) const
{
    QUrl url = m_baseUrl;
    url.setPath(m_baseUrl.path() + path);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Accept-Encoding", "identity");
    if (!m_apiKey.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + m_apiKey);
    return request;
}

void LlamaServer::get(const QNetworkRequest &source,
                      std::function<void(int, const QByteArray &, const QString &)> done)
{
    QNetworkRequest request = source;
    request.setTransferTimeout(5000);
    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [reply, done = std::move(done)] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        done(status, reply->readAll(), status == 0 ? reply->errorString() : QString());
    });
}

void LlamaServer::fetchModels(ModelsCallback callback)
{
    get(request(QStringLiteral("/v1/models")),
        [callback = std::move(callback)](int status, const QByteArray &body, const QString &error) {
            if (status == 0) {
                callback({}, QStringLiteral("Server unreachable: %1").arg(error));
                return;
            }
            if (status == 401 || status == 403) {
                callback({}, QStringLiteral("The server requires a valid API key "
                                            "(see Settings)."));
                return;
            }
            if (status == 503) {
                callback({}, QStringLiteral("The server is still loading the model."));
                return;
            }
            QList<LlamaModel> models;
            const QJsonArray data
                = QJsonDocument::fromJson(body).object()[QLatin1String("data")].toArray();
            for (const QJsonValue &value : data) {
                const QJsonObject entry = value.toObject();
                // In router mode llama-server also lists models that are not loaded.
                const QString state
                    = entry[QLatin1String("status")].toObject()[QLatin1String("value")].toString();
                if (!state.isEmpty() && state != QLatin1String("loaded"))
                    continue;
                LlamaModel model;
                model.id = entry[QLatin1String("id")].toString();
                const QJsonObject meta = entry[QLatin1String("meta")].toObject();
                model.contextTokens = meta[QLatin1String("n_ctx")].toInt(
                    meta[QLatin1String("n_ctx_train")].toInt());
                if (!model.id.isEmpty())
                    models.append(model);
            }
            if (status != 200 || models.isEmpty())
                callback({}, status == 200
                                 ? QStringLiteral("The server reports no loaded model.")
                                 : QStringLiteral("Unexpected response from the server (HTTP %1).").arg(status));
            else
                callback(models, {});
        });
}

void LlamaServer::fetchContextSize(const QString &model, std::function<void(int)> callback)
{
    QNetworkRequest props = request(QStringLiteral("/props"));
    QUrl url = props.url();
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("model"), QString::fromLatin1(QUrl::toPercentEncoding(model)));
    url.setQuery(query);
    props.setUrl(url);
    get(props, [callback = std::move(callback)](int status, const QByteArray &body, const QString &) {
        const QJsonObject settings = QJsonDocument::fromJson(body)
                                         .object()[QLatin1String("default_generation_settings")]
                                         .toObject();
        callback(status == 200 ? settings[QLatin1String("n_ctx")].toInt() : 0);
    });
}

void LlamaServer::fetchIdle(const QString &model, std::function<void(std::optional<bool>)> callback)
{
    QNetworkRequest slotsRequest = request(QStringLiteral("/slots"));
    QUrl url = slotsRequest.url();
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("model"), QString::fromLatin1(QUrl::toPercentEncoding(model)));
    url.setQuery(query);
    slotsRequest.setUrl(url);
    get(slotsRequest, [callback = std::move(callback)](int status, const QByteArray &body, const QString &) {
        const QJsonDocument document = QJsonDocument::fromJson(body);
        if (status != 200 || !document.isArray()) {
            callback(std::nullopt);
            return;
        }
        bool idle = true;
        for (const QJsonValue &slot : document.array())
            idle = idle && !slot[QLatin1String("is_processing")].toBool();
        callback(idle);
    });
}
