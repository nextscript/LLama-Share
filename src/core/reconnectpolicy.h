#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QUrl>

// What a guest needs to return without a new invitation. The host issues it over the authenticated
// control channel. Two values are derived from the secret, like with the invitation code:
// the token identifies the guest to the signaling service, which only stores its hash. The peer key
// never reaches the service. It signs the WebRTC description together with a fresh nonce from each
// side, so that recorded messages are worthless for a later connection.
struct ReconnectCredential {
    QString share;
    QString guest;
    QUrl signalingUrl;
    QByteArray secret;
    QDateTime expires;

    bool isValid() const;
    QByteArray token() const;
    QByteArray tokenHash() const;
    QByteArray connectionKey(quint32 generation, const QByteArray &guestNonce, const QByteArray &hostNonce) const;

    // For the control channel and the guest's protected storage only, never for logs or exports.
    QJsonObject toJson() const;
    static ReconnectCredential fromJson(const QJsonObject &json);
};

struct ReconnectPolicy {
    bool enabled = true;
    int minDelayMs = 1000;
    int maxDelayMs = 30 * 1000;
    int fastAttempts = 10;          // after that only every slowDelayMs
    int slowDelayMs = 5 * 60 * 1000;

    // Exponential with jitter, so that the guests of a host do not all return at the same moment.
    int delay(int attempt) const;
};
