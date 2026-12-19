#include "appsettings.h"

#include <QHostInfo>
#include <QSettings>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#include <windows.h>
#include <dpapi.h>
#endif

namespace {

QByteArray protect(const QString &secret)
{
#ifdef Q_OS_WIN
    if (secret.isEmpty())
        return {};
    QByteArray plain = secret.toUtf8();
    DATA_BLOB in{DWORD(plain.size()), reinterpret_cast<BYTE *>(plain.data())};
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"Llama Share", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    const QByteArray result(reinterpret_cast<const char *>(out.pbData), qsizetype(out.cbData));
    LocalFree(out.pbData);
    return result;
#else
    Q_UNUSED(secret)
    return {};
#endif
}

QString unprotect(const QByteArray &stored)
{
#ifdef Q_OS_WIN
    if (stored.isEmpty())
        return {};
    QByteArray data = stored;
    DATA_BLOB in{DWORD(data.size()), reinterpret_cast<BYTE *>(data.data())};
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    const QString result = QString::fromUtf8(reinterpret_cast<const char *>(out.pbData), qsizetype(out.cbData));
    LocalFree(out.pbData);
    return result;
#else
    Q_UNUSED(stored)
    return {};
#endif
}

// One list for loading and saving, so that the two never diverge.
template <typename Settings, typename Plain, typename Secret>
void visit(Settings &s, Plain plain, Secret secret)
{
    plain("host/serverUrl", s.serverUrl);
    plain("signalingUrl", s.signalingUrl);
    plain("client/guestName", s.guestName);
    plain("client/port", s.clientPort);
    plain("host/contextTokens", s.contextTokens);
    plain("host/maxOutputTokens", s.maxOutputTokens);
    plain("host/maxQueued", s.maxQueued);
    plain("host/maxQueuedTotal", s.maxQueuedTotal);
    plain("host/parallelRequests", s.parallelRequests);
    plain("host/queueMinutes", s.queueMinutes);
    plain("host/maxGuests", s.maxGuests);
    plain("host/allowReconnect", s.allowReconnect);
    plain("host/reserveSeconds", s.reserveSeconds);
    plain("host/credentialHours", s.credentialHours);
    plain("host/inviteMinutes", s.inviteMinutes);
    plain("host/apiKeyForGuests", s.apiKeyForGuests);
    plain("ice/stunUrl", s.stunUrl);
    plain("ice/turnUrl", s.turnUrl);
    plain("ice/turnUser", s.turnUser);
    plain("ice/relayOnly", s.relayOnly);
    plain("client/autoReconnect", s.autoReconnect);
    plain("client/reconnectMaxSeconds", s.reconnectMaxSeconds);
    plain("client/reconnectAttempts", s.reconnectAttempts);
    plain("client/rememberConnection", s.rememberConnection);
    plain("client/wasConnected", s.wasConnected);
    plain("files/enabled", s.filesEnabled);
    plain("files/folder", s.downloadFolder);
    plain("files/maxGiB", s.maxFileGiB);
    plain("files/maxTransfers", s.maxTransfers);
    plain("files/uploadMiBps", s.uploadMiBps);
    plain("files/keepPartial", s.keepPartial);
    plain("files/partialHours", s.partialHours);
    plain("mcp/enabled", s.mcpEnabled);
    plain("mcp/shareWithHost", s.mcpShareWithHost);
    plain("mcp/gatewayEnabled", s.gatewayEnabled);
    plain("mcp/gatewayPort", s.gatewayPort);
    plain("mcp/servers", s.mcpServers);
    plain("clientMode", s.clientMode);
    secret("secrets/apiKey", s.apiKey);
    secret("secrets/hostSecret", s.hostSecret);
    secret("secrets/turnPassword", s.turnPassword);
    secret("secrets/mcp", s.mcpSecrets);
    secret("secrets/gatewayToken", s.gatewayToken);
    secret("secrets/savedAccess", s.savedAccess);
}

} // namespace

AppSettings AppSettings::load()
{
    AppSettings s;
    s.guestName = QHostInfo::localHostName();
    const QSettings store;
    visit(
        s,
        [&store]<typename T>(const char *key, T &value) {
            value = store.value(QLatin1String(key), value).template value<T>();
        },
        [&store](const char *key, QString &value) {
            value = unprotect(store.value(QLatin1String(key)).toByteArray());
        });
    if (s.downloadFolder.isEmpty())
        s.downloadFolder = AppSettings::defaultDownloadFolder();
    s.clientPort = qBound(1, s.clientPort, 65535);
    s.contextTokens = qMax(0, s.contextTokens);
    s.maxOutputTokens = qMax(1, s.maxOutputTokens);
    s.maxQueued = qBound(0, s.maxQueued, 64);
    s.inviteMinutes = qBound(1, s.inviteMinutes, 1440);
    s.maxQueuedTotal = qBound(0, s.maxQueuedTotal, 256);
    s.parallelRequests = qBound(1, s.parallelRequests, 64);
    s.queueMinutes = qBound(1, s.queueMinutes, 1440);
    s.maxGuests = qBound(1, s.maxGuests, 64);
    s.reserveSeconds = qBound(0, s.reserveSeconds, 86400);
    s.credentialHours = qBound(1, s.credentialHours, 24 * 30);
    s.reconnectMaxSeconds = qBound(1, s.reconnectMaxSeconds, 3600);
    s.reconnectAttempts = qBound(1, s.reconnectAttempts, 1000);
    s.maxFileGiB = qBound(1, s.maxFileGiB, 1 << 20);
    s.maxTransfers = qBound(1, s.maxTransfers, 16);
    s.uploadMiBps = qBound(0, s.uploadMiBps, 10000);
    s.partialHours = qBound(1, s.partialHours, 24 * 30);
    s.gatewayPort = qBound(1, s.gatewayPort, 65535);
    return s;
}

QString AppSettings::defaultDownloadFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) + QStringLiteral("/Llama Share");
}

bool AppSettings::canStoreSecrets()
{
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

void AppSettings::save() const
{
    QSettings store;
    visit(
        *this,
        [&store](const char *key, const auto &value) { store.setValue(QLatin1String(key), value); },
        [&store](const char *key, const QString &value) {
            const QByteArray blob = protect(value);
            if (blob.isEmpty())
                store.remove(QLatin1String(key));
            else
                store.setValue(QLatin1String(key), blob);
        });
}

IceConfig AppSettings::iceConfig(QString *error) const
{
    IceConfig ice;
    ice.relayOnly = relayOnly;
    error->clear();
    if (!stunUrl.isEmpty() && !ice.addUrl(stunUrl))
        *error = QStringLiteral("The STUN address is invalid. Example:stun:stun.cloudflare.com:3478");
    if (!turnUrl.isEmpty() && !ice.addUrl(turnUrl, turnUser, turnPassword))
        *error = QStringLiteral("The TURN details are invalid. Required: turn:host:port (UDP), user and password.");
    return ice;
}
