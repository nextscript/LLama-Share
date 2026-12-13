#include "invitation.h"

#include <QCryptographicHash>
#include <QHostAddress>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QUrlQuery>

#include <algorithm>

namespace {
constexpr auto Base64 = QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals;
constexpr int SecretLength = 43; // 32 bytes in Base64url
constexpr char CodeAlphabet[] = "0123456789abcdefghjkmnpqrstvwxyz"; // Crockford Base32, 5 bits per character
constexpr int CodeLength = 16;
constexpr char QuickTunnelDomain[] = ".trycloudflare.com";

bool isSecret(const QString &text)
{
    if (text.size() != SecretLength)
        return false;
    for (const QChar c : text) {
        if (!(c.unicode() < 128 && (c.isLetterOrNumber() || c == u'-' || c == u'_')))
            return false;
    }
    return true;
}
} // namespace

QByteArray randomToken(int bytes)
{
    QByteArray raw(bytes, Qt::Uninitialized);
    for (char &c : raw)
        c = char(QRandomGenerator::system()->generate() & 0xff);
    return raw.toBase64(Base64);
}

bool isValidGuestKey(const QByteArray &key)
{
    return !key.isEmpty() && key.size() <= 4096 && std::all_of(key.begin(), key.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

QByteArray hashToken(const QByteArray &token)
{
    return QCryptographicHash::hash(token, QCryptographicHash::Sha256).toHex();
}

QByteArray signDescription(const QByteArray &key, const QString &type, const QString &sdp)
{
    return QMessageAuthenticationCode::hash(type.toUtf8() + '\n' + sdp.toUtf8(), key,
                                            QCryptographicHash::Sha256)
        .toHex();
}

bool constantTimeEquals(const QByteArray &a, const QByteArray &b)
{
    // Compares the hashes: constant length, no early exit.
    const QByteArray ha = QCryptographicHash::hash(a, QCryptographicHash::Sha256);
    const QByteArray hb = QCryptographicHash::hash(b, QCryptographicHash::Sha256);
    unsigned char diff = 0;
    for (qsizetype i = 0; i < ha.size(); ++i)
        diff |= static_cast<unsigned char>(ha[i] ^ hb[i]);
    return diff == 0;
}

bool isLoopbackHost(const QString &host)
{
    if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    const QHostAddress address(host);
    return !address.isNull() && address.isLoopback();
}

bool isPrivateHost(const QString &host)
{
    const QHostAddress address(host);
    return !address.isNull() && (address.isPrivateUse() || address.isUniqueLocalUnicast());
}

bool isAllowedSignalingUrl(const QUrl &url)
{
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty())
        return false;
    return url.scheme() == QLatin1String("wss")
           || (url.scheme() == QLatin1String("ws") && (isLoopbackHost(url.host()) || isPrivateHost(url.host())));
}

QString completeSignalingUrl(const QString &input)
{
    const QString text = input.trimmed();
    QUrl url(text.contains(QLatin1String("://")) ? text : QStringLiteral("ws://") + text, QUrl::StrictMode);
    if (url.scheme() != QLatin1String("ws") || !isAllowedSignalingUrl(url))
        return text;
    if (url.port() == -1)
        url.setPort(8790);
    return url.toString();
}

static Invitation fromCode(const QString &code, const QUrl &signalingUrl)
{
    const auto derive = [&code](const char *purpose) {
        return QCryptographicHash::hash(QByteArray(purpose) + code.toLatin1(), QCryptographicHash::Sha256)
            .toBase64(Base64);
    };
    return {derive("llamashare-token:"), derive("llamashare-key:"), signalingUrl, code};
}

// Signaling address from the host part of the short link.
static QUrl signalingFromHost(const QString &host, int port)
{
    const bool local = isLoopbackHost(host) || isPrivateHost(host);
    QUrl url;
    url.setScheme(local ? QStringLiteral("ws") : QStringLiteral("wss"));
    // "four-words-with-hyphens" without a dot stands for a Cloudflare Quick Tunnel.
    const bool quickTunnel = !local && host.contains(u'-') && !host.contains(u'.') && !host.contains(u':');
    url.setHost(quickTunnel ? host + QLatin1String(QuickTunnelDomain) : host);
    url.setPort(local && port == -1 ? 8790 : port);
    return url;
}

Invitation Invitation::create(const QUrl &signalingUrl)
{
    QString code;
    for (int i = 0; i < CodeLength; ++i)
        code += QLatin1Char(CodeAlphabet[QRandomGenerator::system()->generate() & 31]);
    return fromCode(code, signalingUrl);
}

QString Invitation::toLink() const
{
    const QString address = QString::fromLatin1(QUrl::toPercentEncoding(signalingUrl.toString(QUrl::FullyEncoded)));
    if (code.isEmpty())
        return QStringLiteral("llamashare://join/%1.%2?s=%3")
            .arg(QString::fromLatin1(token), QString::fromLatin1(key), address);
    QString grouped = code;
    for (int i = CodeLength - 4; i > 0; i -= 4)
        grouped.insert(i, u'-');

    const int port = signalingUrl.port();
    QUrl compact = signalingFromHost(signalingUrl.host(), port);
    const bool fits = compact == signalingUrl.adjusted(QUrl::StripTrailingSlash)
                      && signalingUrl.host() != QLatin1String("join");
    if (!fits)
        return QStringLiteral("llamashare://join/%1?s=%2").arg(grouped, address);
    compact.setScheme(QStringLiteral("llamashare"));
    if (signalingUrl.scheme() == QLatin1String("ws") && port == 8790)
        compact.setPort(-1);
    QString host = compact.host();
    if (host.endsWith(QLatin1String(QuickTunnelDomain))) {
        host.chop(qsizetype(sizeof(QuickTunnelDomain)) - 1);
        if (signalingFromHost(host, port) == signalingFromHost(compact.host(), port))
            compact.setHost(host);
    }
    compact.setPath(u'/' + grouped);
    return compact.toString(QUrl::FullyEncoded);
}

std::optional<Invitation> Invitation::parse(const QString &link)
{
    QString text = link.trimmed();
    if (!text.contains(QLatin1String("://"))) // also when typed without llamashare://
        text.prepend(QLatin1String("llamashare://"));
    const QUrl url(text, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("llamashare") || !url.userInfo().isEmpty())
        return std::nullopt;
    const QString path = url.path().mid(1);
    QUrl signaling;
    if (url.host() == QLatin1String("join"))
        signaling = QUrl(QUrlQuery(url).queryItemValue(QStringLiteral("s"), QUrl::FullyDecoded), QUrl::StrictMode);
    else if (!url.hasQuery() && !url.hasFragment())
        signaling = signalingFromHost(url.host(), url.port());
    if (!isAllowedSignalingUrl(signaling))
        return std::nullopt;

    if (path.contains(u'.')) {
        const QStringList parts = path.split(u'.');
        if (url.host() != QLatin1String("join") || parts.size() != 2 || !isSecret(parts[0]) || !isSecret(parts[1]))
            return std::nullopt;
        return Invitation{parts[0].toLatin1(), parts[1].toLatin1(), signaling, {}};
    }
    // Easily confused characters never occur in the code and are corrected when typed in.
    QString code = path.toLower().remove(u'-');
    code.replace(u'o', u'0').replace(u'i', u'1').replace(u'l', u'1');
    if (code.size() != CodeLength
        || !std::all_of(code.begin(), code.end(), [](QChar c) { return QLatin1String(CodeAlphabet).contains(c); }))
        return std::nullopt;
    return fromCode(code, signaling);
}

QByteArray Invitation::tokenHash() const
{
    return hashToken(token);
}
