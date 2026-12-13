#pragma once

#include "appsettings.h"
#include "clientsession.h"

#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
namespace theme { class PageHeader; }

class ClientPage : public QWidget
{
    Q_OBJECT
public:
    explicit ClientPage(AppSettings *settings, QWidget *parent = nullptr);

    ClientSession *session() { return &m_session; }
    bool isBusy() const;
    void setInvitation(const QString &link); // only fills in the field, does not connect on its own

Q_SIGNALS:
    void settingsRequested();
    void switchRequested();

private:
    void connectToHost();
    void copyConfig();
    void refresh();

    AppSettings *m_settings;
    ClientSession m_session;
    QString m_error;

    theme::PageHeader *m_header;
    QLineEdit *m_link;
    QPushButton *m_connect;
    QLabel *m_model;
    QLabel *m_path;
    QLineEdit *m_api;
    QPushButton *m_copyApi;
    QWidget *m_portRow;
    QLabel *m_portText;
    QSpinBox *m_port;
    QPushButton *m_tabPi;
    QPushButton *m_tabOmp;
    QPushButton *m_copyConfig;
    QPushButton *m_copyToken;
    QLabel *m_agentHint;
    QLabel *m_notice;
    QPushButton *m_disconnect;
};
