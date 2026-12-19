#include "reconnectpolicy.h"

#include "invitation.h"

#include <QCryptographicHash>
#include <QJsonObject>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QTimeZone>

using namespace Qt::StringLiterals;

static QByteArray derive(const QByteArray &key, const QByteArray &purpose)
{
    return QMessageAuthenticationCode::hash(purpose, key, QCryptographicHash::Sha256)
        .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

bool ReconnectCredential::isValid() const
{
    return !share.isEmpty() && !guest.isEmpty() && secret.size() >= 43 && isAllowedSignalingUrl(signalingUrl)
           && expires > QDateTime::currentDateTimeUtc();
}

QByteArray ReconnectCredential::token() const
{
    return derive(secret, "llamashare-reconnect-signaling-v1");
}

QByteArray ReconnectCredential::tokenHash() const
{
    return hashToken(token());
}

QByteArray ReconnectCredential::connectionKey(quint32 generation, const QByteArray &guestNonce,
                                              const QByteArray &hostNonce) const
{
    const QByteArray peerKey = derive(secret, "llamashare-reconnect-peer-v1");
    return derive(peerKey, QByteArrayList{guest.toLatin1(), QByteArray::number(generation), guestNonce, hostNonce}
                               .join('\n'));
}

QJsonObject ReconnectCredential::toJson() const
{
    return {{u"share"_s, share},
            {u"guest"_s, guest},
            {u"url"_s, signalingUrl.toString(QUrl::FullyEncoded)},
            {u"secret"_s, QString::fromLatin1(secret)},
            {u"expires"_s, expires.toSecsSinceEpoch()}};
}

ReconnectCredential ReconnectCredential::fromJson(const QJsonObject &o)
{
    return {o["share"_L1].toString(), o["guest"_L1].toString(), QUrl(o["url"_L1].toString(), QUrl::StrictMode),
            o["secret"_L1].toString().toLatin1(),
            QDateTime::fromSecsSinceEpoch(o["expires"_L1].toInteger(), QTimeZone::UTC)};
}

int ReconnectPolicy::delay(int attempt) const
{
    const int base = attempt > fastAttempts
                         ? slowDelayMs
                         : int(qMin<qint64>(maxDelayMs, qint64(minDelayMs) << qBound(0, attempt - 1, 20)));
    return base / 2 + QRandomGenerator::global()->bounded(base / 2 + 1);
}
