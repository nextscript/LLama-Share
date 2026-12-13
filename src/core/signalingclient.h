#pragma once

#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QWebSocket>

// JSON messages over the WSS connection to the signaling service.
class SignalingClient : public QObject
{
    Q_OBJECT
public:
    explicit SignalingClient(QObject *parent = nullptr);
    ~SignalingClient() override;

    void open(const QUrl &url);
    void send(const QJsonObject &message);
    void flushAndClose();                    // closes without a closed() signal
    bool isConnected() const;

Q_SIGNALS:
    void connected();
    void received(const QString &type, const QJsonObject &message);
    void closed(const QString &reason);      // at most once per open()

private:
    void finish(const QString &reason);

    QWebSocket m_socket;
    QTimer m_timeout;
    QTimer m_ping;
    bool m_active = false;
    bool m_pongSeen = true;
};
