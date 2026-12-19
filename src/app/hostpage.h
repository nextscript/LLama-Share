#pragma once

#include "hostsession.h"
#include "modepage.h"
#include "tunnel.h"

class GuestRow;
class InvitationRow;
class SignalingServer;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
namespace theme { class Badge; }

class HostPage : public ModePage
{
    Q_OBJECT
public:
    explicit HostPage(AppContext *context, QWidget *parent = nullptr);
    ~HostPage() override;

    HostSession *session() { return &m_session; }
    bool isBusy() const;
    void testServer();

Q_SIGNALS:
    void busyChanged();

private:
    void toggleShare();
    void startShare();
    void startTunnel();
    void stopTunnel();
    void useTunnel();
    void applySettings();
    void applyLimits(HostConfig *config) const;
    void ensureLocalSignaling(const QUrl &url);
    void refresh();
    void refreshInternet();
    void refreshGuests();
    void showNotice(const QString &text);

    LlamaServer m_probe;
    HostSession m_session;
    Tunnel m_tunnel;
    QString m_localSignalingHost;
    SignalingServer *m_localSignaling = nullptr; // only for ws:// on this computer
    QList<LlamaModel> m_models;
    int m_slots = 0;                             // of llama-server, 0 = unknown
    bool m_testing = false;
    bool m_preparing = false;

    QLineEdit *m_server;
    QPushButton *m_test;
    QComboBox *m_model;
    QLabel *m_status;
    QPushButton *m_toggle;
    QLabel *m_tunnelStatus;
    QWidget *m_tunnelRow;
    QLineEdit *m_tunnelUrl;
    QPushButton *m_internet;
    QPushButton *m_stopInternet;
    QLabel *m_internetHint;
    QLabel *m_guestCount;
    QPushButton *m_invite;
    QVBoxLayout *m_guestList;
    QHash<QString, GuestRow *> m_guestRows;
    QVBoxLayout *m_invitationList;
    QHash<QByteArray, InvitationRow *> m_invitationRows;
    QLabel *m_guestHint;
    QPushButton *m_mcpSummary;
    QPushButton *m_filesSummary;
    QLabel *m_notice;
};
