#include "mainwindow.h"

#include "clientpage.h"
#include "hostpage.h"
#include "settingsdialog.h"
#include "theme.h"

#include <QCloseEvent>
#include <QCoreApplication>
#include <QStackedWidget>
#include <QTimer>

MainWindow::MainWindow(const QString &signalingOverride) : m_settings(AppSettings::load())
{
    m_settings.signalingOverride = signalingOverride;
    setWindowTitle(QStringLiteral("Llama Share"));
    setWindowIcon(QIcon(QStringLiteral(":/icons/app.png")));
    m_stack = new QStackedWidget;
    m_stack->addWidget(createStartPage());
    m_stack->addWidget(m_host = new HostPage(&m_settings));
    m_stack->addWidget(m_client = new ClientPage(&m_settings));
    setCentralWidget(m_stack);
    setMinimumWidth(540);
    resize(560, 760);

    connect(m_host, &HostPage::settingsRequested, this, &MainWindow::openSettings);
    connect(m_client, &ClientPage::settingsRequested, this, &MainWindow::openSettings);
    connect(m_host, &HostPage::switchRequested, this, [this] { showClient(); });
    connect(m_client, &ClientPage::switchRequested, this, &MainWindow::showHost);
}

QWidget *MainWindow::createStartPage()
{
    auto *page = new QWidget;
    page->setObjectName(QStringLiteral("page"));
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(36, 36, 36, 36);
    layout->setSpacing(14);
    layout->addStretch(2);
    layout->addWidget(theme::label(QStringLiteral("Llama Share"), "title"));
    layout->addWidget(theme::label(QStringLiteral("What would you like to do?"), "muted"));
    layout->addSpacing(8);
    QPushButton *host = theme::button(QStringLiteral("Share model"), "choice", "box");
    QPushButton *client = theme::button(QStringLiteral("Connect to host"), "choice", "link");
    connect(host, &QPushButton::clicked, this, &MainWindow::showHost);
    connect(client, &QPushButton::clicked, this, [this] { showClient(); });
    layout->addWidget(host);
    layout->addWidget(client);
    layout->addStretch(3);
    return page;
}

void MainWindow::showHost()
{
    setWindowTitle(QStringLiteral("Llama Share · Host"));
    m_stack->setCurrentWidget(m_host);
    m_host->testServer();
}

void MainWindow::showClient(const QString &invitation)
{
    setWindowTitle(QStringLiteral("Llama Share · Client"));
    m_stack->setCurrentWidget(m_client);
    if (!invitation.isEmpty())
        m_client->setInvitation(invitation);
}

void MainWindow::openSettings()
{
    SettingsDialog dialog(m_settings, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_settings = dialog.settings();
    m_settings.save();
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
    QTimer::singleShot(400, qApp, &QCoreApplication::quit);
}
