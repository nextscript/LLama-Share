#include "mcppage.h"

#include "mcpdialogs.h"
#include "mcppeerbridge.h"
#include "theme.h"

#include <QCheckBox>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>

using namespace Qt::StringLiterals;
using theme::label;

// One server, either local or offered by another device.
class McpServerRow : public QFrame
{
public:
    McpServerRow(AppContext *context, const QString &server, McpPeerBridge *bridge)
        : m_context(context), m_server(server), m_bridge(bridge)
    {
        setObjectName(u"row"_s);
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(10, 7, 8, 7);
        row->setSpacing(8);
        m_enabled = new QCheckBox;
        m_enabled->setObjectName(u"mcpEnable"_s);
        m_enabled->setAccessibleName(u"Enable "_s + server);
        m_enabled->setToolTip(u"Enable or disable this server"_s);
        row->addWidget(m_enabled);
        if (bridge) {
            m_enabled->hide();
            row->addWidget(theme::iconLabel("monitor", 18));
        }
        auto *text = new QVBoxLayout;
        text->setSpacing(2);
        auto *name = new theme::ElideLabel(server);
        name->setObjectName(u"name"_s);
        m_detail = new theme::ElideLabel;
        m_detail->setObjectName(u"small"_s);
        text->addWidget(name);
        text->addWidget(m_detail);
        row->addLayout(text, 1);
        m_state = new theme::Badge;
        row->addWidget(m_state);
        m_tools = theme::iconButton("tools", u"Tools and sharing"_s);
        m_tools->setObjectName(u"mcpToolsButton"_s);
        row->addWidget(m_tools);
        connect(m_tools, &QPushButton::clicked, this, [this] {
            auto *dialog = new McpToolsDialog(&m_context->mcp, m_server, m_bridge, window());
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->open();
        });
        if (bridge)
            return;
        connect(m_enabled, &QCheckBox::clicked, this, [this](bool on) { m_context->mcp.setEnabled(m_server, on); });
        QPushButton *more = theme::iconButton("gear", u"Server settings"_s);
        auto *menu = new QMenu(more);
        menu->addAction(u"Edit…"_s, this, [this] { edit(); });
        m_reconnect = menu->addAction(u"Reconnect"_s, this, [this] { m_context->mcp.reconnect(m_server); });
        m_refreshTools = menu->addAction(u"Refresh tools"_s, this, [this] {
            if (McpClient *client = m_context->mcp.client(m_server))
                client->refreshTools();
        });
        m_diagnostics = menu->addAction(u"Show log…"_s, this, [this] {
            const McpClient *client = m_context->mcp.client(m_server);
            QMessageBox box(QMessageBox::NoIcon, u"Log of %1"_s.arg(m_server),
                            client && !client->diagnostics().isEmpty() ? client->diagnostics().right(6000) : u"The server has not logged anything."_s,
                            QMessageBox::Close, window());
            box.setTextFormat(Qt::PlainText);
            box.exec();
        });
        menu->addSeparator();
        menu->addAction(u"Remove…"_s, this, [this] {
            if (QMessageBox::question(window(), u"Remove MCP server"_s,
                                      u"Remove %1 including its approvals?"_s.arg(m_server)) == QMessageBox::Yes)
                m_context->mcp.removeServer(m_server);
        });
        more->setMenu(menu);
        row->addWidget(more);
    }

    void refresh()
    {
        if (m_bridge) {
            int count = 0, asks = 0;
            for (const auto &tool : m_bridge->remoteTools()) {
                count += tool.server == m_server;
                asks += tool.server == m_server && tool.confirm;
            }
            m_detail->setFullText(u"Remote on %1 · tools: %2%3"_s.arg(m_bridge->peerName()).arg(count)
                                      .arg(asks ? u" · %1 ask first"_s.arg(asks) : QString()));
            m_state->set(u"Remote"_s, theme::Accent);
            return;
        }
        const McpServerConfig *config = m_context->mcp.server(m_server);
        if (!config)
            return;
        const McpClient *client = m_context->mcp.client(m_server);
        const auto state = client ? client->state() : McpClient::State::Off;
        m_enabled->setChecked(config->enabled);
        const QStringList missing = config->missingSecrets();
        QString detail = config->transport == McpServerConfig::Transport::Http ? u"Local · HTTP"_s : u"Local · stdio"_s;
        if (!missing.isEmpty())
            detail += u" · value missing: "_s + missing.join(u", "_s);
        else if (state == McpClient::State::Failed)
            detail += u" · "_s + client->error();
        else if (state == McpClient::State::Ready)
            detail += u" · tools: %1"_s.arg(client->tools().size());
        if (!config->share.isEmpty())
            detail += u" · %1 shared"_s.arg(config->share.size());
        m_detail->setFullText(detail);
        if (!config->enabled || !m_context->mcp.isActive())
            m_state->set(u"Off"_s, theme::Muted);
        else if (state == McpClient::State::Ready)
            m_state->set(u"Connected"_s, theme::Green);
        else if (state == McpClient::State::Failed)
            m_state->set(u"Error"_s, theme::Red);
        else
            m_state->set(u"Connecting"_s, theme::Amber);
        m_tools->setEnabled(state == McpClient::State::Ready);
        m_reconnect->setEnabled(client);
        m_refreshTools->setEnabled(state == McpClient::State::Ready);
        m_diagnostics->setEnabled(client);
    }

private:
    void edit()
    {
        const McpServerConfig *config = m_context->mcp.server(m_server);
        if (!config)
            return;
        McpServerDialog dialog(*config, {}, window());
        if (dialog.exec() == QDialog::Accepted) {
            // Approvals may have been changed while the dialog was open.
            McpServerConfig changed = dialog.config();
            if (const McpServerConfig *now = m_context->mcp.server(m_server)) {
                changed.share = now->share;
                changed.enabled = now->enabled;
                m_context->mcp.putServer(changed);
            }
        }
    }

