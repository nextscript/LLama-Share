#include "iceconfig.h"

#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>

bool IceConfig::hasTurn() const
{
    return std::any_of(servers.begin(), servers.end(), [](const auto &s) { return s.turn; });
}

bool IceConfig::addUrl(const QString &url, const QString &username, const QString &password)
{
    static const QRegularExpression pattern(QStringLiteral(
        R"(^(stun|turn):(\[[0-9a-fA-F:.]+\]|[^\s:/?\[\]]+)(?::(\d{1,5}))?(?:\?transport=(\w+))?$)"));
    const auto match = pattern.match(url.trimmed());
    if (!match.hasMatch())
        return false;
    const QString transport = match.captured(4);
    if (!transport.isEmpty() && transport != QLatin1String("udp"))
        return false;

    IceServerEntry entry;
    entry.turn = match.captured(1) == QLatin1String("turn");
    entry.host = match.captured(2);
    if (entry.host.startsWith(u'['))
        entry.host = entry.host.mid(1, entry.host.size() - 2);
    if (!match.captured(3).isEmpty()) {
        const int port = match.captured(3).toInt();
        if (port < 1 || port > 65535)
            return false;
        entry.port = quint16(port);
    }
    if (entry.turn) {
        if (username.isEmpty() || password.isEmpty())
            return false;
        entry.username = username;
        entry.password = password;
    }
    servers.push_back(std::move(entry));
    return true;
}

void IceConfig::addServers(const QJsonArray &iceServers)
{
    for (const QJsonValue &value : iceServers) {
        const QJsonObject server = value.toObject();
        const QJsonValue urls = server[QLatin1String("urls")];
        const QJsonArray list = urls.isArray() ? urls.toArray() : QJsonArray{urls};
        for (const QJsonValue &url : list)
            addUrl(url.toString(), server[QLatin1String("username")].toString(),
                   server[QLatin1String("credential")].toString());
    }
}
