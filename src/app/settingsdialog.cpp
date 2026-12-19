#include "settingsdialog.h"

#include "invitation.h"
#include "theme.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QFormLayout>
#include <QLineEdit>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QUrl>

namespace {

// Register llamashare:// links for the current user account.
#ifdef Q_OS_WIN
constexpr char SchemeKey[] = "HKEY_CURRENT_USER\\Software\\Classes\\llamashare";

QString openCommand()
{
    return QStringLiteral("\"%1\" \"%2\"")
        .arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()), QStringLiteral("%1"));
}

bool schemeRegistered()
{
    const QSettings key(QString::fromLatin1(SchemeKey), QSettings::NativeFormat);
    return key.value(QStringLiteral("shell/open/command/.")).toString() == openCommand();
}

void setSchemeRegistered(bool on)
{
    QSettings key(QString::fromLatin1(SchemeKey), QSettings::NativeFormat);
    if (!on) {
        key.remove(QString());
        return;
    }
    key.setValue(QStringLiteral("."), QStringLiteral("URL:Llama Share"));
    key.setValue(QStringLiteral("URL Protocol"), QString());
    key.setValue(QStringLiteral("shell/open/command/."), openCommand());
}
#else
bool schemeRegistered() { return false; }
void setSchemeRegistered(bool) {}
#endif

QFormLayout *addTab(QTabWidget *tabs, const QString &title)
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    form->setContentsMargins(4, 16, 4, 4);
    form->setHorizontalSpacing(16);
    form->setVerticalSpacing(10);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    tabs->addTab(page, title);
    return form;
}

QLineEdit *edit(const QString &value, bool secret = false)
{
    auto *result = new QLineEdit(value);
    if (secret)
        result->setEchoMode(QLineEdit::Password);
    return result;
}

QSpinBox *spin(int min, int max, int value)
{
    auto *result = new QSpinBox;
    result->setRange(min, max);
    result->setValue(value);
    result->setGroupSeparatorShown(max > 65535);
    return result;
}

void addHint(QFormLayout *form, const QString &text)
{
    QLabel *hint = theme::label(text, "muted");
    hint->setWordWrap(true);
    form->addRow(hint);
}

} // namespace

