#include "clientpage.h"

#include "agentconfig.h"
#include "filespage.h"
#include "mcppage.h"
#include "mcppeerbridge.h"
#include "theme.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QLineEdit>
#include <QSpinBox>

using namespace Qt::StringLiterals;
using theme::label;

ClientPage::ClientPage(AppContext *context, QWidget *parent) : ModePage(context, u"Connection"_s, "link", parent)
{
    m_session.setMcpManager(&context->mcp);
    addPages(new McpPage(context, true), new FilesPage(context, m_session.transfers()));
    QVBoxLayout *layout = mainLayout();

    QVBoxLayout *linkCard = theme::addCard(layout);
    theme::cardHeader(linkCard, "link", u"Connect to host"_s)->addStretch();
    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    m_link = new QLineEdit;
    m_link->setObjectName(u"link"_s);
    m_link->setAccessibleName(u"Invitation link"_s);
    m_link->setPlaceholderText(u"llamashare://…"_s);
    m_connect = theme::button(u"Connect"_s, "primary");
    m_connect->setObjectName(u"connect"_s);
    row->addWidget(m_link, 1);
    row->addWidget(m_connect);
    linkCard->addLayout(row);
    row = new QHBoxLayout;
    row->setSpacing(8);
    m_status = label(QString());
    m_status->setObjectName(u"status"_s);
    m_status->setWordWrap(true);
    m_again = theme::button(u"Reconnect now"_s, "secondary", "refresh");
    m_again->setObjectName(u"again"_s);
    m_disconnect = theme::button(u"Disconnect"_s, "secondary", "unlink");
    m_disconnect->setObjectName(u"disconnect"_s);
    theme::setButtonIcon(m_disconnect, "unlink", theme::Red);
    row->addWidget(m_status, 1);
    row->addWidget(m_again);
    row->addWidget(m_disconnect);
    linkCard->addLayout(row);
    linkCard->addWidget(theme::line());
    row = new QHBoxLayout;
    row->setSpacing(9);
    row->addWidget(theme::iconLabel("chip", 20));
    m_model = new theme::ElideLabel;
    m_path = new theme::Badge;
    row->addWidget(m_model, 1);
    row->addWidget(m_path);
    linkCard->addLayout(row);
    m_autoReconnect = new QCheckBox(u"Reconnect automatically"_s);
    m_autoReconnect->setObjectName(u"autoReconnect"_s);
    m_remember = new QCheckBox(u"Remember this connection after closing the app"_s);
    m_remember->setObjectName(u"remember"_s);
    if (!AppSettings::canStoreSecrets()) {
        m_remember->setEnabled(false);
        m_remember->setToolTip(u"There is no protected storage for this on this system"_s);
    }
    linkCard->addWidget(m_autoReconnect);
    linkCard->addWidget(m_remember);

    QVBoxLayout *apiCard = theme::addCard(layout);
    theme::cardHeader(apiCard, "database", u"Local API for your agent"_s)->addStretch();
    row = new QHBoxLayout;
    row->setSpacing(8);
    m_api = new QLineEdit;
    m_api->setObjectName(u"api"_s);
    m_api->setAccessibleName(u"Local API address"_s);
    m_api->setReadOnly(true);
    m_api->setPlaceholderText(u"Available after connecting"_s);
    m_copyApi = theme::iconButton("copy", u"Copy address"_s);
    row->addWidget(m_api, 1);
    row->addWidget(m_copyApi);
    apiCard->addLayout(row);
    m_portRow = new QWidget;
    auto *portLayout = new QHBoxLayout(m_portRow);
    portLayout->setContentsMargins(0, 0, 0, 0);
    m_portText = label(QString());
    m_portText->setWordWrap(true);
    theme::setColor(m_portText, theme::Amber);
    m_port = new QSpinBox;
    m_port->setObjectName(u"port"_s);
    m_port->setAccessibleName(u"Different port"_s);
    m_port->setRange(1, 65535);
    m_port->setMinimumWidth(90);
    portLayout->addWidget(m_portText, 1);
    portLayout->addWidget(m_port);
    apiCard->addWidget(m_portRow);
    m_portRow->hide();

    auto *segment = new QFrame;
    segment->setObjectName(u"segment"_s);
    auto *tabs = new QHBoxLayout(segment);
    tabs->setContentsMargins(2, 2, 2, 2);
    tabs->setSpacing(2);
    m_tabPi = theme::button(u"Pi"_s, "tab");
    m_tabOmp = theme::button(u"Oh My Pi"_s, "tab");
    m_tabOmp->setObjectName(u"tabOmp"_s);
    auto *group = new QButtonGroup(this);
    for (QPushButton *tab : {m_tabPi, m_tabOmp}) {
        tab->setCheckable(true);
        group->addButton(tab);
        tabs->addWidget(tab, 1);
    }
    m_tabPi->setChecked(true);
    apiCard->addWidget(segment);
    row = new QHBoxLayout;
    row->setSpacing(8);
    m_copyConfig = theme::button(u"Copy configuration"_s, "primary", "file");
    m_copyConfig->setObjectName(u"copyConfig"_s);
    m_copyToken = theme::button(u"Copy token"_s, "secondary", "key");
    m_copyToken->setObjectName(u"copyToken"_s);
    m_copyToken->setToolTip(u"Copies a PowerShell command that sets the token"_s);
    row->addWidget(m_copyConfig, 1);
    row->addWidget(m_copyToken, 1);
    apiCard->addLayout(row);
    m_agentHint = label(QString(), "muted");
    m_agentHint->setWordWrap(true);
    apiCard->addWidget(m_agentHint);

    m_notice = label(QString());
    m_notice->setObjectName(u"notice"_s);
    m_notice->setWordWrap(true);
    m_notice->hide();
    layout->addWidget(m_notice);
    layout->addStretch();

    m_countdown.setInterval(1000);
    connect(&m_countdown, &QTimer::timeout, this, &ClientPage::refresh);
    connect(m_connect, &QPushButton::clicked, this, &ClientPage::connectToHost);
    connect(m_link, &QLineEdit::returnPressed, this, &ClientPage::connectToHost);
    connect(m_link, &QLineEdit::textChanged, this, &ClientPage::refresh);
    connect(m_again, &QPushButton::clicked, this, &ClientPage::connectAgain);
    connect(m_disconnect, &QPushButton::clicked, this, &ClientPage::disconnectFromHost);
    connect(m_autoReconnect, &QCheckBox::clicked, this, [this](bool on) {
        m_context->settings.autoReconnect = on;
        m_context->settings.save();
        if (on || m_session.state() != ClientSession::State::Reconnecting)
            m_session.setAutoReconnect(on);
        else
            disconnectFromHost();
    });
    connect(m_remember, &QCheckBox::clicked, this, [this](bool on) {
        m_context->settings.rememberConnection = on;
        saveAccess();
    });
    connect(m_copyApi, &QPushButton::clicked, this, [this] { theme::copyWithFeedback(m_copyApi, m_session.apiUrl()); });
    connect(m_copyConfig, &QPushButton::clicked, this, &ClientPage::copyConfig);
    connect(m_copyToken, &QPushButton::clicked, this, [this] {
        theme::copySecretWithFeedback(m_copyToken, agentconfig::powerShellTokenCommand(m_session.token(), m_session.hasFixedToken()));
    });
    connect(group, &QButtonGroup::buttonToggled, this, &ClientPage::refresh);
    connect(&m_session, &ClientSession::changed, this, [this] {
        if (m_session.state() == ClientSession::State::Connected && !m_context->settings.wasConnected) {
            m_context->settings.wasConnected = true;
            m_context->settings.save();
        }
        refresh();
    });
    connect(&m_session, &ClientSession::accessChanged, this, &ClientPage::saveAccess);
    connect(m_session.transfers(), &TransferManager::changed, this, &ClientPage::refresh);
    connect(&context->mcp, &McpManager::changed, this, &ClientPage::refresh);
    connect(context, &AppContext::changed, this, &ClientPage::applySettings);
    connect(&m_session, &ClientSession::portConflict, this, [this](quint16 port) {
        m_portText->setText(m_session.reason() + u" Different port:"_s);
        m_port->setValue(port < 65535 ? port + 1 : 8787);
        m_portRow->show();
        m_port->setFocus();
        m_port->selectAll();
        refresh();
    });
    applySettings();
}

