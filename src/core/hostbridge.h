#pragma once

#include "inferencescheduler.h"
#include "protocol.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>

class LlamaServer;
class QNetworkReply;

struct ShareLimits {
    int contextTokens = 0;                            // context size reported to the agent
    int maxOutputTokens = 8192;
    int maxActive = 1;                                // for all guests together, matches --parallel 1
    int maxQueued = 4;                                // per guest
    int maxQueuedTotal = 16;
    int queueTimeoutSeconds = 600;
    qint64 maxRequestBytes = 16LL * 1024 * 1024;
    qint64 maxResponseBytes = 64LL * 1024 * 1024;

    // Adopts the server's context size (0 = unknown). The output always fits into it.
    void setContext(int serverContext)
    {
        contextTokens = serverContext > 0 ? serverContext : 8192;
        maxOutputTokens = qMin(maxOutputTokens, contextTokens);
    }
};

// What one guest has used. Tokens are only counted if the server reports them.
struct InferenceStats {
    int requests = 0;
    qint64 promptTokens = 0;
    qint64 completionTokens = 0;
    qint64 lastQueueMs = -1;
    qint64 lastFirstByteMs = -1;
    qint64 lastTotalMs = -1;
};

// Accepts one guest's requests as frames, checks them and passes them on to llama-server.
// The scheduler decides when a request may start.
class HostBridge : public QObject
{
    Q_OBJECT
public:
    HostBridge(LlamaServer *server, InferenceScheduler *scheduler, const QString &model,
               const ShareLimits &limits, QObject *parent = nullptr);
    ~HostBridge() override;

    // Connects the bridge to the send path. canSend controls refilling.
    void setTransport(std::function<void(const QByteArray &)> send, std::function<bool()> canSend);

    void handleFrame(const protocol::Frame &frame);
    void resume();                                    // send buffer has room again
    void shutdown(const QString &message);            // resolves every open request with an error
    void dropAll();                                   // connection is gone, just clean up

    void setAllowed(bool allowed);                    // model access of this guest
    void setStats(InferenceStats *stats) { m_stats = stats; }

    int activeCount() const;
    int waitingCount() const;

Q_SIGNALS:
    void countsChanged();
    void protocolViolation(const QString &reason);
    // Result of the slot check after a cancellation.
    void slotChecked(bool released);

private:
    enum class State { Uploading, Waiting, Active };
    struct Request {
        State state = State::Uploading;
        QByteArray body;
        qint64 announced = 0;
        QPointer<QNetworkReply> reply;
        bool headSent = false;
        qint64 sentBytes = 0;
        QByteArray tail;                              // end of the response, contains the usage
        QElapsedTimer clock;
        qint64 queuedMs = 0;
    };

    void beginRequest(const protocol::Frame &frame);
    void finishUpload(quint32 id);
    void startUpstream(quint32 id);
    void pumpReply(quint32 id);
    void failRequest(quint32 id, int status, const QString &code, const QString &message);
    void remove(quint32 id);
    void checkSlot(int attempt, int generation);
    QByteArray modelsBody() const;

    LlamaServer *m_server;
    InferenceScheduler *m_scheduler;
    InferenceStats *m_stats = nullptr;
    QString m_model;
    ShareLimits m_limits;
    std::function<void(const QByteArray &)> m_send;
    std::function<bool()> m_canSend;
    QHash<quint32, Request> m_requests;
    quint32 m_lastId = 0;
    int m_slotGeneration = 0;
    bool m_shutDown = false;
    bool m_allowed = true;
};
