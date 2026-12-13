#pragma once

#include "protocol.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>

class LlamaServer;
class QNetworkReply;

struct ShareLimits {
    int contextTokens = 0;                            // context size reported to the agent
    int maxOutputTokens = 8192;
    int maxActive = 1;                                // matches --parallel 1
    int maxQueued = 4;
    qint64 maxRequestBytes = 16LL * 1024 * 1024;
    qint64 maxResponseBytes = 64LL * 1024 * 1024;

    // Adopts the server's context size (0 = unknown). The output always fits into it.
    void setContext(int serverContext)
    {
        contextTokens = serverContext > 0 ? serverContext : 8192;
        maxOutputTokens = qMin(maxOutputTokens, contextTokens);
    }
};

// Accepts the guest's requests as frames, checks them and passes them on to llama-server.
class HostBridge : public QObject
{
    Q_OBJECT
public:
    HostBridge(LlamaServer *server, const QString &model, const ShareLimits &limits,
               QObject *parent = nullptr);
    ~HostBridge() override;

    // Connects the bridge to the send path. canSend controls refilling.
    void setTransport(std::function<void(const QByteArray &)> send, std::function<bool()> canSend);

    void handleFrame(const protocol::Frame &frame);
    void resume();                                    // send buffer has room again
    void shutdown(const QString &message);            // resolves every open request with an error
    void dropAll();                                   // connection is gone, just clean up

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
    };

    void beginRequest(const protocol::Frame &frame);
    void finishUpload(quint32 id);
    void startNext();
    void startUpstream(quint32 id);
    void pumpReply(quint32 id);
    void failRequest(quint32 id, int status, const QString &code, const QString &message);
    void remove(quint32 id);
    void checkSlot(int attempt, int generation);
    QByteArray modelsBody() const;

    LlamaServer *m_server;
    QString m_model;
    ShareLimits m_limits;
    std::function<void(const QByteArray &)> m_send;
    std::function<bool()> m_canSend;
    QHash<quint32, Request> m_requests;
    QList<quint32> m_waiting;
    quint32 m_lastId = 0;
    int m_slotGeneration = 0;
    bool m_shutDown = false;
};
