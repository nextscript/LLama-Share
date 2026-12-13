#include "tunnel.h"

#include "signalingserver.h"

#include <QCoreApplication>
#include <QDir>
#include <QHostInfo>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#include <windows.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>
#endif

using namespace std::chrono_literals;

namespace {

constexpr char DownloadUrl[]
    = "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-windows-amd64.exe";

QString downloadTarget()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
           + QStringLiteral("/cloudflared.exe");
}

QString findProgram()
{
#ifdef Q_OS_WIN
    const QString app = QCoreApplication::applicationDirPath();
    for (const QString &file : {app + QStringLiteral("/cloudflared.exe"),
                                app + QStringLiteral("/../tools/cloudflared.exe"), downloadTarget()}) {
        if (QFile::exists(file))
            return QDir::cleanPath(file);
    }
    return {};
#else
    return QStandardPaths::findExecutable(QStringLiteral("cloudflared"));
#endif
}

} // namespace

Tunnel::Tunnel(QObject *parent) : QObject(parent)
{
    m_poll.setInterval(1s);
    connect(&m_poll, &QTimer::timeout, this, &Tunnel::checkDns);
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(60s);
    connect(&m_timeout, &QTimer::timeout, this,
            [this] { fail(QStringLiteral("The Cloudflare tunnel could not be established. Please try again.")); });
    connect(&m_dns, &QDnsLookup::finished, this, [this] {
        if (m_state != State::Starting || m_url.isEmpty())
            return;
        // If the network blocks 1.1.1.1, carry on anyway after a short wait.
        const bool found = m_dns.error() == QDnsLookup::NoError && !m_dns.hostAddressRecords().isEmpty();
        if (!found && m_dnsWait.elapsed() < 20000)
            return;
        m_poll.stop();
        m_timeout.stop();
        m_state = State::Ready;
        m_status.clear();
        Q_EMIT changed();
        Q_EMIT ready();
    });
}

Tunnel::~Tunnel()
{
    blockSignals(true);
    shutDown();
#ifdef Q_OS_WIN
    if (m_job)
        CloseHandle(m_job);
#endif
}

void Tunnel::start()
{
    if (m_state != State::Off)
        return;
    m_state = State::Starting;
    const QString program = findProgram();
    if (program.isEmpty())
        download();
    else
        launch(program);
}

void Tunnel::stop()
{
    if (m_state == State::Off)
        return;
    shutDown();
    Q_EMIT changed();
}

void Tunnel::download()
{
#ifdef Q_OS_WIN
    const QString target = downloadTarget();
    QDir().mkpath(QFileInfo(target).path());
    m_file.setFileName(target + QStringLiteral(".new.exe"));
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(QStringLiteral("cloudflared could not be saved: %1").arg(m_file.errorString()));
        return;
    }
    setStatus(QStringLiteral("Downloading cloudflared from Cloudflare (one time only) …"));
    QNetworkRequest request{QUrl(QString::fromLatin1(DownloadUrl))};
    request.setTransferTimeout(30s);
    QNetworkReply *reply = m_network.get(request);
    m_reply = reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] { m_file.write(reply->readAll()); });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 done, qint64 total) {
        if (total > 0)
            setStatus(QStringLiteral("Downloading cloudflared from Cloudflare (one time only) … %1 %").arg(done * 100 / total));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, target] {
        reply->deleteLater();
        m_reply = nullptr;
        m_file.write(reply->readAll());
        const bool written = m_file.flush() && m_file.error() == QFileDevice::NoError;
        m_file.close();
        if (reply->error() != QNetworkReply::NoError || !written) {
            const QString reason = written ? reply->errorString() : m_file.errorString();
            m_file.remove();
            fail(QStringLiteral("cloudflared could not be downloaded: %1").arg(reason));
        } else if (!isSignedByCloudflare(m_file.fileName())) {
            m_file.remove();
            fail(QStringLiteral("The downloaded cloudflared does not have a valid Cloudflare signature and was deleted."));
        } else if (!m_file.rename(target)) {
            m_file.remove();
            fail(QStringLiteral("cloudflared could not be saved."));
        } else {
            launch(target);
        }
    });
#else
    fail(QStringLiteral("cloudflared was not found. Please install it first."));
#endif
}

