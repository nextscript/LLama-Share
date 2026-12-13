#pragma once

#include "localhttpserver.h"
#include "protocol.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>

#include <functional>

// Translates local HTTP requests into frames and reassembles the responses for the agent.
class ClientBridge : public QObject
{
    Q_OBJECT
public:
    explicit ClientBridge(LocalHttpServer *server, QObject *parent = nullptr);

    void setTransport(std::function<void(const QByteArray &)> send, std::function<bool()> canSend);
    void setReady(bool ready) { m_ready = ready; }
    void handleFrame(const protocol::Frame &frame);
    void resume();                          // send buffer has room again
    void failAll(const QString &message);   // connection lost: end all open responses

private:
    struct Request {
        QPointer<HttpExchange> exchange;
        qsizetype uploaded = 0;
    };

    void accept(HttpExchange *exchange);

    std::function<void(const QByteArray &)> m_send;
    std::function<bool()> m_canSend;
    QHash<quint32, Request> m_requests;
    QList<quint32> m_uploads;
    quint32 m_nextId = 1;
    bool m_ready = false;
};
