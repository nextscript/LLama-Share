#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QObject>
#include <QUrl>

#include <functional>
#include <optional>

struct LlamaModel {
    QString id;
    int contextTokens = 0; // 0 = unknown
};

// Access to the locally configured llama-server.
class LlamaServer : public QObject
{
    Q_OBJECT
public:
    explicit LlamaServer(QObject *parent = nullptr);

    // Only http:// on loopback. A trailing /v1 is removed.
    static std::optional<QUrl> normalizeUrl(const QString &text);

    void configure(const QUrl &baseUrl, const QByteArray &apiKey);
    QUrl baseUrl() const { return m_baseUrl; }

    QNetworkRequest request(const QString &path) const;
    QNetworkAccessManager *network() { return &m_network; }

    using ModelsCallback = std::function<void(const QList<LlamaModel> &, const QString &error)>;
    void fetchModels(ModelsCallback callback);

    // Context size of a slot and number of slots from /props, otherwise 0.
    void fetchProps(const QString &model, std::function<void(int context, int slotCount)> callback);

    // true = no slot is working, false = busy, empty = build does not offer /slots.
    void fetchIdle(const QString &model, std::function<void(std::optional<bool>)> callback);

private:
    void get(const QNetworkRequest &request, std::function<void(int, const QByteArray &, const QString &)> done);

    QNetworkAccessManager m_network;
    QUrl m_baseUrl;
    QByteArray m_apiKey;
};