SettingsDialog::SettingsDialog(const AppSettings &s, QWidget *parent) : QDialog(parent), m_initial(s)
{
    setWindowTitle(QStringLiteral("Settings"));
    setMinimumWidth(520);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 10, 18, 18);
    layout->setSpacing(12);
    auto *tabs = new QTabWidget;
    layout->addWidget(tabs);

    QFormLayout *host = addTab(tabs, QStringLiteral("Host"));
    host->addRow(QStringLiteral("Signaling service"), m_signalingUrl = edit(s.signalingUrl));
    host->addRow(QStringLiteral("Host secret"), m_hostSecret = edit(s.hostSecret, true));
    host->addRow(QStringLiteral("llama.cpp API key"), m_apiKey = edit(s.apiKey, true));
    m_apiKey->setObjectName(QStringLiteral("apiKey"));
    m_apiKeyForGuests = new QCheckBox(QStringLiteral("Also use as a fixed key for guests"));
    m_apiKeyForGuests->setObjectName(QStringLiteral("apiKeyForGuests"));
    m_apiKeyForGuests->setToolTip(QStringLiteral("The guest then learns this key. If unchecked, they get a new token for every connection."));
    m_apiKeyForGuests->setChecked(s.apiKeyForGuests);
    host->addRow(QString(), m_apiKeyForGuests);
    host->addRow(QStringLiteral("Context limit (tokens)"), m_context = spin(0, 10'000'000, s.contextTokens));
    m_context->setSpecialValueText(QStringLiteral("use server value"));
    host->addRow(QStringLiteral("Output limit (tokens)"), m_output = spin(1, 1'000'000, s.maxOutputTokens));
    host->addRow(QStringLiteral("Invitation valid (minutes)"), m_inviteMinutes = spin(1, 1440, s.inviteMinutes));
    addHint(host, QStringLiteral("Signaling on the home network: this computer's IP address, e.g. 192.168.0.200. Otherwise a "
                                 "wss:// address. Only fill in the secret and key if needed."));

    QFormLayout *limits = addTab(tabs, QStringLiteral("Guests"));
    limits->addRow(QStringLiteral("Guests at the same time"), m_guests = spin(1, 64, s.maxGuests));
    m_guests->setObjectName(QStringLiteral("maxGuests"));
    limits->addRow(QStringLiteral("Parallel requests, all guests"), m_parallel = spin(1, 64, s.parallelRequests));
    limits->addRow(QStringLiteral("Queue slots per guest"), m_queue = spin(0, 64, s.maxQueued));
    limits->addRow(QStringLiteral("Queue slots in total"), m_queueTotal = spin(0, 256, s.maxQueuedTotal));
    limits->addRow(QStringLiteral("Longest wait (minutes)"), m_queueMinutes = spin(1, 1440, s.queueMinutes));
    m_allowReconnect = new QCheckBox(QStringLiteral("Guests may reconnect without a new invitation"));
    m_allowReconnect->setChecked(s.allowReconnect);
    limits->addRow(m_allowReconnect);
    limits->addRow(QStringLiteral("Keep slot reserved (seconds)"), m_reserve = spin(0, 86400, s.reserveSeconds));
    limits->addRow(QStringLiteral("Access valid (hours)"), m_credentialHours = spin(1, 720, s.credentialHours));
    addHint(limits, QStringLiteral("Only increase parallel requests if llama-server runs with the same --parallel value. "
                                   "A lower guest limit does not disconnect anyone."));

    QFormLayout *client = addTab(tabs, QStringLiteral("Client"));
    client->addRow(QStringLiteral("Your name shown to the host"), m_guestName = edit(s.guestName));
    m_guestName->setMaxLength(40);
    client->addRow(QStringLiteral("Local API port"), m_port = spin(1, 65535, s.clientPort));
    client->addRow(QStringLiteral("Longest pause when reconnecting (s)"), m_reconnectMax = spin(1, 3600, s.reconnectMaxSeconds));
    client->addRow(QStringLiteral("Fast attempts, then every 5 min"), m_reconnectAttempts = spin(1, 1000, s.reconnectAttempts));
    m_openLinks = new QCheckBox(QStringLiteral("Open llamashare:// links with this app"));
    m_openLinks->setChecked(schemeRegistered());
#ifndef Q_OS_WIN
    m_openLinks->setEnabled(false);
#endif
    client->addRow(m_openLinks);

    QFormLayout *files = addTab(tabs, QStringLiteral("Files && MCP"));
    m_files = new QCheckBox(QStringLiteral("Allow file transfers (each file still has to be accepted)"));
    m_files->setChecked(s.filesEnabled);
    files->addRow(m_files);
    files->addRow(QStringLiteral("Folder for received files"), m_folder = edit(QDir::toNativeSeparators(s.downloadFolder)));
    files->addRow(QStringLiteral("Largest file (GiB)"), m_maxFile = spin(1, 1 << 20, s.maxFileGiB));
    files->addRow(QStringLiteral("Transfers at the same time"), m_transfers = spin(1, 16, s.maxTransfers));
    files->addRow(QStringLiteral("Upload limit (MiB/s)"), m_upload = spin(0, 10000, s.uploadMiBps));
    m_upload->setSpecialValueText(QStringLiteral("unlimited"));
    m_keepPartial = new QCheckBox(QStringLiteral("Keep interrupted files to continue them later"));
    m_keepPartial->setChecked(s.keepPartial);
    files->addRow(m_keepPartial);
    files->addRow(QStringLiteral("Delete them after (hours)"), m_partialHours = spin(1, 720, s.partialHours));
    files->addRow(QStringLiteral("MCP port for local agents"), m_gatewayPort = spin(1, 65535, s.gatewayPort));

    QFormLayout *ice = addTab(tabs, QStringLiteral("WebRTC"));
    ice->addRow(QStringLiteral("STUN server"), m_stunUrl = edit(s.stunUrl));
    ice->addRow(QStringLiteral("TURN server"), m_turnUrl = edit(s.turnUrl));
    m_turnUrl->setPlaceholderText(QStringLiteral("turn:host:3478"));
    ice->addRow(QStringLiteral("TURN user"), m_turnUser = edit(s.turnUser));
    ice->addRow(QStringLiteral("TURN password"), m_turnPassword = edit(s.turnPassword, true));
    m_relayOnly = new QCheckBox(QStringLiteral("Connect via TURN only"));
    m_relayOnly->setChecked(s.relayOnly);
    ice->addRow(m_relayOnly);
    addHint(ice, QStringLiteral("Leave TURN empty if the signaling service issues TURN credentials. "
                                "TURN runs over UDP."));

    m_error = theme::label(QString());
    m_error->setWordWrap(true);
    theme::setColor(m_error, theme::Red);
    m_error->hide();
    layout->addWidget(m_error);

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(theme::label(QStringLiteral("Addresses and keys take effect with the next connection."), "muted"));
    buttons->addStretch();
    QPushButton *cancel = theme::button(QStringLiteral("Cancel"), "secondary");
    QPushButton *save = theme::button(QStringLiteral("Save"), "secondary");
    save->setDefault(true);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(save, &QPushButton::clicked, this, &SettingsDialog::accept);
    buttons->addWidget(cancel);
    buttons->addWidget(save);
    layout->addLayout(buttons);
}

