#include "clientpage.h"

#include "agentconfig.h"
#include "theme.h"

#include <QButtonGroup>
#include <QLineEdit>
#include <QSpinBox>

using theme::label;

ClientPage::ClientPage(AppSettings *settings, QWidget *parent) : QWidget(parent), m_settings(settings)
{
    setObjectName(QStringLiteral("page"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 14, 18, 18);
    layout->setSpacing(13);

    m_header = new theme::PageHeader(QStringLiteral("Connect to host"), QStringLiteral("Switch to host"));
    connect(m_header, &theme::PageHeader::settingsRequested, this, &ClientPage::settingsRequested);
    connect(m_header, &theme::PageHeader::switchRequested, this, &ClientPage::switchRequested);
    layout->addWidget(m_header);

    QVBoxLayout *linkCard = theme::addCard(layout);
    linkCard->addWidget(label(QStringLiteral("Invitation link")));
    auto *linkRow = new QHBoxLayout;
    linkRow->setSpacing(10);
    m_link = new QLineEdit;
    m_link->setObjectName(QStringLiteral("link"));
    m_link->setAccessibleName(QStringLiteral("Invitation link"));
    m_link->setPlaceholderText(QStringLiteral("llamashare://…"));
    m_connect = theme::button(QStringLiteral("Connect"), "secondary");
    m_connect->setObjectName(QStringLiteral("connect"));
    linkRow->addWidget(m_link, 1);
    linkRow->addWidget(m_connect);
    linkCard->addLayout(linkRow);
    linkCard->addSpacing(5);
    linkCard->addWidget(theme::line());
    auto *infoRow = new QHBoxLayout;
    infoRow->setSpacing(12);
    auto *boxIcon = new QLabel;
    boxIcon->setPixmap(theme::icon(QStringLiteral("box")).pixmap(22, 22));
    m_model = label(QString());
    m_path = label(QString());
    infoRow->addWidget(boxIcon);
    infoRow->addWidget(m_model, 3);
    infoRow->addWidget(theme::line(true));
    infoRow->addSpacing(12);
    infoRow->addWidget(m_path, 2);
    linkCard->addLayout(infoRow);

    QVBoxLayout *apiCard = theme::addCard(layout);
    apiCard->addWidget(theme::heading(QStringLiteral("Local API for your agent")));
    auto *apiRow = new QHBoxLayout;
    apiRow->setSpacing(10);
    m_api = new QLineEdit;
    m_api->setObjectName(QStringLiteral("api"));
    m_api->setAccessibleName(QStringLiteral("Local API address"));
    m_api->setReadOnly(true);
    m_api->setPlaceholderText(QStringLiteral("Available after connecting"));
    m_copyApi = theme::button(QStringLiteral("Copy"), "secondary", "copy");
    apiRow->addWidget(m_api, 1);
    apiRow->addWidget(m_copyApi);
    apiCard->addLayout(apiRow);
    m_portRow = new QWidget;
    auto *portLayout = new QHBoxLayout(m_portRow);
    portLayout->setContentsMargins(0, 0, 0, 0);
    m_portText = label(QString());
    theme::setColor(m_portText, theme::Amber);
    m_port = new QSpinBox;
    m_port->setObjectName(QStringLiteral("port"));
    m_port->setAccessibleName(QStringLiteral("Different port"));
    m_port->setRange(1, 65535);
    portLayout->addWidget(m_portText, 1);
    portLayout->addWidget(m_port);
    apiCard->addWidget(m_portRow);
    m_portRow->hide();

    QVBoxLayout *agentCard = theme::addCard(layout);
    agentCard->addWidget(theme::heading(QStringLiteral("Set up agent")));
    auto *segment = new QFrame;
    segment->setObjectName(QStringLiteral("segment"));
    auto *tabs = new QHBoxLayout(segment);
    tabs->setContentsMargins(1, 1, 1, 1);
    tabs->setSpacing(0);
    m_tabPi = theme::button(QStringLiteral("Pi"), "tab");
    m_tabOmp = theme::button(QStringLiteral("Oh My Pi"), "tab");
    m_tabOmp->setObjectName(QStringLiteral("tabOmp"));
    auto *group = new QButtonGroup(this);
    for (QPushButton *tab : {m_tabPi, m_tabOmp}) {
        tab->setCheckable(true);
        group->addButton(tab);
        tabs->addWidget(tab, 1);
    }
    m_tabPi->setChecked(true);
    agentCard->addWidget(segment);
    agentCard->addSpacing(2);
    m_copyConfig = theme::button(QString(), "primary", "file");
    m_copyConfig->setObjectName(QStringLiteral("copyConfig"));
    agentCard->addWidget(m_copyConfig);
    m_copyToken = theme::button(QStringLiteral("Copy token for PowerShell"), "secondary", "key");
    m_copyToken->setObjectName(QStringLiteral("copyToken"));
    agentCard->addWidget(m_copyToken);
    m_agentHint = label(QString(), "muted");
    m_agentHint->setWordWrap(true);
    agentCard->addWidget(m_agentHint);

    m_notice = label(QString());
    m_notice->setObjectName(QStringLiteral("notice"));
    m_notice->setWordWrap(true);
    m_notice->hide();
    layout->addWidget(m_notice);
    layout->addStretch();
    m_disconnect = theme::button(QStringLiteral("Disconnect"), "outline", "unlink");
    m_disconnect->setObjectName(QStringLiteral("disconnect"));
    layout->addWidget(m_disconnect);

    connect(m_connect, &QPushButton::clicked, this, &ClientPage::connectToHost);
    connect(m_link, &QLineEdit::returnPressed, this, &ClientPage::connectToHost);
    connect(m_link, &QLineEdit::textChanged, this, &ClientPage::refresh);
    connect(m_copyApi, &QPushButton::clicked, this,
            [this] { theme::copyWithFeedback(m_copyApi, m_session.apiUrl()); });
    connect(m_copyConfig, &QPushButton::clicked, this, &ClientPage::copyConfig);
    connect(m_copyToken, &QPushButton::clicked, this, [this] {
        theme::copyWithFeedback(m_copyToken, agentconfig::powerShellTokenCommand(m_session.token(), m_session.hasFixedToken()));
    });
    connect(group, &QButtonGroup::buttonToggled, this, &ClientPage::refresh);
    connect(m_disconnect, &QPushButton::clicked, &m_session, &ClientSession::stop);
    connect(&m_session, &ClientSession::changed, this, &ClientPage::refresh);
    connect(&m_session, &ClientSession::portConflict, this, [this](quint16 port) {
        m_portText->setText(m_session.reason() + QStringLiteral(" Different port:"));
        m_port->setValue(port < 65535 ? port + 1 : 8787);
        m_portRow->show();
        m_port->setFocus();
        m_port->selectAll();
        refresh();
    });
    refresh();
}

bool ClientPage::isBusy() const
{
    return m_session.state() == ClientSession::State::Connecting
           || m_session.state() == ClientSession::State::Connected;
}

void ClientPage::setInvitation(const QString &link)
{
    if (!isBusy())
        m_link->setText(link);
}

void ClientPage::connectToHost()
{
    if (isBusy() || m_link->text().trimmed().isEmpty())
        return;
    ClientConfig config;
    config.ice = m_settings->iceConfig(&m_error);
    if (!m_error.isEmpty()) {
        refresh();
        return;
    }
    if (!m_portRow->isHidden()) {
        m_settings->clientPort = m_port->value();
        m_settings->save();
        m_portRow->hide();
    }
    config.invitation = m_link->text();
    config.guestName = m_settings->guestName;
    config.port = quint16(m_settings->clientPort);
    m_link->setCursorPosition(0); // show the start of the link
    m_session.start(config);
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
    const bool busy = isBusy();

    switch (state) {
    case State::Idle: m_header->setStatus(QStringLiteral("Not connected"), theme::Muted); break;
    case State::Connecting: m_header->setStatus(QStringLiteral("Connecting …"), theme::Amber); break;
    case State::Connected: m_header->setStatus(QStringLiteral("Connected"), theme::Green); break;
    case State::Disconnected: m_header->setStatus(QStringLiteral("Disconnected"), theme::Muted); break;
    case State::InvalidInvitation: m_header->setStatus(QStringLiteral("Invalid invitation"), theme::Red); break;
    }
    m_header->setSwitchEnabled(!busy);
    m_link->setEnabled(!busy);
    m_connect->setEnabled(!busy && !m_link->text().trimmed().isEmpty());

    m_model->setText(connected ? m_session.model() : QStringLiteral("No model"));
    theme::setColor(m_model, connected ? theme::Text : theme::Muted);
    const bool relay = m_session.path() == PeerLink::Path::Relay;
    if (!connected)
        m_path->setText(QStringLiteral("No connection"));
    else if (m_session.path() == PeerLink::Path::Unknown)
        m_path->setText(QStringLiteral("Connected"));
    else
        m_path->setText(relay ? QStringLiteral("Via TURN") : QStringLiteral("Direct · WebRTC"));
    theme::setColor(m_path, !connected ? theme::Muted : relay ? theme::Amber : theme::Green);

    m_api->setText(m_session.apiUrl());
    m_copyApi->setEnabled(connected);

    const bool pi = m_tabPi->isChecked();
    theme::setButtonText(m_copyConfig, pi ? QStringLiteral("  Copy Pi configuration")
                                          : QStringLiteral("  Copy Oh My Pi configuration"));
    m_copyConfig->setEnabled(connected);
    m_copyToken->setEnabled(connected);
    m_agentHint->setText(QStringLiteral("Paste the entry under providers in %1. %2")
                             .arg(pi ? QStringLiteral("~/.pi/agent/models.json")
                                     : QStringLiteral("~/.omp/agent/models.yml"),
                                  m_session.hasFixedToken()
                                      ? QStringLiteral("The host uses a fixed API key: run the command just once in "
                                                       "PowerShell, it also applies to later connections.")
                                      : QStringLiteral("The token is only valid for this session and belongs in the "
                                                       "terminal in which the agent is started.")));

    const QString reason = busy ? QString() : !m_error.isEmpty() ? m_error : m_session.reason();
    m_notice->setText(reason);
    m_notice->setVisible(!reason.isEmpty() && m_portRow->isHidden()); // a port conflict has its own row
    const bool severe = state == State::InvalidInvitation || !m_error.isEmpty();
    theme::setColor(m_notice, severe ? theme::Red : theme::Amber);
    m_disconnect->setEnabled(busy);
}
