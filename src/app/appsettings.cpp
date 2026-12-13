#include "appsettings.h"

#include <QHostInfo>
#include <QSettings>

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
    plain("host/inviteMinutes", s.inviteMinutes);
    plain("host/apiKeyForGuests", s.apiKeyForGuests);
    plain("ice/stunUrl", s.stunUrl);
    plain("ice/turnUrl", s.turnUrl);
    plain("ice/turnUser", s.turnUser);
    plain("ice/relayOnly", s.relayOnly);
    secret("secrets/apiKey", s.apiKey);
    secret("secrets/hostSecret", s.hostSecret);
    secret("secrets/turnPassword", s.turnPassword);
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
    s.clientPort = qBound(1, s.clientPort, 65535);
    s.contextTokens = qMax(0, s.contextTokens);
    s.maxOutputTokens = qMax(1, s.maxOutputTokens);
    s.maxQueued = qBound(0, s.maxQueued, 64);
    s.inviteMinutes = qBound(1, s.inviteMinutes, 1440);
    return s;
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
