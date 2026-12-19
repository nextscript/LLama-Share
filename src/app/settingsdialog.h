#pragma once

#include "appsettings.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QSpinBox;

class SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SettingsDialog(const AppSettings &settings, QWidget *parent = nullptr);
    AppSettings settings() const;

protected:
    void accept() override; // validates the input

private:
    AppSettings m_initial;
    QLineEdit *m_signalingUrl, *m_hostSecret, *m_apiKey, *m_guestName;
    QLineEdit *m_stunUrl, *m_turnUrl, *m_turnUser, *m_turnPassword;
    QLineEdit *m_folder;
    QSpinBox *m_context, *m_output, *m_queue, *m_inviteMinutes, *m_port;
    QSpinBox *m_guests, *m_parallel, *m_queueTotal, *m_queueMinutes, *m_reserve, *m_credentialHours;
    QSpinBox *m_reconnectMax, *m_reconnectAttempts;
    QSpinBox *m_maxFile, *m_transfers, *m_upload, *m_partialHours, *m_gatewayPort;
    QCheckBox *m_apiKeyForGuests, *m_relayOnly, *m_openLinks, *m_allowReconnect, *m_files, *m_keepPartial;
    QLabel *m_error;
};
