#include "mcpdialogs.h"

#include "appcontext.h"
#include "mcppeerbridge.h"
#include "mcppolicy.h"
#include "theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QTimer>
#include <QTreeWidget>

using namespace Qt::StringLiterals;
using theme::label;

namespace {

// Stands for a stored value, so that secrets do not appear when a server is edited.
const QString Hidden = u"••••••"_s;

QString toLines(const QMap<QString, QString> &values, const QString &separator)
{
    QStringList lines;
    for (auto it = values.begin(); it != values.end(); ++it)
        lines.append(it.key() + separator + (it->isEmpty() ? QString() : Hidden));
    return lines.join(u'\n');
}

QMap<QString, QString> fromLines(const QString &text, QChar separator, const QMap<QString, QString> &previous)
{
    QMap<QString, QString> result;
    const QStringList lines = text.split(u'\n');
    for (const QString &line : lines) {
        if (line.trimmed().isEmpty())
            continue;
        const qsizetype at = line.indexOf(separator);
        const QString name = line.left(at < 0 ? line.size() : at).trimmed();
        const QString value = at < 0 ? QString() : line.mid(at + 1).trimmed();
        result.insert(name, value == Hidden ? previous.value(name) : value);
    }
    return result;
}

QPlainTextEdit *textBox(const QString &text, int lines, const QString &placeholder = {})
{
    auto *box = new QPlainTextEdit(text);
    box->setPlaceholderText(placeholder);
    box->setTabChangesFocus(true);
    box->setFixedHeight(lines * 19 + 20);
    return box;
}

QLabel *hintLabel(const QString &text)
{
    QLabel *hint = label(text, "muted");
    hint->setWordWrap(true);
    return hint;
}

// Qt does not include wrapped text in the minimum size, so that it would overlap its neighbors.
void growToContent(QDialog *dialog)
{
    QTimer::singleShot(0, dialog, [dialog] {
        const int needed = dialog->layout()->totalHeightForWidth(dialog->width());
        if (needed > dialog->height())
            dialog->resize(dialog->width(), needed);
    });
}

QVBoxLayout *dialogLayout(QDialog *dialog, const QString &title, int width)
{
    dialog->setWindowTitle(title);
    auto *layout = new QVBoxLayout(dialog);
    // Grows with its content. A fixed minimum width of the dialog would switch that off.
    layout->setSizeConstraint(QLayout::SetMinimumSize);
    layout->addStrut(width - 36);
    growToContent(dialog);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);
    return layout;
}

QFormLayout *formIn(QWidget *page)
{
    auto *form = new QFormLayout(page);
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(9);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    return form;
}

QString indented(const QByteArray &json)
{
    const QJsonDocument document = QJsonDocument::fromJson(json);
    return document.isNull() ? QString::fromUtf8(json) : QString::fromUtf8(document.toJson()).trimmed();
}

// Text parts of a tool result. The rest is only named.
QString readable(const QByteArray &result)
{
    const QJsonObject root = QJsonDocument::fromJson(mcppolicy::textOnlyResult(result, {})).object();
    QStringList parts;
    const QJsonArray content = root["content"_L1].toArray();
    for (const QJsonValue &part : content) {
        if (part["type"_L1] == "text"_L1)
            parts.append(part["text"_L1].toString());
    }
    const QString text = parts.join(u'\n');
    return text.isEmpty() ? indented(result) : text;
}

} // namespace

// ---------------------------------------------------------------- server

