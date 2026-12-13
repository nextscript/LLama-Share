#include "signalingclient.h"

#include "invitation.h"

#include <QJsonDocument>

using namespace std::chrono_literals;

SignalingClient::SignalingClient(QObject *parent) : QObject(parent)
{
    m_socket.setMaxAllowedIncomingMessageSize(128 * 1024);
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(15s);
    m_ping.setInterval(25s);

    connect(&m_timeout, &QTimer::timeout, this,
            [this] { finish(QStringLiteral("The signaling service is not responding.")); });
    connect(&m_socket, &QWebSocket::connected, this, [this] {
        m_timeout.stop();
        m_pongSeen = true;
        m_ping.start();
        Q_EMIT connected();
    });
    connect(&m_ping, &QTimer::timeout, this, [this] {
        if (!std::exchange(m_pongSeen, false)) {
            finish(QStringLiteral("The connection to the signaling service was lost."));
            return;
        }
        m_socket.ping();
    });
    connect(&m_socket, &QWebSocket::pong, this, [this] { m_pongSeen = true; });
    connect(&m_socket, &QWebSocket::textMessageReceived, this, [this](const QString &text) {
        const QJsonObject message = QJsonDocument::fromJson(text.toUtf8()).object();
        const QString type = message[QLatin1String("t")].toString();
        if (m_active && !type.isEmpty())
            Q_EMIT received(type, message);
    });
    connect(&m_socket, &QWebSocket::errorOccurred, this, [this] {
        finish(QStringLiteral("Signaling service unreachable: %1").arg(m_socket.errorString()));
    });
    connect(&m_socket, &QWebSocket::disconnected, this, [this] {
        // Qt sometimes reports a failed connection attempt only as disconnected. m_timeout is then still running.
        finish(m_timeout.isActive()
                   ? QStringLiteral("The signaling service at %1 is unreachable. Is it running?")
                         .arg(m_socket.requestUrl().toString())
                   : QStringLiteral("The connection to the signaling service was closed."));
    });
}

SignalingClient::~SignalingClient()
{
    m_active = false;
    m_socket.disconnect(this);
    m_socket.abort();
}

void SignalingClient::open(const QUrl &url)
{
    m_active = false;
    m_socket.abort();
    m_active = true;
    if (!isAllowedSignalingUrl(url)) {
        QMetaObject::invokeMethod(this, [this] {
            finish(QStringLiteral("The signaling address must start with wss://. ws:// only works on the home network."));
        }, Qt::QueuedConnection);
        return;
    }
    m_timeout.start();
    m_socket.open(url);
}

void SignalingClient::send(const QJsonObject &message)
{
    if (isConnected())
        m_socket.sendTextMessage(
            QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
}

void SignalingClient::flushAndClose()
{
    m_active = false;
    m_timeout.stop();
    m_ping.stop();
    m_socket.close();
}

bool SignalingClient::isConnected() const
{
    return m_active && m_socket.state() == QAbstractSocket::ConnectedState;
}

void SignalingClient::finish(const QString &reason)
{
    m_timeout.stop();
    m_ping.stop();
    if (!std::exchange(m_active, false))
        return;
    m_socket.abort();
    Q_EMIT closed(reason);
}