    AppContext *m_context;
    QString m_server;
    QPointer<McpPeerBridge> m_bridge;
    QCheckBox *m_enabled;
    theme::ElideLabel *m_detail;
    theme::Badge *m_state;
    QPushButton *m_tools;
    QAction *m_reconnect = nullptr, *m_refreshTools = nullptr, *m_diagnostics = nullptr;
};

static QVBoxLayout *addList(QVBoxLayout *card, QLabel *empty)
{
    auto *frame = new QFrame;
    frame->setObjectName(u"list"_s);
    auto *outer = new QVBoxLayout(frame);
    outer->setContentsMargins(1, 1, 1, 1);
    outer->setSpacing(0);
    auto *rows = new QVBoxLayout;
    rows->setSpacing(0);
    outer->addLayout(rows);
    empty->setWordWrap(true);
    empty->setContentsMargins(12, 11, 12, 11);
    outer->addWidget(empty);
    card->addWidget(frame);
    return rows;
}

McpPage::McpPage(AppContext *context, bool clientMode, QWidget *parent) : QWidget(parent), m_context(context)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(10);

    QVBoxLayout *localCard = theme::addCard(layout);
    QHBoxLayout *header = theme::cardHeader(localCard, "layers", u"MCP servers"_s);
    header->addStretch();
    QPushButton *more = theme::iconButton("folder", u"Import and export"_s);
    auto *menu = new QMenu(more);
    menu->addAction(u"Import…"_s, this, &McpPage::importServers);
    menu->addAction(u"Export without secrets…"_s, this, &McpPage::exportServers);
    more->setMenu(menu);
    m_add = theme::button(u"Add"_s, "primary", "plus");
    m_add->setObjectName(u"mcpAdd"_s);
    header->addWidget(more);
    header->addWidget(m_add);
    m_enabled = new QCheckBox(u"Use MCP tools"_s);
    m_enabled->setObjectName(u"mcpActive"_s);
    localCard->addWidget(m_enabled);
    m_local = addList(localCard, m_noLocal = label(QString(), "muted"));

    QVBoxLayout *remoteCard = theme::addCard(layout);
    theme::cardHeader(remoteCard, "monitor", u"Tools of connected devices"_s)->addStretch();
    m_remote = addList(remoteCard, m_noRemote = label(QString(), "muted"));
    if (clientMode) {
        m_shareWithHost = new QCheckBox(u"The host may use the tools I have approved for sharing"_s);
        m_shareWithHost->setObjectName(u"mcpShareWithHost"_s);
        remoteCard->addWidget(m_shareWithHost);
        connect(m_shareWithHost, &QCheckBox::clicked, this, [this](bool on) {
            AppSettings settings = m_context->settings;
            settings.mcpShareWithHost = on;
            m_context->update(settings);
        });
    }

    QVBoxLayout *agentCard = theme::addCard(layout);
    header = theme::cardHeader(agentCard, "link", u"Agent on this computer"_s);
    header->addStretch();
    m_agent = theme::button(u"Connect agent…"_s, "secondary");
    m_agent->setObjectName(u"mcpConnectAgent"_s);
    header->addWidget(m_agent);
    m_gateway = new QCheckBox(u"Offer the tools to local agents"_s);
    m_gateway->setObjectName(u"mcpGateway"_s);
    agentCard->addWidget(m_gateway);
    m_gatewayState = label(QString(), "muted");
    m_gatewayState->setWordWrap(true);
    agentCard->addWidget(m_gatewayState);
    layout->addStretch();

    connect(m_enabled, &QCheckBox::clicked, this, [this](bool on) {
        AppSettings settings = m_context->settings;
        settings.mcpEnabled = on;
        m_context->update(settings);
    });
    connect(m_gateway, &QCheckBox::clicked, this, [this](bool on) {
        AppSettings settings = m_context->settings;
        settings.gatewayEnabled = on;
        m_context->update(settings);
    });
    connect(m_add, &QPushButton::clicked, this, &McpPage::addServer);
    connect(m_agent, &QPushButton::clicked, this, [this] { McpAgentDialog(m_context, window()).exec(); });
    connect(&m_context->mcp, &McpManager::changed, this, &McpPage::refresh);
    connect(&m_context->mcp, &McpManager::toolsChanged, this, &McpPage::refresh);
    connect(&m_context->mcp, &McpManager::configChanged, this, &McpPage::refresh);
    connect(&m_context->mcp, &McpManager::peersChanged, this, &McpPage::refresh);
    connect(&m_context->gateway, &McpLocalGateway::changed, this, &McpPage::refresh);
    connect(m_context, &AppContext::changed, this, &McpPage::refresh);
    refresh();
}