AppSettings SettingsDialog::settings() const
{
    AppSettings s = m_initial;
    s.signalingUrl = completeSignalingUrl(m_signalingUrl->text());
    if (s.signalingUrl != m_initial.signalingUrl)
        s.signalingOverride.clear(); // the new input takes precedence
    s.hostSecret = m_hostSecret->text();
    s.apiKeyForGuests = m_apiKeyForGuests->isChecked();
    s.apiKey = m_apiKey->text().trimmed();
    s.contextTokens = m_context->value();
    s.maxOutputTokens = m_output->value();
    s.maxQueued = m_queue->value();
    s.inviteMinutes = m_inviteMinutes->value();
    s.guestName = m_guestName->text().simplified();
    s.clientPort = m_port->value();
    s.stunUrl = m_stunUrl->text().trimmed();
    s.turnUrl = m_turnUrl->text().trimmed();
    s.turnUser = m_turnUser->text().trimmed();
    s.turnPassword = m_turnPassword->text();
    s.relayOnly = m_relayOnly->isChecked();
    s.maxGuests = m_guests->value();
    s.parallelRequests = m_parallel->value();
    s.maxQueuedTotal = m_queueTotal->value();
    s.queueMinutes = m_queueMinutes->value();
    s.allowReconnect = m_allowReconnect->isChecked();
    s.reserveSeconds = m_reserve->value();
    s.credentialHours = m_credentialHours->value();
    s.reconnectMaxSeconds = m_reconnectMax->value();
    s.reconnectAttempts = m_reconnectAttempts->value();
    s.filesEnabled = m_files->isChecked();
    if (const QString folder = QDir::fromNativeSeparators(m_folder->text().trimmed()); QDir::isAbsolutePath(folder))
        s.downloadFolder = folder;
    s.maxFileGiB = m_maxFile->value();
    s.maxTransfers = m_transfers->value();
    s.uploadMiBps = m_upload->value();
    s.keepPartial = m_keepPartial->isChecked();
    s.partialHours = m_partialHours->value();
    s.gatewayPort = m_gatewayPort->value();
    return s;
}

void SettingsDialog::accept()
{
    const AppSettings s = settings();
    QString error;
    s.iceConfig(&error);
    if (error.isEmpty() && !isAllowedSignalingUrl(QUrl(s.signalingUrl, QUrl::StrictMode)))
        error = QStringLiteral("The signaling address must start with wss://. "
                               "Without encryption (ws://) only private IP addresses on the home network work.");
    if (error.isEmpty() && s.apiKeyForGuests && !isValidGuestKey(s.apiKey.toUtf8()))
        error = QStringLiteral("To be used as a fixed key for guests, the llama.cpp API key must not be empty and may only contain the letters A-Z and a-z, digits, - and _.");
    if (!error.isEmpty()) {
        const bool grow = m_error->isHidden();
        m_error->setText(error);
        m_error->show();
        if (grow) // make room instead of cutting off the hint text
            resize(width(), height() + m_error->heightForWidth(m_error->width()) + layout()->spacing());
        return;
    }
    if (m_openLinks->isChecked() != schemeRegistered())
        setSchemeRegistered(m_openLinks->isChecked());
    QDialog::accept();
}
