#pragma once

#include <QDnsLookup>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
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
    // The signaling service behind the tunnel. The host is on the same computer and does not need the detour.
    QUrl localUrl() const;
    bool isDisrupted() const { return m_state == State::Ready && m_disrupted; } // cloudflared is reconnecting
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
    void findNameServer();
    void checkReachable();
    void probeEdge();
    void abortProbes();
    void probed();
    void becomeReady();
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
    bool m_disrupted = false;
    QDnsLookup m_dns;
    QDnsLookup m_zone;
    QList<QHostAddress> m_nameServers;
    QHostAddress m_edge;                    // any Cloudflare server, they all know every tunnel
    QList<QPointer<QNetworkReply>> m_probes;
    QElapsedTimer m_wait;
    QElapsedTimer m_round;
    int m_pending = 0;
    int m_rounds = 0;
    int m_goodRounds = 0;
    bool m_seen = false, m_missing = false; // answers of the current round
    bool m_answered = false;                // the network allows at least one of the checks
    QTimer m_poll;
    QTimer m_timeout;
    void *m_job = nullptr; // Windows: also terminates cloudflared if the app crashes
};
