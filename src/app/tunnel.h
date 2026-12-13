#pragma once

#include <QDnsLookup>
#include <QElapsedTimer>
#include <QFile>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QUrl>

class SignalingServer;

// Makes a signaling service of its own publicly reachable via a Cloudflare Quick Tunnel.
// If cloudflared is missing, it is downloaded and only used with a valid Cloudflare signature.
class Tunnel : public QObject
{
    Q_OBJECT
public:
    enum class State { Off, Starting, Ready };
    Q_ENUM(State)

    explicit Tunnel(QObject *parent = nullptr);
    ~Tunnel() override;

    void start();
    void stop();

    State state() const { return m_state; }
    QUrl url() const { return m_state == State::Ready ? m_url : QUrl(); }
    QString status() const { return m_status; } // progress while Starting

    static bool isSignedByCloudflare(const QString &file);

Q_SIGNALS:
    void changed();
    void ready();
    void failed(const QString &reason);

private:
    void download();
    void launch(const QString &program);
    void readLog();
    void checkDns();
    void setStatus(const QString &text);
    void shutDown();
    void fail(const QString &reason);

    State m_state = State::Off;
    QString m_status;
    QUrl m_url;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    QFile m_file;
    SignalingServer *m_signaling = nullptr;
    QProcess *m_process = nullptr;
    QByteArray m_log;
    bool m_registered = false;
    QDnsLookup m_dns;
    QElapsedTimer m_dnsWait;
    QTimer m_poll;
    QTimer m_timeout;
    void *m_job = nullptr; // Windows: also terminates cloudflared if the app crashes
};