McpServerDialog::McpServerDialog(const McpServerConfig &config, const QStringList &takenIds, QWidget *parent)
    : QDialog(parent), m_initial(config), m_taken(takenIds)
{
    const bool isNew = config.id.isEmpty();
    QVBoxLayout *layout = dialogLayout(this, isNew ? u"Add MCP server"_s : u"Edit MCP server"_s, 500);
    auto *common = new QWidget;
    QFormLayout *form = formIn(common);
    m_id = new QLineEdit(config.id);
    m_id->setObjectName(u"mcpId"_s);
    m_id->setPlaceholderText(u"letters, digits, _ and -"_s);
    m_id->setEnabled(isNew); // approvals and agents refer to the name
    form->addRow(u"Name"_s, m_id);
    m_transport = new QComboBox;
    m_transport->setObjectName(u"mcpTransport"_s);
    m_transport->addItem(u"Program on this computer (stdio)"_s);
    m_transport->addItem(u"Address (Streamable HTTP)"_s);
    m_transport->setCurrentIndex(config.transport == McpServerConfig::Transport::Http);
    form->addRow(u"Type"_s, m_transport);
    layout->addWidget(common);

    m_stdio = new QWidget;
    form = formIn(m_stdio);
    auto *commandRow = new QHBoxLayout;
    m_command = new QLineEdit(config.command);
    m_command->setObjectName(u"mcpCommand"_s);
    QPushButton *browse = theme::iconButton("folder", u"Choose program…"_s);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, u"MCP server program"_s);
        if (!file.isEmpty())
            m_command->setText(QDir::toNativeSeparators(file));
    });
    commandRow->addWidget(m_command, 1);
    commandRow->addWidget(browse);
    form->addRow(u"Program"_s, commandRow);
    form->addRow(u"Arguments,\none per line"_s, m_args = textBox(config.args.join(u'\n'), 3));
    m_args->setObjectName(u"mcpArgs"_s);
    auto *cwdRow = new QHBoxLayout;
    m_cwd = new QLineEdit(config.cwd);
    m_cwd->setPlaceholderText(u"optional"_s);
    QPushButton *browseCwd = theme::iconButton("folder", u"Choose working folder…"_s);
    connect(browseCwd, &QPushButton::clicked, this, [this] {
        const QString folder = QFileDialog::getExistingDirectory(this, u"Working folder"_s, m_cwd->text());
        if (!folder.isEmpty())
            m_cwd->setText(QDir::toNativeSeparators(folder));
    });
    cwdRow->addWidget(m_cwd, 1);
    cwdRow->addWidget(browseCwd);
    form->addRow(u"Working folder"_s, cwdRow);
    form->addRow(u"Environment"_s, m_env = textBox(toLines(config.env, u"="_s), 3, u"NAME=value"_s));
    form->addRow(hintLabel(u"The program and its runtime (Node.js, Python …) have to be installed already. "
                           u"Llama Share installs nothing and does not use a shell."_s));
    layout->addWidget(m_stdio);

    m_http = new QWidget;
    form = formIn(m_http);
    m_url = new QLineEdit(config.url);
    m_url->setPlaceholderText(u"https://example.com/mcp"_s);
    form->addRow(u"Address"_s, m_url);
    form->addRow(u"Headers"_s, m_headers = textBox(toLines(config.headers, u": "_s), 3, u"Authorization: Bearer …"_s));
    layout->addWidget(m_http);

    auto *more = new QWidget;
    form = formIn(more);
    m_timeout = new QSpinBox;
    m_timeout->setRange(5, 3600);
    m_timeout->setValue(config.timeoutSeconds);
    form->addRow(u"Timeout per call (seconds)"_s, m_timeout);
    form->addRow(hintLabel(AppSettings::canStoreSecrets()
                               ? u"Values of environment variables and headers are stored encrypted and are never exported or shared."_s
                               : u"Values of environment variables and headers are only kept until the app is closed."_s));
    layout->addWidget(more);
    m_status = hintLabel({});
    m_status->hide();
    layout->addWidget(m_status);
    layout->addStretch();

    auto *buttons = new QHBoxLayout;
    m_test = theme::button(u"Test connection"_s, "secondary");
    QPushButton *cancel = theme::button(u"Cancel"_s, "secondary");
    QPushButton *save = theme::button(u"Save"_s, "primary");
    save->setObjectName(u"mcpSave"_s);
    save->setDefault(true);
    buttons->addWidget(m_test);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(save);
    layout->addLayout(buttons);
    connect(m_transport, &QComboBox::currentIndexChanged, this, &McpServerDialog::showTransport);
    connect(m_test, &QPushButton::clicked, this, &McpServerDialog::test);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(save, &QPushButton::clicked, this, &McpServerDialog::accept);
    showTransport();
}

