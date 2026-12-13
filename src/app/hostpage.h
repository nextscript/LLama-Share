#pragma once

#include "appsettings.h"
#include "hostsession.h"
#include "tunnel.h"

#include <QWidget>

class SignalingServer;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
namespace theme { class PageHeader; }

class HostPage : public QWidget
{
    Q_OBJECT
public:
    explicit HostPage(AppSettings *settings, QWidget *parent = nullptr);

    HostSession *session() { return &m_session; }
    bool isBusy() const;
    void testServer();

Q_SIGNALS:
    void settingsRequested();
    void switchRequested();

private:
    void toggleShare();
    void startShare();
    void toggleInternet();
    void useTunnel();
    void ensureLocalSignaling(const QUrl &url);
    void refresh();
    void showNotice(const QString &text);

    AppSettings *m_settings;
    LlamaServer m_probe;
    HostSession m_session;
    Tunnel m_tunnel;
    QString m_localSignalingHost;
    SignalingServer *m_localSignaling = nullptr; // only for ws:// on this computer
    QList<LlamaModel> m_models;
    QDateTime m_inviteExpires;
    bool m_testing = false;
    bool m_preparing = false;

    theme::PageHeader *m_header;
    QLineEdit *m_server;
    QPushButton *m_test;
    QComboBox *m_model;
    QPushButton *m_internet;
    QLabel *m_internetHint;
    QPushButton *m_invite;
    QLabel *m_inviteHint;
    QWidget *m_guestRow;
    QLabel *m_guestName;
    QLabel *m_guestPath;
    QLabel *m_noGuest;
    QPushButton *m_disconnect;
    QLabel *m_active;
    QLabel *m_waiting;
    QLabel *m_notice;
    QPushButton *m_toggle;
};
