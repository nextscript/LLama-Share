#pragma once

#include "iceconfig.h"

#include <QString>

// Persistent settings. On Windows, secrets are stored bound to the user account via DPAPI,
// on other systems they are only kept for the current session.
struct AppSettings {
    QString serverUrl = QStringLiteral("http://127.0.0.1:8080");
    QString signalingUrl = QStringLiteral("ws://127.0.0.1:8790");
    QString signalingOverride;      // from --signaling, applies to this launch only and is never saved
    QString guestName;
    int clientPort = 8787;
    int contextTokens = 0;          // 0 = use server value
    int maxOutputTokens = 8192;
    int maxQueued = 4;
    int inviteMinutes = 10;
    QString stunUrl = QString::fromLatin1(DefaultStunUrl);
    QString turnUrl;
    QString turnUser;
    bool relayOnly = false;

    QString apiKey;
    bool apiKeyForGuests = false;   // also give apiKey to the guest instead of a new token per connection
    QString hostSecret;
    QString turnPassword;

    QString activeSignalingUrl() const { return signalingOverride.isEmpty() ? signalingUrl : signalingOverride; }

    static AppSettings load();
    void save() const;

    // An empty error on return means: everything is valid.
    IceConfig iceConfig(QString *error) const;
};