ClientPage::~ClientPage()
{
    // The session is destroyed before the widgets and would otherwise still report changes.
    m_session.disconnect(this);
    m_session.transfers()->disconnect(this);
    m_context->mcp.disconnect(this);
}

bool ClientPage::isBusy() const
{
    using State = ClientSession::State;
    const State state = m_session.state();
    return state == State::Connecting || state == State::Connected || state == State::Reconnecting;
}

void ClientPage::setInvitation(const QString &link)
{
    if (!isBusy())
        m_link->setText(link);
}

void ClientPage::applySettings()
{
    m_context->configure(m_session.transfers());
    if (McpPeerBridge *bridge = m_session.mcpBridge())
        bridge->setAllowAllShared(m_context->settings.mcpShareWithHost);
    m_autoReconnect->setChecked(m_context->settings.autoReconnect);
    m_remember->setChecked(m_context->settings.rememberConnection);
    refresh();
}

ClientConfig ClientPage::makeConfig()
{
    AppSettings &settings = m_context->settings;
    ClientConfig config;
    config.ice = settings.iceConfig(&m_error);
    if (m_error.isEmpty() && !m_portRow->isHidden()) {
        settings.clientPort = m_port->value();
        settings.save();
        m_portRow->hide();
    }
    config.guestName = settings.guestName;
    config.port = quint16(settings.clientPort);
    config.reconnect.enabled = settings.autoReconnect;
    config.reconnect.maxDelayMs = settings.reconnectMaxSeconds * 1000;
    config.reconnect.fastAttempts = settings.reconnectAttempts;
    config.shareFiles = settings.filesEnabled;
    return config;
}

