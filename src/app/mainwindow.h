#pragma once

#include "appsettings.h"

#include <QMainWindow>

class ClientPage;
class HostPage;
class QStackedWidget;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(const QString &signalingOverride = {});

    void showHost();
    void showClient(const QString &invitation = {});

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    QWidget *createStartPage();
    void openSettings();

    AppSettings m_settings;
    QStackedWidget *m_stack;
    HostPage *m_host;
    ClientPage *m_client;
};
