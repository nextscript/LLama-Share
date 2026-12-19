#pragma once

#include "appcontext.h"

#include <QHash>
#include <QWidget>

class McpServerRow;
class QCheckBox;
class QLabel;
class QPushButton;
class QVBoxLayout;

// Local MCP servers, tools of connected devices and the endpoint for agents on this computer.
class McpPage : public QWidget
{
    Q_OBJECT
public:
    McpPage(AppContext *context, bool clientMode, QWidget *parent = nullptr);

private:
    void refresh();
    void addServer();
    void importServers();
    void exportServers();

    AppContext *m_context;
    QCheckBox *m_enabled;
    QCheckBox *m_gateway;
    QCheckBox *m_shareWithHost = nullptr;
    QPushButton *m_add;
    QVBoxLayout *m_local;
    QVBoxLayout *m_remote;
    QLabel *m_noLocal;
    QLabel *m_noRemote;
    QLabel *m_gatewayState;
    QPushButton *m_agent;
    QHash<QString, McpServerRow *> m_localRows;
    QHash<QString, McpServerRow *> m_remoteRows;
};
