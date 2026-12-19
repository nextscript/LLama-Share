#pragma once

#include "appsettings.h"
#include "mcplocalgateway.h"
#include "mcpmanager.h"
#include "transfermanager.h"

#include <QObject>

// What both modes share: settings, the configured MCP servers and the endpoint for local agents.
class AppContext : public QObject
{
    Q_OBJECT
public:
    explicit AppContext(const AppSettings &settings, QObject *parent = nullptr);

    AppSettings settings;
    McpManager mcp;
    McpLocalGateway gateway;

    void update(const AppSettings &changed); // saves and applies
    void apply();                            // brings MCP in line with the settings
    void configure(TransferManager *transfers) const;
    QString gatewayError() const { return m_gatewayError; }

Q_SIGNALS:
    void changed();                          // settings or the endpoint

private:
    QString m_gatewayError;
};