void ClientPage::connectToHost()
{
    if (isBusy() || m_link->text().trimmed().isEmpty())
        return;
    ClientConfig config = makeConfig();
    if (!m_error.isEmpty()) {
        refresh();
        return;
    }
    config.invitation = m_link->text();
    m_link->setCursorPosition(0); // show the start of the link
    m_session.start(config);
}

void ClientPage::connectAgain()
{
    if (m_session.state() == ClientSession::State::Reconnecting) {
        m_session.reconnectNow();
        return;
    }
    if (isBusy())
        return;
    const SavedAccess access = m_session.canReconnect() ? m_session.access()
                                                        : SavedAccess::fromJson(m_context->settings.savedAccess.toUtf8());
    const ClientConfig config = makeConfig();
    if (m_error.isEmpty())
        m_session.resume(config, access);
    else
        refresh();
}

void ClientPage::resumeSaved()
{
    const AppSettings &settings = m_context->settings;
    if (settings.rememberConnection && settings.autoReconnect && settings.wasConnected && !settings.savedAccess.isEmpty())
        connectAgain();
}

void ClientPage::disconnectFromHost()
{
    m_session.stop();
    // Deliberate: the app must not reconnect on its own at the next start.
    m_context->settings.wasConnected = false;
    m_context->settings.save();
    refresh();
}

void ClientPage::saveAccess()
{
    AppSettings &settings = m_context->settings;
    if (!settings.rememberConnection)
        settings.savedAccess.clear();
    else if (m_session.canReconnect())
        settings.savedAccess = QString::fromUtf8(m_session.access().toJson());
    else if (m_session.state() != ClientSession::State::Idle)
        settings.savedAccess.clear(); // withdrawn or expired
    settings.save();
    refresh();
}

void ClientPage::copyConfig()
{
    const agentconfig::Provider provider{m_session.apiUrl(), m_session.model(),
                                         m_session.contextTokens(), m_session.maxOutputTokens()};
    theme::copyWithFeedback(m_copyConfig, m_tabPi->isChecked() ? agentconfig::pi(provider)
                                                               : agentconfig::ohMyPi(provider));
}