void McpPage::addServer()
{
    QStringList taken;
    for (const McpServerConfig &server : m_context->mcp.servers())
        taken.append(server.id);
    McpServerConfig config;
    McpServerDialog dialog(config, taken, window());
    if (dialog.exec() != QDialog::Accepted)
        return;
    config = dialog.config();
    config.enabled = true; // entered by hand just now
    m_context->mcp.putServer(config);
    if (!m_context->settings.mcpEnabled) {
        AppSettings settings = m_context->settings;
        settings.mcpEnabled = true;
        m_context->update(settings);
    }
}

void McpPage::importServers()
{
    QStringList existing;
    for (const McpServerConfig &server : m_context->mcp.servers())
        existing.append(server.id);
    McpImportDialog dialog(existing, window());
    if (dialog.exec() != QDialog::Accepted)
        return;
    const auto servers = dialog.result();
    for (const McpServerConfig &server : servers)
        m_context->mcp.putServer(server);
}

void McpPage::exportServers()
{
    const QString path = QFileDialog::getSaveFileName(window(), u"Export MCP servers"_s, u"llama-share-mcp.json"_s, u"JSON (*.json)"_s);
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    const QByteArray json = mcpconfig::toJson(m_context->mcp.servers());
    if (!file.open(QIODevice::WriteOnly) || file.write(json) != json.size() || !file.commit())
        QMessageBox::warning(window(), u"Export MCP servers"_s, file.errorString().toHtmlEscaped());
}

void McpPage::refresh()
{
    const bool active = m_context->settings.mcpEnabled;
    m_enabled->setChecked(active);
    QStringList local;
    for (const McpServerConfig &server : m_context->mcp.servers())
        local.append(server.id);
    theme::syncRows(m_local, m_localRows, local,
                    [this](const QString &id) { return new McpServerRow(m_context, id, nullptr); });
    for (McpServerRow *row : std::as_const(m_localRows))
        row->refresh();
    m_noLocal->setText(u"No servers yet. Add a program or an address, or import an existing configuration."_s);
    m_noLocal->setVisible(local.isEmpty());

    QStringList remote;
    QHash<QString, std::pair<QString, McpPeerBridge *>> sources;
    for (McpPeerBridge *peer : m_context->mcp.peers()) {
        for (const auto &tool : peer->remoteTools()) {
            const QString key = peer->peerId() + u'/' + tool.server;
            if (!sources.contains(key)) {
                sources.insert(key, {tool.server, peer});
                remote.append(key);
            }
        }
    }
    theme::syncRows(m_remote, m_remoteRows, remote, [this, &sources](const QString &key) {
        return new McpServerRow(m_context, sources[key].first, sources[key].second);
    });
    for (McpServerRow *row : std::as_const(m_remoteRows))
        row->refresh();
    m_noRemote->setText(u"No tools are shared with you at the moment."_s);
    m_noRemote->setVisible(remote.isEmpty());
    if (m_shareWithHost)
        m_shareWithHost->setChecked(m_context->settings.mcpShareWithHost);

    m_gateway->setChecked(m_context->settings.gatewayEnabled);
    m_gateway->setEnabled(active);
    const QString url = m_context->gateway.url();
    m_agent->setEnabled(!url.isEmpty());
    const QString error = m_context->gatewayError();
    m_gatewayState->setText(!error.isEmpty() ? error
                            : url.isEmpty()  ? u"Off"_s
                                             : u"%1 · tools: %2 · only reachable from this computer"_s.arg(url).arg(m_context->gateway.tools().size()));
    theme::setColor(m_gatewayState, error.isEmpty() ? theme::Muted : theme::Red);
}
