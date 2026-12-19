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
    int maxQueued = 4;              // per guest
    int maxQueuedTotal = 16;
    int parallelRequests = 1;       // for all guests together
    int queueMinutes = 10;
    int maxGuests = 4;
    bool allowReconnect = true;
    int reserveSeconds = 120;       // how long a lost guest keeps its slot
    int credentialHours = 24;
    int inviteMinutes = 10;
    QString stunUrl = QString::fromLatin1(DefaultStunUrl);
    QString turnUrl;
    QString turnUser;
    bool relayOnly = false;

    bool autoReconnect = true;
    int reconnectMaxSeconds = 30;   // upper limit of the increasing pause
    int reconnectAttempts = 10;     // after that only every five minutes
    bool rememberConnection = false;
    bool wasConnected = false;      // not disconnected deliberately

    bool filesEnabled = true;       // offers become possible, accepting always stays manual
    QString downloadFolder = defaultDownloadFolder();
    int maxFileGiB = 256;
    int maxTransfers = 4;
    int uploadMiBps = 0;            // 0 = unlimited
    bool keepPartial = true;
    int partialHours = 24;

    bool mcpEnabled = false;
    bool mcpShareWithHost = false;  // the host may use the tools this client has approved
    bool gatewayEnabled = true;     // only runs together with mcpEnabled
    int gatewayPort = 8788;
    QString mcpServers;             // JSON without secrets
    bool clientMode = false;        // last used

    QString apiKey;
    bool apiKeyForGuests = false;   // also give apiKey to the guest instead of a new token per connection
    QString hostSecret;
    QString turnPassword;
    QString mcpSecrets;             // JSON
    QString gatewayToken;
    QString savedAccess;            // only with rememberConnection

    QString activeSignalingUrl() const { return signalingOverride.isEmpty() ? signalingUrl : signalingOverride; }

    static QString defaultDownloadFolder();
    static AppSettings load();
    static bool canStoreSecrets(); // otherwise they are only kept for the current session
    void save() const;

    // An empty error on return means: everything is valid.
    IceConfig iceConfig(QString *error) const;
};