void ClientPage::refresh()
{
    using State = ClientSession::State;
    const State state = m_session.state();
    const bool connected = state == State::Connected;
    const bool reconnecting = state == State::Reconnecting;
    const bool busy = isBusy();

    const auto status = [this](const QString &text, const char *color) {
        m_status->setText(u"●  "_s + text);
        theme::setColor(m_status, color);
    };
    switch (state) {
    case State::Idle: status(u"Not connected"_s, theme::Muted); break;
    case State::Connecting:
        status(m_session.reason().isEmpty() ? u"Connecting …"_s : u"Host not reachable yet, trying again …"_s, theme::Amber);
        break;
    case State::Connected: status(u"Connected"_s, theme::Green); break;
    case State::Reconnecting: {
        const int seconds = m_session.secondsToNextAttempt();
        status(seconds < 0 ? u"Reconnecting, attempt %1 …"_s.arg(m_session.reconnectAttempt())
                           : u"Attempt %1 in %2 s"_s.arg(m_session.reconnectAttempt()).arg(seconds), theme::Amber);
        break;
    }
    case State::Disconnected: status(u"Disconnected"_s, theme::Muted); break;
    case State::InvalidInvitation: status(u"Invalid invitation"_s, theme::Red); break;
    }
    if (reconnecting && !m_countdown.isActive())
        m_countdown.start();
    else if (!reconnecting)
        m_countdown.stop();

    m_link->setEnabled(!busy);
    m_connect->setEnabled(!busy && !m_link->text().trimmed().isEmpty());
    m_disconnect->setVisible(busy);
    const bool saved = m_session.canReconnect() || !m_context->settings.savedAccess.isEmpty();
    m_again->setVisible(reconnecting || (!busy && saved));
    m_again->setEnabled(!reconnecting || m_session.secondsToNextAttempt() >= 0);
    m_again->setText(reconnecting ? u"  Now"_s : u"  Connect again"_s);

    const bool known = connected || (reconnecting && !m_session.model().isEmpty());
    m_model->setFullText(known ? m_session.model() : u"No model"_s);
    theme::setColor(m_model, connected ? theme::Text : theme::Muted);
    const bool relay = m_session.path() == PeerLink::Path::Relay;
    m_path->setVisible(connected && m_session.path() != PeerLink::Path::Unknown);
    m_path->set(relay ? u"TURN"_s : u"Direct"_s, relay ? theme::Amber : theme::Accent, relay ? "relay" : "wifi");
    m_filesPage->setRelay(relay);

    m_api->setText(m_session.apiUrl());
    m_api->setCursorPosition(0);
    const bool api = !m_session.apiUrl().isEmpty();
    m_copyApi->setEnabled(api);
    const bool pi = m_tabPi->isChecked();
    m_copyConfig->setEnabled(connected);
    m_copyToken->setEnabled(api && !m_session.token().isEmpty());
    const QString where = u"Paste the entry under providers in %1. "_s.arg(pi ? u"~/.pi/agent/models.json"_s : u"~/.omp/agent/models.yml"_s);
    m_agentHint->setText(where + (m_session.hasFixedToken()
                                      ? u"The host uses a fixed API key: run the command just once in PowerShell, it also applies to later connections."_s
                                      : u"The token belongs in the terminal in which the agent is started. It stays valid when reconnecting."_s));

    const QString reason = !m_error.isEmpty() && !busy ? m_error
                           : busy && !reconnecting     ? QString()
                                                       : m_session.reason();
    m_notice->setText(reason);
    m_notice->setVisible(!reason.isEmpty() && m_portRow->isHidden()); // a port conflict has its own row
    theme::setColor(m_notice, state == State::InvalidInvitation || !m_error.isEmpty() ? theme::Red : theme::Amber);
    refreshTabs(m_session.transfers());
    setFooter(connected      ? u"Inference runs on the host"_s
              : reconnecting ? u"Requests are answered again once the connection is back"_s
                             : u"Not connected"_s);
    Q_EMIT busyChanged();
}
