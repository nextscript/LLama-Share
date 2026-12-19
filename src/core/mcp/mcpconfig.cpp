#include "mcpconfig.h"

#include "invitation.h"
#include "mcpjson.h"

#include <QRegularExpression>
#include <QUrl>

using namespace Qt::StringLiterals;
using namespace mcpjson;

bool McpServerConfig::isValidId(const QString &id)
{
    static const QRegularExpression pattern(u"^[A-Za-z0-9_-]{1,40}$"_s);
    return pattern.match(id).hasMatch();
}

QString McpServerConfig::validate() const
{
    if (!isValidId(id))
        return u"The name may contain up to 40 letters, digits, - and _."_s;
    if (timeoutSeconds < 1 || timeoutSeconds > 3600)
        return u"The timeout must be between 1 and 3600 seconds."_s;
    if (transport == Transport::Stdio)
        return command.trimmed().isEmpty() ? u"The program is missing."_s : QString();
    const QUrl address(url, QUrl::StrictMode);
    const bool https = address.scheme() == "https"_L1;
    const bool local = address.scheme() == "http"_L1 && (isLoopbackHost(address.host()) || isPrivateHost(address.host()));
    if (!address.isValid() || address.host().isEmpty() || !address.userInfo().isEmpty() || !(https || local))
        return u"The address must start with https://. Unencrypted http:// only works on this computer and the home network."_s;
    for (auto it = headers.begin(); it != headers.end(); ++it) {
        static const QRegularExpression name(u"^[A-Za-z0-9-]{1,64}$"_s);
        if (!name.match(it.key()).hasMatch() || it.value().contains(u'\n') || it.value().contains(u'\r'))
            return u"Invalid HTTP header: %1"_s.arg(it.key());
    }
    return {};
}

QStringList McpServerConfig::missingSecrets() const
{
    QStringList missing;
    for (const auto &values : {env, headers}) {
        for (auto it = values.begin(); it != values.end(); ++it) {
            if (it.value().isNull())
                missing.append(it.key());
        }
    }
    return missing;
}

namespace {

QString secretKey(const QString &server, const char *kind, const QString &name)
{
    return u"%1/%2/%3"_s.arg(server, QLatin1String(kind), name);
}

json references(const McpServerConfig &server, const char *kind, const QMap<QString, QString> &values,
                mcpconfig::Secrets *secrets)
{
    json out = json::object();
    for (auto it = values.begin(); it != values.end(); ++it) {
        const QString key = secretKey(server.id, kind, it.key());
        out[it.key().toStdString()] = string(u"secret:"_s + key);
        if (secrets && !it.value().isNull())
            secrets->insert(key, it.value());
    }
    return out;
}

// Values without a stored secret stay null, so that the app can ask for them.
QMap<QString, QString> resolve(const json &refs, const mcpconfig::Secrets &secrets)
{
    QMap<QString, QString> out;
    if (!refs.is_object())
        return out;
    for (const auto &[name, value] : refs.items()) {
        const QString ref = value.is_string() ? QString::fromStdString(value.get<std::string>()) : QString();
        out.insert(QString::fromStdString(name), secrets.value(ref.mid(7)));
    }
    return out;
}

QMap<QString, QString> plainValues(const json &object)
{
    QMap<QString, QString> out;
    if (!object.is_object())
        return out;
    for (const auto &[name, value] : object.items()) {
        if (value.is_string())
            out.insert(QString::fromStdString(name), QString::fromStdString(value.get<std::string>()));
    }
    return out;
}

QStringList strings(const json &list)
{
    QStringList out;
    if (list.is_array()) {
        for (const json &value : list) {
            if (value.is_string())
                out.append(QString::fromStdString(value.get<std::string>()));
        }
    }
    return out;
}

json toList(const QStringList &values)
{
    json out = json::array();
    for (const QString &value : values)
        out.push_back(string(value));
    return out;
}

McpServerConfig readCommon(const QString &id, const json &entry)
{
    McpServerConfig server;
    server.id = id;
    server.command = text(entry, "command");
    server.args = strings(member(entry, "args"));
    server.cwd = text(entry, "cwd");
    server.url = text(entry, "url");
    server.transport = server.command.isEmpty() && !server.url.isEmpty() ? McpServerConfig::Transport::Http
                                                                         : McpServerConfig::Transport::Stdio;
    return server;
}

} // namespace

