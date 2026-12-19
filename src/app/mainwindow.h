#pragma once

#include "appcontext.h"

#include <QMainWindow>

class ClientPage;
class HostPage;
class ModePage;
class QPushButton;
class QStackedWidget;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(const QString &signalingOverride = {});
    ~MainWindow() override;

    void showHost();
    void showClient(const QString &invitation = {});
    void showLast();                 // mode of the last launch, including a remembered connection
    AppContext *context() { return &m_context; }

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void openSettings();
    void rememberMode(bool client);
    void refreshModes();
    void watchOffers(ModePage *page, TransferManager *transfers);

    AppContext m_context;
    QPushButton *m_hostButton;
    QPushButton *m_clientButton;
    QStackedWidget *m_stack;
    HostPage *m_host;
    ClientPage *m_client;
};
