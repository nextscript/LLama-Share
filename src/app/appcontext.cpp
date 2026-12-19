#include "appcontext.h"

#include "invitation.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

AppContext::AppContext(const AppSettings &s, QObject *parent) : QObject(parent), settings(s), gateway(&mcp)
{
    gateway.setArtifactFolder(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + u"/mcp-results"_s);
    mcpconfig::Secrets secrets;
    const QJsonObject stored = QJsonDocument::fromJson(settings.mcpSecrets.toUtf8()).object();
    for (auto it = stored.begin(); it != stored.end(); ++it)
        secrets.insert(it.key(), it->toString());
    if (!settings.mcpServers.isEmpty())
        mcp.setServers(mcpconfig::fromJson(settings.mcpServers.toUtf8(), secrets));
    connect(&mcp, &McpManager::configChanged, this, [this] {
        mcpconfig::Secrets values;
        settings.mcpServers = QString::fromUtf8(mcpconfig::toJson(mcp.servers(), &values));
        QJsonObject json;
        for (auto it = values.begin(); it != values.end(); ++it)
            json.insert(it.key(), it.value());
        settings.mcpSecrets = json.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact));
        settings.save();
    });
    apply();
}

void AppContext::update(const AppSettings &changed)
{
    settings = changed;
    settings.save();
    apply();
    Q_EMIT this->changed();
}

void AppContext::apply()
{
    mcp.setActive(settings.mcpEnabled);
    const bool wanted = settings.mcpEnabled && settings.gatewayEnabled;
    const QString url = u"http://127.0.0.1:%1/mcp"_s.arg(settings.gatewayPort);
    if (!wanted) {
        m_gatewayError.clear();
        gateway.close();
    } else if (gateway.url() != url) {
        if (!isValidGuestKey(settings.gatewayToken.toLatin1())) {
            // Stays the same, so that the agent only has to be set up once.
            settings.gatewayToken = QString::fromLatin1(randomToken());
            settings.save();
        }
        m_gatewayError = gateway.listen(quint16(settings.gatewayPort), settings.gatewayToken.toLatin1())
                             ? QString()
                             : u"Port %1 cannot be opened. A different one can be set in the settings."_s.arg(settings.gatewayPort);
    }
}

void AppContext::configure(TransferManager *transfers) const
{
    TransferLimits limits;
    limits.maxFileBytes = settings.maxFileGiB * 1024LL * 1024 * 1024;
    limits.maxActive = settings.maxTransfers;
    limits.bytesPerSecond = settings.uploadMiBps * 1024LL * 1024;
    limits.keepPartial = settings.keepPartial;
    limits.partialHours = settings.partialHours;
    transfers->setLimits(limits);
    if (transfers->folder() != settings.downloadFolder)
        transfers->setFolder(settings.downloadFolder);
}
