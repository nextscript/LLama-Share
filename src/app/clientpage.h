#pragma once

#include "clientsession.h"
#include "modepage.h"

#include <QTimer>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
namespace theme { class Badge; class ElideLabel; }

class ClientPage : public ModePage
{
    Q_OBJECT
public:
    explicit ClientPage(AppContext *context, QWidget *parent = nullptr);
    ~ClientPage() override;

    ClientSession *session() { return &m_session; }
    bool isBusy() const;
    void setInvitation(const QString &link); // only fills in the field, does not connect on its own
    void resumeSaved();                      // after an app restart, only if it was connected and remembered

Q_SIGNALS:
    void busyChanged();

private:
    ClientConfig makeConfig();
    void connectToHost();
    void connectAgain();
    void disconnectFromHost();
    void saveAccess();
    void copyConfig();
    void applySettings();
    void refresh();

    ClientSession m_session;
    QString m_error;
    QTimer m_countdown;

    QLineEdit *m_link;
    QPushButton *m_connect;
    QLabel *m_status;
    QPushButton *m_again;
    QPushButton *m_disconnect;
    theme::ElideLabel *m_model;
    theme::Badge *m_path;
    QCheckBox *m_autoReconnect;
    QCheckBox *m_remember;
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
};
