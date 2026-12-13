#include "peerlink.h"

#include "invitation.h"
#include "protocol.h"

#include <rtc/rtc.hpp>

using namespace std::chrono_literals;

namespace {
constexpr char ChannelLabel[] = "llamashare";

rtc::Configuration toRtc(const IceConfig &ice)
{
    rtc::Configuration config;
    for (const IceServerEntry &s : ice.servers) {
        if (s.turn)
            config.iceServers.emplace_back(s.host.toStdString(), s.port, s.username.toStdString(),
                                           s.password.toStdString());
        else
            config.iceServers.emplace_back(s.host.toStdString(), s.port);
    }
    if (ice.relayOnly)
        config.iceTransportPolicy = rtc::TransportPolicy::Relay;
    config.maxMessageSize = size_t(protocol::MaxFrameSize);
    return config;
}
} // namespace

PeerLink::PeerLink(Role role, const IceConfig &ice, const QByteArray &key, QObject *parent)
    : QObject(parent), m_role(role), m_ice(ice), m_key(key)
{
    m_connectTimer.setSingleShot(true);
    m_connectTimer.setInterval(45s);
    connect(&m_connectTimer, &QTimer::timeout, this, [this] {
        fail(QStringLiteral("Timed out while establishing the WebRTC connection."));
    });
    // Brief network dropouts may recover before the session ends.
    m_graceTimer.setSingleShot(true);
    m_graceTimer.setInterval(10s);
    connect(&m_graceTimer, &QTimer::timeout, this,
            [this] { fail(QStringLiteral("The WebRTC connection was lost.")); });
    m_pathTimer.setInterval(2s);
    connect(&m_pathTimer, &QTimer::timeout, this, &PeerLink::updatePath);
}

PeerLink::~PeerLink()
{
    // resetCallbacks() waits for running callbacks. After that none of them accesses this anymore.
    if (m_channel) {
        m_channel->resetCallbacks();
        m_channel->close();
    }
    if (m_peer) {
        m_peer->resetCallbacks();
        m_peer->close();
    }
}

void PeerLink::start()
{
    m_connectTimer.start();
    try {
        m_peer = std::make_shared<rtc::PeerConnection>(toRtc(m_ice));

        m_peer->onLocalDescription([this](rtc::Description description) {
            const QString type = QString::fromStdString(description.typeString());
            const QString sdp = QString::fromStdString(std::string(description));
            QMetaObject::invokeMethod(this, [this, type, sdp] {
                Q_EMIT signalReady({{QStringLiteral("type"), type},
                                    {QStringLiteral("sdp"), sdp},
                                    {QStringLiteral("mac"), QString::fromLatin1(
                                         signDescription(m_key, type, sdp))}});
            }, Qt::QueuedConnection);
        });
        m_peer->onLocalCandidate([this](rtc::Candidate candidate) {
            const QJsonObject data{
                {QStringLiteral("type"), QStringLiteral("candidate")},
                {QStringLiteral("candidate"), QString::fromStdString(candidate.candidate())},
                {QStringLiteral("mid"), QString::fromStdString(candidate.mid())}};
            QMetaObject::invokeMethod(this, [this, data] { Q_EMIT signalReady(data); },
                                      Qt::QueuedConnection);
        });
        m_peer->onStateChange([this](rtc::PeerConnection::State state) {
            QMetaObject::invokeMethod(this, [this, state] {
                using State = rtc::PeerConnection::State;
                if (state == State::Connected)
                    m_graceTimer.stop();
                else if (state == State::Disconnected)
                    m_graceTimer.start();
                else if (state == State::Failed)
                    fail(m_channel && m_path != Path::Unknown
                             ? QStringLiteral("The WebRTC connection was lost.")
                             : QStringLiteral("No connection path was found. "
                                              "A TURN server can help here."));
                else if (state == State::Closed)
                    fail(QStringLiteral("The other side closed the connection."));
            }, Qt::QueuedConnection);
        });

        if (m_role == Role::Host) {
            attachChannel(m_peer->createDataChannel(ChannelLabel));
        } else {
            m_peer->onDataChannel([this](std::shared_ptr<rtc::DataChannel> channel) {
                // Attach immediately so that no early message is lost. Only one channel counts.
                QMetaObject::invokeMethod(this, [this, channel] {
                    if (!m_channel && channel->label() == ChannelLabel)
                        attachChannel(channel);
                    else
                        channel->close();
                }, Qt::QueuedConnection);
            });
        }
    } catch (const std::exception &) {
        fail(QStringLiteral("WebRTC could not be started."));
    }
}

