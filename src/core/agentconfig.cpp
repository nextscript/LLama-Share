#include "agentconfig.h"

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

QString powerShellTokenCommand(const QByteArray &token, bool permanent)
{
    const QString format = permanent
        ? QStringLiteral("$env:%1 = '%2'; [Environment]::SetEnvironmentVariable('%1', '%2', 'User')")
        : QStringLiteral("$env:%1 = '%2'");
    return format.arg(QLatin1String(TokenVariable), QString::fromLatin1(token));
}

} // namespace agentconfig