void McpServerDialog::showTransport()
{
    const bool http = m_transport->currentIndex() == 1;
    m_stdio->setVisible(!http);
    m_http->setVisible(http);
    adjustSize();
    growToContent(this);
}

McpServerConfig McpServerDialog::config() const
{
    McpServerConfig c = m_initial; // keeps approvals and whether it is enabled
    c.id = m_id->text().trimmed();
    c.timeoutSeconds = m_timeout->value();
    c.command.clear();
    c.args.clear();
    c.cwd.clear();
    c.env.clear();
    c.url.clear();
    c.headers.clear();
    if (m_transport->currentIndex() == 1) {
        c.transport = McpServerConfig::Transport::Http;
        c.url = m_url->text().trimmed();
        c.headers = fromLines(m_headers->toPlainText(), u':', m_initial.headers);
    } else {
        c.transport = McpServerConfig::Transport::Stdio;
        c.command = m_command->text().trimmed();
        const QStringList lines = m_args->toPlainText().split(u'\n');
        for (const QString &line : lines) {
            if (!line.isEmpty())
                c.args.append(line);
        }
        c.cwd = QDir::fromNativeSeparators(m_cwd->text().trimmed());
        c.env = fromLines(m_env->toPlainText(), u'=', m_initial.env);
    }
    return c;
}

QString McpServerDialog::problem() const
{
    const McpServerConfig c = config();
    if (m_initial.id.isEmpty() && m_taken.contains(c.id))
        return u"A server with this name already exists."_s;
    return c.validate();
}

void McpServerDialog::setStatus(const QString &text, const char *color)
{
    m_status->setText(text);
    theme::setColor(m_status, color);
    m_status->setVisible(!text.isEmpty());
    growToContent(this);
}

void McpServerDialog::test()
{
    if (const QString error = problem(); !error.isEmpty()) {
        setStatus(error, theme::Red);
        return;
    }
    delete m_probe;
    m_probe = new McpClient(config(), this);
    setStatus(u"Connecting …"_s, theme::Amber);
    const auto update = [this] {
        if (m_probe->state() == McpClient::State::Ready) {
            setStatus(u"Connected to %1, protocol %2, %3 tools."_s.arg(m_probe->serverName(), m_probe->protocolVersion())
                          .arg(m_probe->tools().size()), theme::Green);
        } else if (m_probe->state() == McpClient::State::Failed) {
            setStatus(m_probe->error(), theme::Red);
        }
    };
    connect(m_probe, &McpClient::stateChanged, this, update);
    connect(m_probe, &McpClient::toolsChanged, this, update);
    m_probe->open();
}

void McpServerDialog::accept()
{
    if (const QString error = problem(); !error.isEmpty()) {
        setStatus(error, theme::Red);
        return;
    }
    QDialog::accept();
}

// ---------------------------------------------------------------- tools