void Tunnel::launch(const QString &program)
{
    SignalingConfig config;
    config.port = 0; // loopback only, any free port
    m_signaling = new SignalingServer(config, this);
    QString error;
    if (!m_signaling->listen(&error)) {
        fail(QStringLiteral("The signaling service does not start: %1").arg(error));
        return;
    }
    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_process, &QProcess::readyRead, this, &Tunnel::readLog);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError code) {
        if (code == QProcess::FailedToStart)
            fail(QStringLiteral("cloudflared does not start: %1").arg(m_process->errorString()));
    });
    connect(m_process, &QProcess::finished, this, [this] {
        if (m_state == State::Ready) {
            fail(QStringLiteral("The Cloudflare tunnel was lost. For new invitations, restart "
                                "internet sharing."));
            return;
        }
        readLog();
        // The last error line from cloudflared explains the cause best.
        static const QRegularExpression line(QStringLiteral("(?:ERR|failed)[^\\r\\n]*"));
        QString detail;
        for (auto it = line.globalMatch(QString::fromUtf8(m_log)); it.hasNext();)
            detail = it.next().captured().left(200);
        fail(QStringLiteral("The Cloudflare tunnel could not be established. %1").arg(detail).trimmed());
    });
    connect(m_process, &QProcess::started, this, [this] {
#ifdef Q_OS_WIN
        if (!m_job) {
            m_job = CreateJobObjectW(nullptr, nullptr);
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
        }
        if (HANDLE process = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(m_process->processId()))) {
            AssignProcessToJobObject(m_job, process);
            CloseHandle(process);
        }
#endif
    });
    QHostInfo::lookupHost(QStringLiteral("api.trycloudflare.com"), this, [this](const QHostInfo &info) {
        if (m_state == State::Starting && info.addresses().contains(QHostAddress(QHostAddress::AnyIPv4)))
            fail(QStringLiteral("A DNS filter on your network (e.g. Pi-hole or AdGuard) is blocking trycloudflare.com. "
                                "Please allow it there, including subdomains."));
    });
    m_timeout.start();
    setStatus(QStringLiteral("Establishing Cloudflare tunnel …"));
    m_process->start(program, {QStringLiteral("tunnel"), QStringLiteral("--no-autoupdate"), QStringLiteral("--url"),
                               QStringLiteral("http://127.0.0.1:%1").arg(m_signaling->port())});
}

void Tunnel::readLog()
{
    const QByteArray text = m_process->readAll();
    if (m_state != State::Starting)
        return; // after that just drain the pipe
    m_log = (m_log + text).right(64 * 1024);
    if (m_url.isEmpty()) {
        static const QRegularExpression address(
            QStringLiteral("https://([a-z0-9]+(?:-[a-z0-9]+)+\\.trycloudflare\\.com)"));
        const auto match = address.match(QString::fromUtf8(m_log));
        if (match.hasMatch())
            m_url = QUrl(QStringLiteral("wss://") + match.captured(1));
    }
    m_registered = m_registered || m_log.contains("Registered tunnel connection");
    if (!m_url.isEmpty() && m_registered && !m_poll.isActive()) {
        m_dnsWait.start();
        m_poll.start();
    }
}

void Tunnel::checkDns()
{
    if (!m_dns.isFinished() && m_dns.type() == QDnsLookup::A && !m_dns.name().isEmpty())
        return;
    // Ask 1.1.1.1 directly: the regular DNS would remember a premature query as "does not exist".
    m_dns.setType(QDnsLookup::A);
    m_dns.setName(m_url.host());
    m_dns.setNameserver(QHostAddress(QStringLiteral("1.1.1.1")));
    m_dns.lookup();
}

void Tunnel::setStatus(const QString &text)
{
    m_status = text;
    Q_EMIT changed();
}

void Tunnel::shutDown()
{
    m_state = State::Off;
    m_status.clear();
    m_url.clear();
    m_log.clear();
    m_registered = false;
    m_poll.stop();
    m_timeout.stop();
    m_dns.abort();
    m_dns.setName(QString());
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
        m_file.close();
        m_file.remove();
    }
    if (QProcess *process = std::exchange(m_process, nullptr)) {
        process->disconnect(this);
        process->kill();
        process->waitForFinished(3000);
        process->deleteLater(); // the call may come from one of the process's signals
    }
    if (m_signaling)
        std::exchange(m_signaling, nullptr)->deleteLater();
}

void Tunnel::fail(const QString &reason)
{
    if (m_state == State::Off)
        return;
    shutDown();
    Q_EMIT changed();
    Q_EMIT failed(reason);
}

bool Tunnel::isSignedByCloudflare(const QString &file)
{
#ifdef Q_OS_WIN
    const std::wstring path = QDir::toNativeSeparators(file).toStdWString();
    WINTRUST_FILE_INFO info{};
    info.cbStruct = sizeof info;
    info.pcwszFilePath = path.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof data;
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const HWND noWindow = static_cast<HWND>(INVALID_HANDLE_VALUE);
    bool ok = WinVerifyTrust(noWindow, &action, &data) == ERROR_SUCCESS;
    if (ok) {
        CRYPT_PROVIDER_DATA *provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        CRYPT_PROVIDER_SGNR *signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        CRYPT_PROVIDER_CERT *cert = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
        wchar_t name[256] = {};
        if (cert)
            CertGetNameStringW(cert->pCert, CERT_NAME_ATTR_TYPE, 0, const_cast<char *>(szOID_ORGANIZATION_NAME),
                               name, DWORD(std::size(name)));
        ok = QString::fromWCharArray(name) == QLatin1String("Cloudflare, Inc.");
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(noWindow, &action, &data);
    return ok;
#else
    Q_UNUSED(file)
    return false;
#endif
}
