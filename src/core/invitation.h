#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

#include <optional>

// Invitation link: llamashare://<signaling-host>/<code>, e.g. llamashare://192.168.0.200/k7mq-2xwn-9fhr-4tzc
//
// The code has 80 random bits and is valid once and only briefly. token and key are separate hashes of it.
// For Cloudflare Quick Tunnels the suffix .trycloudflare.com is omitted.
// Private addresses mean ws:// with port 8790, all others wss://. If an address does not fit this
// scheme, the link is llamashare://join/<code>?s=<signaling-url>. The older, long format
// llamashare://join/<token>.<key>?s=<signaling-url> is still accepted.
//
// token  identifies the guest to the signaling service. The host only deposits the hash there.
// key    never reaches the signaling service. Both sides use it to sign their SDP description
//        including the DTLS fingerprint, so that the service cannot hook into the connection.
struct Invitation {
    QByteArray token;
    QByteArray key;
    QUrl signalingUrl;
    QString code; // empty for the old format

    static Invitation create(const QUrl &signalingUrl);
    static std::optional<Invitation> parse(const QString &link);

    QString toLink() const;
    QByteArray tokenHash() const;
};

// Random value from the operating system, URL-safe encoded.
QByteArray randomToken(int bytes = 32);
// Fixed API key for guests: any length, only A-Z a-z 0-9 _ -, so that it fits everywhere without escaping.
// The cap of 4096 characters keeps it safely below the limits for HTTP headers and frames.
bool isValidGuestKey(const QByteArray &key);
QByteArray hashToken(const QByteArray &token);
QByteArray signDescription(const QByteArray &key, const QString &type, const QString &sdp);
bool constantTimeEquals(const QByteArray &a, const QByteArray &b);

// WSS is mandatory. Unencrypted ws:// is only allowed for this computer and private IP addresses on the home network.
bool isAllowedSignalingUrl(const QUrl &url);
// Adds ws:// and port 8790 to local addresses, so that "192.168.0.200" is enough.
QString completeSignalingUrl(const QString &input);
bool isPrivateHost(const QString &host);
bool isLoopbackHost(const QString &host);