McpToolsDialog::McpToolsDialog(McpManager *manager, const QString &server, McpPeerBridge *bridge, QWidget *parent)
    : QDialog(parent), m_manager(manager), m_server(server), m_bridge(bridge), m_remote(bridge)
{
    QVBoxLayout *layout = dialogLayout(this, m_remote ? u"Tools of %1 on %2"_s.arg(server, bridge->peerName())
                                                      : u"Tools of %1"_s.arg(server), 560);
    m_summary = hintLabel({});
    layout->addWidget(m_summary);
    m_tree = new QTreeWidget;
    m_tree->setObjectName(u"mcpTools"_s);
    m_tree->setRootIsDecorated(false);
    m_tree->setHeaderLabels({u"Tool"_s, m_remote ? u"Runs on"_s : u"Sharing"_s});
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_tree->header()->resizeSection(1, 190);
    m_tree->setMinimumHeight(190);
    layout->addWidget(m_tree, 1);
    m_details = new QPlainTextEdit;
    m_details->setReadOnly(true);
    m_details->setTabChangesFocus(true);
    m_details->setMinimumHeight(130);
    layout->addWidget(m_details, 1);
    m_last = hintLabel({});
    layout->addWidget(m_last);
    layout->addWidget(label(u"Arguments for a test call (JSON)"_s, "muted"));
    auto *row = new QHBoxLayout;
    m_arguments = textBox(u"{}"_s, 2);
    m_call = theme::button(u"Test call…"_s, "secondary", "play");
    m_call->setObjectName(u"mcpCall"_s);
    row->addWidget(m_arguments, 1);
    row->addWidget(m_call, 0, Qt::AlignBottom);
    layout->addLayout(row);

    connect(m_tree, &QTreeWidget::currentItemChanged, this, &McpToolsDialog::showTool);
    connect(m_call, &QPushButton::clicked, this, &McpToolsDialog::call);
    connect(manager, &McpManager::toolsChanged, this, &McpToolsDialog::refresh, Qt::QueuedConnection);
    connect(manager, &McpManager::peersChanged, this, &McpToolsDialog::refresh, Qt::QueuedConnection);
    refresh();
}

const McpTool *McpToolsDialog::current() const
{
    const QTreeWidgetItem *item = m_tree->currentItem();
    if (!item)
        return nullptr;
    const QString name = item->data(0, Qt::UserRole).toString();
    if (!m_remote)
        return m_manager->findTool(m_server, name);
    if (m_bridge) {
        for (const auto &remote : m_bridge->remoteTools()) {
            if (remote.server == m_server && remote.tool.name == name)
                return &remote.tool;
        }
    }
    return nullptr;
}

void McpToolsDialog::refresh()
{
    const QString selected = m_tree->currentItem() ? m_tree->currentItem()->data(0, Qt::UserRole).toString() : QString();
    QList<std::pair<McpTool, bool>> tools;
    if (m_bridge) {
        for (const auto &remote : m_bridge->remoteTools()) {
            if (remote.server == m_server)
                tools.append({remote.tool, remote.confirm});
        }
    } else if (const McpClient *client = m_remote ? nullptr : m_manager->client(m_server)) {
        for (const McpTool &tool : client->tools())
            tools.append({tool, false});
    }
    m_summary->setText(m_remote ? u"These tools run on the other device. Its owner can withdraw them at any time."_s
                                : u"Nothing is shared by default. A guest also needs your permission in its own settings."_s);
    const QSignalBlocker blocker(m_tree);
    m_tree->clear();
    for (const auto &[tool, confirm] : std::as_const(tools)) {
        auto *item = new QTreeWidgetItem(m_tree);
        item->setText(0, tool.name + (tool.claimsDestructive ? u"   (changes data)"_s
                                      : tool.claimsReadOnly  ? u"   (read only)"_s : QString()));
        item->setData(0, Qt::UserRole, tool.name);
        if (m_remote) {
            item->setText(1, confirm ? u"Remote, asks each time"_s : u"Remote"_s);
        } else {
            auto *share = new QComboBox;
            share->setAccessibleName(u"Sharing of "_s + tool.name);
            share->addItems({u"Not shared"_s, u"Ask every time"_s, u"Allow"_s});
            const auto value = m_manager->shareOf(m_server, tool.name);
            share->setCurrentIndex(!value ? 0 : *value == McpShare::Ask ? 1 : 2);
            connect(share, &QComboBox::activated, this, [this, name = tool.name](int index) {
                m_manager->setShare(m_server, name, index == 0   ? std::optional<McpShare>()
                                                    : index == 1 ? McpShare::Ask
                                                                 : McpShare::Allow);
            });
            m_tree->setItemWidget(item, 1, share);
            item->setSizeHint(1, {180, 38});
        }
        if (tool.name == selected)
            m_tree->setCurrentItem(item);
    }
    if (!m_tree->currentItem() && m_tree->topLevelItemCount() > 0)
        m_tree->setCurrentItem(m_tree->topLevelItem(0));
    showTool();
}