void PeerLink::attachChannel(std::shared_ptr<rtc::DataChannel> channel)
{
    m_channel = std::move(channel);
    m_channel->setBufferedAmountLowThreshold(size_t(protocol::LowWaterMark));
    m_channel->onBufferedAmountLow([this] {
        QMetaObject::invokeMethod(this, [this] { Q_EMIT writable(); }, Qt::QueuedConnection);
    });
    m_channel->onClosed([this] {
        QMetaObject::invokeMethod(this, [this] {
            fail(QStringLiteral("The other side closed the connection."));
        }, Qt::QueuedConnection);
    });
    const auto handleOpen = [this] {
        QMetaObject::invokeMethod(this, [this] {
            if (m_finished || !m_connectTimer.isActive())
                return; // already reported
            m_connectTimer.stop();
            m_pathTimer.start();
            Q_EMIT opened();
            updatePath();
        }, Qt::QueuedConnection);
    };
    m_channel->onOpen(handleOpen);
    // On the guest the channel may already be open before onOpen was set. opened() must then come before
    // the first message; both go through the same event queue.
    if (m_channel->isOpen())
        handleOpen();
    m_channel->onMessage(
        [this](rtc::binary data) {
            const QByteArray frame(reinterpret_cast<const char *>(data.data()),
                                   qsizetype(data.size()));
            QMetaObject::invokeMethod(this, [this, frame] {
                if (!m_finished)
                    Q_EMIT frameReceived(frame);
            }, Qt::QueuedConnection);
        },
        [](std::string) {}); // text messages are not part of the protocol
}

void PeerLink::handleSignal(const QJsonObject &data)
{
    if (!m_peer || m_finished)
        return;
    const QString type = data[QLatin1String("type")].toString();
    try {
        if (type == QLatin1String("candidate")) {
            if (!m_remoteSet) {
                if (m_pendingCandidates.size() < 64)
                    m_pendingCandidates.push_back(data);
                return;
            }
            rtc::Candidate candidate(data[QLatin1String("candidate")].toString().toStdString(),
                                     data[QLatin1String("mid")].toString().toStdString());
            // With "relay only" libdatachannel merely withholds our own direct addresses. libjuice
            // would still dial the other side's direct addresses on its own.
            if (!m_ice.relayOnly || candidate.type() == rtc::Candidate::Type::Relayed)
                m_peer->addRemoteCandidate(candidate);
            return;
        }
        const QString expected = m_role == Role::Host ? QStringLiteral("answer")
                                                      : QStringLiteral("offer");
        if (type != expected || m_remoteSet)
            return;
        const QString sdp = data[QLatin1String("sdp")].toString();
        if (!constantTimeEquals(signDescription(m_key, type, sdp),
                                data[QLatin1String("mac")].toString().toLatin1())) {
            fail(QStringLiteral("The connection data does not match the invitation."));
            return;
        }
        rtc::Description description(sdp.toStdString(), type.toStdString());
        if (m_ice.relayOnly)
            description.extractCandidates(); // candidates arrive individually and are filtered there
        m_peer->setRemoteDescription(std::move(description));
        m_remoteSet = true;
        for (const QJsonObject &candidate : std::exchange(m_pendingCandidates, {}))
            handleSignal(candidate);
    } catch (const std::exception &) {
        // A single unusable candidate is harmless, a broken description is not.
        if (type != QLatin1String("candidate"))
            fail(QStringLiteral("Received invalid connection data."));
    }
}

bool PeerLink::isOpen() const
{
    return !m_finished && m_channel && m_channel->isOpen();
}

qint64 PeerLink::bufferedAmount() const
{
    return m_channel ? qint64(m_channel->bufferedAmount()) : 0;
}

bool PeerLink::canSend() const
{
    return isOpen() && bufferedAmount() < protocol::HighWaterMark;
}

void PeerLink::send(const QByteArray &frame)
{
    if (!isOpen())
        return;
    try {
        m_channel->send(reinterpret_cast<const std::byte *>(frame.constData()),
                        size_t(frame.size()));
    } catch (const std::exception &) {
        // Do not report directly: callers are in the middle of their own processing.
        QMetaObject::invokeMethod(this, [this] {
            fail(QStringLiteral("The WebRTC connection was lost."));
        }, Qt::QueuedConnection);
    }
}

void PeerLink::updatePath()
{
    if (m_finished || !m_peer)
        return;
    rtc::Candidate local, remote;
    if (!m_peer->getSelectedCandidatePair(&local, &remote))
        return;
    using Type = rtc::Candidate::Type;
    const Path path = local.type() == Type::Relayed || remote.type() == Type::Relayed
                          ? Path::Relay
                          : Path::Direct;
    if (path != m_path) {
        m_path = path;
        Q_EMIT pathChanged(path);
    }
}

void PeerLink::fail(const QString &reason)
{
    if (std::exchange(m_finished, true))
        return;
    m_connectTimer.stop();
    m_graceTimer.stop();
    m_pathTimer.stop();
    Q_EMIT closed(reason);
}
