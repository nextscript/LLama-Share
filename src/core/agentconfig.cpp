#include "agentconfig.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

#include <nlohmann/json.hpp>

namespace agentconfig {

using json = nlohmann::ordered_json;

// JSON strings are also valid double-quoted YAML scalars.
static QString quoted(const QString &text)
{
    return QString::fromStdString(json(text.toStdString()).dump());
}

QString pi(const Provider &p)
{
    const json model{{"id", p.model.toStdString()},
                     {"name", (p.model + QStringLiteral(" (Llama Share)")).toStdString()},
                     {"input", json::array({"text"})},
                     {"contextWindow", p.contextTokens},
                     {"maxTokens", p.maxOutputTokens}};
    const json provider{{"baseUrl", p.baseUrl.toStdString()},
                        {"api", "openai-completions"},
                        {"apiKey", std::string("$") + TokenVariable},
                        {"authHeader", true},
                        {"models", json::array({model})}};
    const json root{{"providers", json{{ProviderId, provider}}}};
    return QString::fromStdString(root.dump(2)) + u'\n';
}

QString ohMyPi(const Provider &p)
{
    return QStringLiteral("providers:\n"
                          "  %1:\n"
                          "    baseUrl: %2\n"
                          "    api: openai-completions\n"
                          "    apiKey: %3\n"
                          "    authHeader: true\n"
                          "    models:\n"
                          "      - id: %4\n"
                          "        name: %5\n"
                          "        input: [text]\n"
                          "        contextWindow: %6\n"
                          "        maxTokens: %7\n")
        .arg(QLatin1String(ProviderId), quoted(p.baseUrl), QLatin1String(TokenVariable),
             quoted(p.model), quoted(p.model + QStringLiteral(" (Llama Share)")),
             QString::number(p.contextTokens), QString::number(p.maxOutputTokens));
}

QString powerShellTokenCommand(const QByteArray &token, bool permanent, const char *variable)
{
    const QString format = permanent
        ? QStringLiteral("$env:%1 = '%2'; [Environment]::SetEnvironmentVariable('%1', '%2', 'User')")
        : QStringLiteral("$env:%1 = '%2'");
    return format.arg(QLatin1String(variable), QString::fromLatin1(token));
}

QString mcpConfigPath(Agent agent)
{
    const QString custom = qEnvironmentVariable("PI_CODING_AGENT_DIR"); // both know this variable
    const QString folder = !custom.isEmpty() ? QDir::fromNativeSeparators(custom)
                                             : QDir::homePath() + (agent == Agent::Pi ? QStringLiteral("/.pi/agent")
                                                                                      : QStringLiteral("/.omp/agent"));
    return folder + QStringLiteral("/mcp.json");
}

static json mcpServer(Agent agent, const QString &url)
{
    json entry;
    if (agent == Agent::OhMyPi)
        entry["type"] = "http";
    entry["url"] = url.toStdString();
    entry["headers"] = json{{"Authorization", std::string("Bearer ${") + McpTokenVariable + "}"}};
    return entry;
}

QString mcpEntry(Agent agent, const QString &url)
{
    const json root{{"mcpServers", json{{ProviderId, mcpServer(agent, url)}}}};
    return QString::fromStdString(root.dump(2)) + u'\n';
}

QByteArray mergeMcpConfig(const QByteArray &existing, Agent agent, const QString &url, QString *error)
{
    json root = existing.trimmed().isEmpty() ? json::object()
                                             : json::parse(existing.cbegin(), existing.cend(), nullptr, false);
    if (!root.is_object() || (root.contains("mcpServers") && !root["mcpServers"].is_object())) {
        *error = QStringLiteral("The existing file is not plain JSON and is not changed. Please add the entry by hand.");
        return {};
    }
    error->clear();
    root["mcpServers"][ProviderId] = mcpServer(agent, url);
    return QByteArray::fromStdString(root.dump(2)) + '\n';
}

bool writeWithBackup(const QString &path, const QByteArray &content, QString *backup, QString *error)
{
    backup->clear();
    if (QFile::exists(path)) {
        *backup = path + QStringLiteral(".backup-") + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
        if (!QFile::copy(path, *backup)) {
            *error = QStringLiteral("The backup could not be created. Nothing was changed.");
            return false;
        }
    }
    QSaveFile file(path);
    if (!QDir().mkpath(QFileInfo(path).path()) || !file.open(QIODevice::WriteOnly)
        || file.write(content) != content.size() || !file.commit()) {
        *error = QStringLiteral("The file could not be written: %1").arg(file.errorString());
        return false;
    }
    return true;
}

} // namespace agentconfig
