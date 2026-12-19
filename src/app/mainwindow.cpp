#include "mainwindow.h"

#include "clientpage.h"
#include "hostpage.h"
#include "mcpdialogs.h"
#include "settingsdialog.h"
#include "theme.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QStackedWidget>
#include <QTimer>

using namespace Qt::StringLiterals;

static AppSettings loadSettings(const QString &signalingOverride)
{
    AppSettings settings = AppSettings::load();
    settings.signalingOverride = signalingOverride;
    return settings;
}

MainWindow::MainWindow(const QString &signalingOverride) : m_context(loadSettings(signalingOverride))
{
    setWindowTitle(u"Llama Share"_s);
    setWindowIcon(QIcon(u":/icons/app.png"_s));
    auto *page = new QWidget;
    page->setObjectName(u"page"_s);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 10, 0, 0);
    layout->setSpacing(6);

    auto *segment = new QFrame;
    segment->setObjectName(u"segment"_s);
    segment->setFixedWidth(250);
    auto *row = new QHBoxLayout(segment);
    row->setContentsMargins(2, 2, 2, 2);
    row->setSpacing(2);
    m_hostButton = theme::button(u"Host"_s, "tab", "database");
    m_clientButton = theme::button(u"Client"_s, "tab", "monitor");
    m_hostButton->setObjectName(u"modeHost"_s);
    m_clientButton->setObjectName(u"modeClient"_s);
    auto *group = new QButtonGroup(this);
    for (QPushButton *button : {m_hostButton, m_clientButton}) {
        button->setCheckable(true);
        group->addButton(button);
        row->addWidget(button, 1);
    }
    layout->addWidget(segment, 0, Qt::AlignHCenter);

    m_stack = new QStackedWidget;
    m_stack->addWidget(m_host = new HostPage(&m_context));
    m_stack->addWidget(m_client = new ClientPage(&m_context));
    layout->addWidget(m_stack, 1);
    setCentralWidget(page);
    setMinimumSize(440, 420);
    resize(560, 780);

    connect(m_hostButton, &QPushButton::clicked, this, &MainWindow::showHost);
    connect(m_clientButton, &QPushButton::clicked, this, [this] { showClient(); });
    connect(m_host, &ModePage::settingsRequested, this, &MainWindow::openSettings);
    connect(m_client, &ModePage::settingsRequested, this, &MainWindow::openSettings);
    connect(m_host, &HostPage::busyChanged, this, &MainWindow::refreshModes);
    connect(m_client, &ClientPage::busyChanged, this, &MainWindow::refreshModes);
    connect(&m_context.mcp, &McpManager::confirmationNeeded, this, [this](const McpManager::Confirmation &request) {
        auto *dialog = new McpConfirmDialog(&m_context.mcp, request, this);
        dialog->show(); // the window stays usable
        QApplication::alert(dialog);
    });
    watchOffers(m_host, m_host->session()->transfers());
    watchOffers(m_client, m_client->session()->transfers());
    m_hostButton->setChecked(true);
}

MainWindow::~MainWindow()
{
    // The pages use the context and must go first.
    delete takeCentralWidget();
}

void MainWindow::watchOffers(ModePage *page, TransferManager *transfers)
{
    connect(transfers, &TransferManager::offerReceived, this, [this, page] {
        page->showTab(ModePage::Files);
        QApplication::alert(this);
    });
}

void MainWindow::refreshModes()
{
    // An active connection must not disappear from view.
    const bool host = m_host->isBusy(), client = m_client->isBusy();
    m_hostButton->setEnabled(!client);
    m_clientButton->setEnabled(!host);
    m_hostButton->setToolTip(client ? u"Disconnect from the host first"_s : QString());
    m_clientButton->setToolTip(host ? u"Stop sharing first"_s : QString());
}

void MainWindow::rememberMode(bool client)
{
    (client ? m_clientButton : m_hostButton)->setChecked(true);
    if (m_context.settings.clientMode != client) {
        m_context.settings.clientMode = client;
        m_context.settings.save();
    }
}

void MainWindow::showHost()
{
    m_stack->setCurrentWidget(m_host);
    rememberMode(false);
    m_host->testServer();
}

void MainWindow::showClient(const QString &invitation)
{
    m_stack->setCurrentWidget(m_client);
    rememberMode(true);
    if (!invitation.isEmpty())
        m_client->setInvitation(invitation);
}

void MainWindow::showLast()
{
    if (!m_context.settings.clientMode) {
        showHost();
        return;
    }
    showClient();
    m_client->resumeSaved();
}

void MainWindow::openSettings()
{
    SettingsDialog dialog(m_context.settings, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    AppSettings changed = dialog.settings();
    // These may have changed while the dialog was open.
    const AppSettings &now = m_context.settings;
    changed.savedAccess = now.savedAccess;
    changed.wasConnected = now.wasConnected;
    changed.mcpServers = now.mcpServers;
    changed.mcpSecrets = now.mcpSecrets;
    changed.gatewayToken = now.gatewayToken;
    m_context.update(changed);
    if (m_stack->currentWidget() == m_host)
        m_host->testServer();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (!m_host->isBusy() && !m_client->isBusy()) {
        event->accept();
        return;
    }
    // Let the other side know instead of simply disappearing.
    m_host->session()->stop();
    m_client->session()->stop();
    event->ignore();
    hide();
    QTimer::singleShot(600, qApp, &QCoreApplication::quit);
}