void McpToolsDialog::showTool()
{
    const McpTool *tool = current();
    m_call->setEnabled(tool && !m_calling);
    if (!tool) {
        m_details->setPlainText(u"No tools available."_s);
        m_last->clear();
        return;
    }
    QString text = tool->title.isEmpty() || tool->title == tool->name ? QString() : tool->title + u"\n"_s;
    text += tool->description + u"\n\nInput schema\n"_s + indented(tool->inputSchema);
    const QJsonObject output = QJsonDocument::fromJson(tool->definition).object()["outputSchema"_L1].toObject();
    if (!output.isEmpty())
        text += u"\n\nOutput schema\n"_s + indented(QJsonDocument(output).toJson());
    if (m_details->toPlainText() != text)
        m_details->setPlainText(text);
    const auto last = m_manager->lastCall(McpManager::toolId(m_server, tool->name));
    m_last->setText(m_remote || !last.when.isValid() ? QString()
                    : u"Last call %1: %2 (%3 ms)"_s.arg(last.when.toLocalTime().toString(u"dd.MM. HH:mm:ss"_s),
                                                        last.ok ? u"successful"_s : last.error).arg(last.milliseconds));
    m_last->setVisible(!m_last->text().isEmpty());
}

void McpToolsDialog::call()
{
    const McpTool *tool = current();
    if (!tool || m_calling)
        return;
    const QByteArray arguments = m_arguments->toPlainText().trimmed().toUtf8();
    if (const QString error = mcppolicy::checkArguments(tool->inputSchema, arguments); !error.isEmpty()) {
        QMessageBox::warning(this, u"Test call"_s, error.toHtmlEscaped());
        return;
    }
    const QString name = tool->name;
    const QString where = m_remote ? m_bridge->peerName() : u"this computer"_s;
    if (QMessageBox::question(this, u"Test call"_s,
                              u"Really run %1 on %2 now? The tool may change data."_s.arg(name, where).toHtmlEscaped())
        != QMessageBox::Yes)
        return;
    if (m_remote && !m_bridge)
        return;
    m_calling = true;
    m_call->setEnabled(false);
    m_details->setPlainText(u"Running …"_s);
    // A late answer must not reach a closed dialog.
    const QPointer<McpToolsDialog> self(this);
    const auto done = [self](const McpReply &reply) {
        if (!self)
            return;
        self->m_calling = false;
        self->showTool();
        self->m_details->setPlainText(reply.ok ? readable(reply.result) : u"Error: "_s + reply.message);
    };
    if (m_remote)
        m_bridge->callRemote(m_server, name, arguments, done);
    else
        m_manager->call(nullptr, m_server, name, arguments, done);
}

// ---------------------------------------------------------------- import

McpImportDialog::McpImportDialog(const QStringList &existing, QWidget *parent) : QDialog(parent), m_existing(existing)
{
    QVBoxLayout *layout = dialogLayout(this, u"Import MCP servers"_s, 540);
    layout->addWidget(hintLabel(u"Paste the MCP configuration of another program or open its file. "
                                u"Imported servers stay off until you enable them."_s));
    m_json = textBox({}, 9, u"{ \"mcpServers\": { … } }"_s);
    m_json->setObjectName(u"importJson"_s);
    layout->addWidget(m_json);
    m_preview = hintLabel({});
    layout->addWidget(m_preview);
    layout->addStretch();
    auto *buttons = new QHBoxLayout;
    QPushButton *open = theme::button(u"Open file…"_s, "secondary", "folder");
    QPushButton *cancel = theme::button(u"Cancel"_s, "secondary");
    m_import = theme::button(u"Import"_s, "primary");
    m_import->setObjectName(u"importAccept"_s);
    buttons->addWidget(open);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(m_import);
    layout->addLayout(buttons);
    connect(open, &QPushButton::clicked, this, [this] {
        QFile file(QFileDialog::getOpenFileName(this, u"MCP configuration"_s, {}, u"JSON (*.json);;All files (*)"_s));
        if (!file.fileName().isEmpty() && file.open(QIODevice::ReadOnly))
            m_json->setPlainText(QString::fromUtf8(file.read(1024 * 1024)));
    });
    connect(m_json, &QPlainTextEdit::textChanged, this, &McpImportDialog::preview);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_import, &QPushButton::clicked, this, &QDialog::accept);
    preview();
}