QByteArray mcpconfig::toJson(const QList<McpServerConfig> &servers, Secrets *secrets)
{
    json list = json::object();
    for (const McpServerConfig &server : servers) {
        json entry;
        if (server.transport == McpServerConfig::Transport::Stdio) {
            entry["transport"] = "stdio";
            entry["command"] = string(server.command);
            entry["args"] = toList(server.args);
            if (!server.cwd.isEmpty())
                entry["cwd"] = string(server.cwd);
            entry["envRefs"] = references(server, "env", server.env, secrets);
        } else {
            entry["transport"] = "streamable-http";
            entry["url"] = string(server.url);
            entry["headerRefs"] = references(server, "header", server.headers, secrets);
        }
        entry["enabled"] = server.enabled;
        entry["timeoutSeconds"] = server.timeoutSeconds;
        QStringList allowed, ask;
        for (auto it = server.share.begin(); it != server.share.end(); ++it)
            (it.value() == McpShare::Allow ? allowed : ask).append(it.key());
        entry["share"] = json{{"enabled", !server.share.isEmpty()},
                              {"allowedTools", toList(allowed + ask)},
                              {"confirmTools", toList(ask)}};
        list[server.id.toStdString()] = entry;
    }
    return dump(json{{"schemaVersion", 1}, {"mcpServers", list}}, 2);
}

QList<McpServerConfig> mcpconfig::fromJson(const QByteArray &data, const Secrets &secrets, QString *error)
{
    QList<McpServerConfig> out;
    const json root = parse(data);
    if (!root.is_object() || member(root, "schemaVersion") != 1) {
        if (error)
            *error = u"The MCP configuration is not readable or comes from a newer version."_s;
        return out;
    }
    const json &servers = member(root, "mcpServers");
    if (!servers.is_object())
        return out;
    for (const auto &[id, entry] : servers.items()) {
        McpServerConfig server = readCommon(QString::fromStdString(id), entry);
        server.env = resolve(member(entry, "envRefs"), secrets);
        server.headers = resolve(member(entry, "headerRefs"), secrets);
        server.enabled = member(entry, "enabled") == true;
        if (const json &timeout = member(entry, "timeoutSeconds"); timeout.is_number_integer())
            server.timeoutSeconds = qBound(1, timeout.get<int>(), 3600);
        const json &share = member(entry, "share");
        if (member(share, "enabled") == true) {
            const QStringList ask = strings(member(share, "confirmTools"));
            for (const QString &tool : strings(member(share, "allowedTools")))
                server.share.insert(tool, ask.contains(tool) ? McpShare::Ask : McpShare::Allow);
        }
        if (McpServerConfig::isValidId(server.id))
            out.append(server);
    }
    return out;
}

QList<McpServerConfig> mcpconfig::import(const QByteArray &data, QString *error)
{
    error->clear();
    QList<McpServerConfig> out;
    const json root = parse(data);
    const json *servers = &member(root, "mcpServers");
    if (!servers->is_object())
        servers = &member(root, "servers");
    if (!servers->is_object()) {
        *error = u"No \"mcpServers\" found. A JSON file as used by other MCP clients is expected."_s;
        return out;
    }
    static const QRegularExpression forbidden(u"[^A-Za-z0-9_-]+"_s);
    for (const auto &[name, entry] : servers->items()) {
        if (!entry.is_object())
            continue;
        const QString id = QString::fromStdString(name).replace(forbidden, u"-"_s).left(40);
        McpServerConfig server = readCommon(id, entry);
        const QString type = text(entry, "type") + text(entry, "transport");
        if (type.contains("sse"_L1)) {
            *error = u"%1 uses the outdated SSE transport, which is not supported."_s.arg(id);
            continue;
        }
        server.env = plainValues(member(entry, "env"));
        server.headers = plainValues(member(entry, "headers"));
        // Our own export only contains references: the values have to be entered.
        server.env.insert(resolve(member(entry, "envRefs"), {}));
        server.headers.insert(resolve(member(entry, "headerRefs"), {}));
        if (McpServerConfig::isValidId(id) && (!server.command.isEmpty() || !server.url.isEmpty()))
            out.append(server);
    }
    if (out.isEmpty() && error->isEmpty())
        *error = u"The file contains no usable server."_s;
    return out;
}
