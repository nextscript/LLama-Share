#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

// How a tool of a local server may be used by the other side of a connection.
enum class McpShare {
    Ask,        // the owner confirms every call
    Allow,      // calls run without asking
};

struct McpServerConfig {
    enum class Transport { Stdio, Http };

    QString id;                         // letters, digits, _ and -
    Transport transport = Transport::Stdio;

    QString command;                    // one executable, not a shell command
    QStringList args;
    QString cwd;
    QMap<QString, QString> env;         // values count as secrets

    QString url;
    QMap<QString, QString> headers;     // values count as secrets

    bool enabled = false;
    int timeoutSeconds = 60;
    QMap<QString, McpShare> share;      // tools approved for sharing; everything else is local only

    QString validate() const;           // empty = valid
    QStringList missingSecrets() const; // names without a value, for example after an import
    static bool isValidId(const QString &id);
};

// The stored format contains only references to secrets ("secret:<server>/<name>"). Their values
// live in a separate map that the app protects.
namespace mcpconfig {

using Secrets = QMap<QString, QString>;

QByteArray toJson(const QList<McpServerConfig> &servers, Secrets *secrets = nullptr);
QList<McpServerConfig> fromJson(const QByteArray &json, const Secrets &secrets, QString *error = nullptr);

// Reads the formats common among MCP clients ("mcpServers" or "servers"). The result is disabled
// and shares nothing.
QList<McpServerConfig> import(const QByteArray &json, QString *error);

} // namespace mcpconfig
