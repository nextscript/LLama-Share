#pragma once

#include "iceconfig.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

#include <memory>
#include <vector>

namespace rtc {
class PeerConnection;
class DataChannel;
}

// A WebRTC connection with one reliable, ordered DataChannel for inference. Further channels with
// fixed labels can be added once both sides have agreed on them.
// libdatachannel calls back from its own threads. All signals here arrive in the object's thread.
class PeerLink : public QObject
{
    Q_OBJECT
public:
    enum class Role { Host, Guest };
    enum class Path { Unknown, Direct, Relay };
    Q_ENUM(Path)

    PeerLink(Role role, const IceConfig &ice, const QByteArray &key, QObject *parent = nullptr);
    ~PeerLink() override;

    void start();                            // host: create the offer
    void handleSignal(const QJsonObject &data);

    bool isOpen() const;
    bool canSend() const;                    // send buffer below the upper limit
    qint64 bufferedAmount() const;
    void send(const QByteArray &frame);
    Path localPath() const { return m_path; }

    // Only before the description arrives: the key for a reconnect depends on the other side's nonce.
    void setKey(const QByteArray &key) { m_key = key; }

    void openChannel(const QString &label);  // host only
    bool hasChannel(const QString &label) const;
    bool canSendOn(const QString &label) const;
    bool sendOn(const QString &label, const QByteArray &message); // false = channel is not open

Q_SIGNALS:
    void signalReady(const QJsonObject &data);
    void opened();
    void closed(const QString &reason);      // at most once
    void frameReceived(const QByteArray &frame);
    void writable();
    void pathChanged(PeerLink::Path path);
    void channelOpened(const QString &label);
    void channelMessage(const QString &label, const QByteArray &message);
    void channelWritable(const QString &label);

private:
    void attachChannel(std::shared_ptr<rtc::DataChannel> channel);
    void attachExtra(std::shared_ptr<rtc::DataChannel> channel);
    void updatePath();
    void fail(const QString &reason);

    Role m_role;
    IceConfig m_ice;
    QByteArray m_key;
    std::shared_ptr<rtc::PeerConnection> m_peer;
    std::shared_ptr<rtc::DataChannel> m_channel;
    QHash<QString, std::shared_ptr<rtc::DataChannel>> m_extra;
    std::vector<QJsonObject> m_pendingCandidates;
    bool m_remoteSet = false;
    bool m_finished = false;
    Path m_path = Path::Unknown;
    QTimer m_connectTimer;
    QTimer m_graceTimer;
    QTimer m_pathTimer;
};