void McpImportDialog::preview()
{
    m_new.clear();
    QStringList lines;
    QString error;
    if (const QByteArray json = m_json->toPlainText().trimmed().toUtf8(); !json.isEmpty()) {
        const auto servers = mcpconfig::import(json, &error);
        for (const McpServerConfig &server : servers) {
            const QString problem = server.validate();
            const bool conflict = m_existing.contains(server.id);
            const QString what = server.transport == McpServerConfig::Transport::Http
                                     ? server.url : (QStringList(server.command) + server.args).join(u' ');
            lines.append(u"%1: %2\n      %3"_s.arg(server.id, conflict ? u"already exists, is skipped"_s
                                                              : problem.isEmpty() ? u"new"_s : problem,
                                                   what.left(160)));
            if (!conflict && problem.isEmpty())
                m_new.append(server);
        }
    }
    m_preview->setText(error.isEmpty() ? lines.join(u'\n') : error);
    theme::setColor(m_preview, error.isEmpty() ? theme::Text : theme::Red);
    m_import->setEnabled(!m_new.isEmpty());
    growToContent(this);
}

// ---------------------------------------------------------------- agent

McpAgentDialog::McpAgentDialog(AppContext *context, QWidget *parent) : QDialog(parent), m_context(context)
{
    QVBoxLayout *layout = dialogLayout(this, u"Connect agent to MCP"_s, 560);
    m_agent = new QComboBox;
    m_agent->setObjectName(u"mcpAgent"_s);
    m_agent->addItems({u"Pi"_s, u"Oh My Pi"_s});
    layout->addWidget(m_agent);
    m_path = hintLabel({});
    layout->addWidget(m_path);
    m_preview = new QPlainTextEdit;
    m_preview->setReadOnly(true);
    m_preview->setTabChangesFocus(true);
    m_preview->setMinimumHeight(220);
    layout->addWidget(m_preview, 1);
    auto *row = new QHBoxLayout;
    QPushButton *copy = theme::button(u"Copy entry"_s, "secondary", "copy");
    copy->setObjectName(u"mcpCopyEntry"_s);
    m_write = theme::button(u"Write file"_s, "secondary", "file");
    QPushButton *token = theme::button(u"Copy token for PowerShell"_s, "primary", "key");
    token->setObjectName(u"mcpCopyToken"_s);
    row->addWidget(copy);
    row->addWidget(m_write);
    row->addStretch();
    row->addWidget(token);
    layout->addLayout(row);
    m_status = hintLabel(u"The token is not part of the file. Run the copied command once in PowerShell, it also applies to "
                         u"later terminals, and then restart the agent."_s);
    layout->addWidget(m_status);
    connect(m_agent, &QComboBox::currentIndexChanged, this, &McpAgentDialog::refresh);
    connect(copy, &QPushButton::clicked, this, [this, copy] {
        theme::copyWithFeedback(copy, agentconfig::mcpEntry(agentconfig::Agent(m_agent->currentIndex()), m_context->gateway.url()));
    });
    connect(m_write, &QPushButton::clicked, this, &McpAgentDialog::write);
    connect(token, &QPushButton::clicked, this, [this, token] {
        theme::copySecretWithFeedback(token, agentconfig::powerShellTokenCommand(m_context->gateway.token(), true,
                                                                                 agentconfig::McpTokenVariable));
    });
    refresh();
}

