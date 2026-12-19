#pragma once

#include <QByteArray>
#include <QString>

// Provider entries for the coding agents. The token is never part of the entry itself,
// it lives in the environment variable LLAMA_SHARE_TOKEN.
namespace agentconfig {

inline constexpr char TokenVariable[] = "LLAMA_SHARE_TOKEN";
inline constexpr char ProviderId[] = "llama-share";

struct Provider {
    QString baseUrl;
    QString model;
    int contextTokens = 0;
    int maxOutputTokens = 0;
};

QString pi(const Provider &provider);     // ~/.pi/agent/models.json
QString ohMyPi(const Provider &provider); // ~/.omp/agent/models.yml

// Command that sets the token for the current terminal, and with permanent for all future ones too.
QString powerShellTokenCommand(const QByteArray &token, bool permanent = false,
                               const char *variable = TokenVariable);

// The local MCP endpoint in the agents' own MCP configuration. The existing provider entries are
// separate files and stay as they are.
enum class Agent { Pi, OhMyPi };
inline constexpr char McpTokenVariable[] = "LLAMA_SHARE_MCP_TOKEN";

QString mcpConfigPath(Agent agent);
QString mcpEntry(Agent agent, const QString &url);
// Adds or replaces only the Llama Share entry. Empty and error set if the file is not plain JSON.
QByteArray mergeMcpConfig(const QByteArray &existing, Agent agent, const QString &url, QString *error);
// Writes the file after saving the previous one next to it. Returns the name of the backup, if any.
bool writeWithBackup(const QString &path, const QByteArray &content, QString *backup, QString *error);

} // namespace agentconfig