void McpAgentDialog::refresh()
{
    const auto agent = agentconfig::Agent(m_agent->currentIndex());
    const QString path = agentconfig::mcpConfigPath(agent);
    QFile file(path);
    const bool exists = file.exists();
    QByteArray before;
    QString error;
    if (exists && !file.open(QIODevice::ReadOnly))
        error = u"The existing file cannot be read."_s;
    else if (exists)
        before = file.readAll();
    m_merged.clear();
    if (error.isEmpty())
        m_merged = agentconfig::mergeMcpConfig(before, agent, m_context->gateway.url(), &error);
    // The file may contain secrets of other servers, so only the part that changes is shown.
    m_preview->setPlainText(agentconfig::mcpEntry(agent, m_context->gateway.url()));
    m_path->setText(u"%1\n%2"_s.arg(QDir::toNativeSeparators(path),
                                    !error.isEmpty() ? error
                                    : exists ? u"Only the entry below is added or replaced. The previous file is kept as a backup."_s
                                             : u"The file does not exist yet and is created with this entry."_s));
    m_write->setEnabled(!m_merged.isEmpty());
}

void McpAgentDialog::write()
{
    refresh(); // the file may have changed in the meantime
    if (m_merged.isEmpty())
        return;
    const QString path = agentconfig::mcpConfigPath(agentconfig::Agent(m_agent->currentIndex()));
    if (QMessageBox::question(this, u"Write file"_s,
                              u"Add the entry shown to %1?"_s.arg(QDir::toNativeSeparators(path)).toHtmlEscaped())
        != QMessageBox::Yes)
        return;
    QString backup, error;
    const bool ok = agentconfig::writeWithBackup(path, m_merged, &backup, &error);
    m_status->setText(!ok ? error
                      : backup.isEmpty() ? u"Written. Now copy the token and restart the agent."_s
                                         : u"Written. The previous version is in %1."_s.arg(QDir::toNativeSeparators(backup)));
    theme::setColor(m_status, ok ? theme::Green : theme::Red);
}

// ---------------------------------------------------------------- confirmation

McpConfirmDialog::McpConfirmDialog(McpManager *manager, const McpManager::Confirmation &request, QWidget *parent)
    : QDialog(parent), m_manager(manager), m_id(request.id)
{
    setAttribute(Qt::WA_DeleteOnClose);
    QVBoxLayout *layout = dialogLayout(this, u"Allow tool call?"_s, 460);
    QLabel *text = label(u"%1 wants to run the tool %2 of the server %3 on this computer."_s
                             .arg(request.peer, request.tool, request.server));
    text->setWordWrap(true);
    layout->addWidget(text);
    auto *arguments = new QPlainTextEdit(indented(request.arguments));
    arguments->setReadOnly(true);
    arguments->setTabChangesFocus(true);
    layout->addWidget(arguments, 1);
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    QPushButton *allow = theme::button(u"Allow once"_s, "secondary");
    allow->setObjectName(u"confirmAllow"_s);
    QPushButton *deny = theme::button(u"Deny"_s, "primary");
    deny->setDefault(true); // Enter must not approve anything by accident
    buttons->addWidget(allow);
    buttons->addWidget(deny);
    layout->addLayout(buttons);
    deny->setFocus();
    connect(allow, &QPushButton::clicked, this, &QDialog::accept);
    connect(deny, &QPushButton::clicked, this, &QDialog::reject);
    connect(manager, &McpManager::confirmationClosed, this, [this](quint64 id) {
        if (id == m_id && !m_closed) {
            m_closed = true; // expired or withdrawn
            reject();
        }
    });
}

void McpConfirmDialog::done(int result)
{
    if (!std::exchange(m_closed, true))
        m_manager->answerConfirmation(m_id, result == Accepted);
    QDialog::done(result);
}
