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
    connect(&m_poll, &QTimer::timeout, this, &Tunnel::checkReachable);
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(60s);
    connect(&m_timeout, &QTimer::timeout, this,
            [this] { fail(QStringLiteral("The Cloudflare tunnel could not be established. Please try again.")); });
    connect(&m_dns, &QDnsLookup::finished, this, [this] {
        if (m_state != State::Starting || m_pending == 0)
            return;
        if (m_dns.error() == QDnsLookup::NotFoundError)
            m_missing = true;
        else if (m_dns.error() == QDnsLookup::NoError && !m_dns.hostAddressRecords().isEmpty())
            m_seen = true;
        probed();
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
        if (m_log.contains("status 429") || m_log.contains("429 Too Many Requests")) {
            fail(QStringLiteral("Cloudflare accepts no further tunnels from this network at the moment. "
                                "Please try again in a few minutes."));
            return;
        }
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
    findNameServer();
    m_timeout.start();
    setStatus(QStringLiteral("Establishing Cloudflare tunnel …"));
    m_process->start(program, {QStringLiteral("tunnel"), QStringLiteral("--no-autoupdate"), QStringLiteral("--url"),
                               QStringLiteral("http://127.0.0.1:%1").arg(m_signaling->port())});
}

void Tunnel::readLog()
{
    const QByteArray text = m_process->readAll();
    if (m_state == State::Ready) {
        // cloudflared reconnects on its own and keeps the address.
        bool disrupted = m_disrupted;
        for (const QByteArray &line : text.split('\n')) {
            if (line.contains("Registered tunnel connection"))
                disrupted = false;
            else if (line.contains("Retrying connection") || line.contains("Connection terminated")
                     || line.contains("Unregistered tunnel connection"))
                disrupted = true;
        }
        if (std::exchange(m_disrupted, disrupted) != disrupted)
            Q_EMIT changed();
    }
    if (m_state != State::Starting)
        return;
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
        m_timeout.stop(); // the rest is only a matter of DNS
        m_wait.start();
        m_poll.start();
        setStatus(QStringLiteral("Waiting until the address is known on the internet …"));
    }
}

void Tunnel::findNameServer()
{
    m_nameServers.clear();
    m_edge.clear();
    m_pending = m_rounds = m_goodRounds = 0;
    m_answered = false;
    const auto usable = [](const QHostAddress &address) {
        return address.protocol() == QAbstractSocket::IPv4Protocol && address != QHostAddress(QHostAddress::AnyIPv4);
    };
    m_zone.disconnect(this);
    connect(&m_zone, &QDnsLookup::finished, this, [this, usable] {
        for (const QDnsDomainNameRecord &record : m_zone.nameServerRecords()) {
            QHostInfo::lookupHost(record.value(), this, [this, usable](const QHostInfo &info) {
                for (const QHostAddress &address : info.addresses()) {
                    if (usable(address) && !m_nameServers.contains(address))
                        m_nameServers.append(address);
                }
            });
        }
    });
    m_zone.setType(QDnsLookup::NS);
    m_zone.setName(QStringLiteral("trycloudflare.com"));
    m_zone.lookup();
    QHostInfo::lookupHost(QStringLiteral("trycloudflare.com"), this, [this, usable](const QHostInfo &info) {
        for (const QHostAddress &address : info.addresses()) {
            if (usable(address)) {
                m_edge = address;
                return;
            }
        }
    });
}

QUrl Tunnel::localUrl() const
{
    return m_state == State::Ready ? QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_signaling->port())) : QUrl();
}

// Cloudflare does not publish a new tunnel everywhere at once. For about 20 seconds the name and the
// way through the tunnel can come and go. So both have to work several times in a row.
void Tunnel::checkReachable()
{
    if (m_pending > 0) {
        if (m_round.elapsed() < 4000)
            return;
        m_pending = 0;
        m_dns.abort();
        abortProbes();
        m_pending = 1; // a missing answer says nothing about the tunnel, judge by the others
        probed();
        if (m_state != State::Starting)
            return;
    }
    if (m_wait.elapsed() > (m_answered ? 90000 : 20000)) { // carry on anyway, guests keep trying for a while
        becomeReady();
        return;
    }
    m_round.start();
    m_seen = m_missing = false;
    m_pending = m_edge.isNull() ? 1 : 3;
    // Ask Cloudflare's own name servers: all others would remember a premature query as "does not
    // exist" for at least a minute, also for guests that use them.
    m_dns.setType(QDnsLookup::A);
    m_dns.setName(m_url.host());
    m_dns.setNameserver(m_nameServers.isEmpty() ? QHostAddress(QStringLiteral("1.1.1.1"))
                                                : m_nameServers.at(m_rounds++ % m_nameServers.size()));
    m_dns.lookup();
    if (!m_edge.isNull()) {
        m_network.clearConnectionCache(); // a new connection may reach a different server
        probeEdge();
        probeEdge();
    }
}

// Through the tunnel without asking DNS for its name. The signaling service does not answer plain
// requests, which cloudflared reports as 502. Cloudflare's own 530 means that the tunnel is unknown.
void Tunnel::probeEdge()
{
    QNetworkRequest request(QUrl(QStringLiteral("https://%1/").arg(m_edge.toString())));
    request.setPeerVerifyName(m_url.host());
    request.setRawHeader("Host", m_url.host().toLatin1());
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    QNetworkReply *reply = m_network.get(request);
    m_probes.append(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        m_probes.removeAll(reply);
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 520)
            m_missing = true;
        else if (status > 0)
            m_seen = true;
        probed();
    });
}

void Tunnel::abortProbes()
{
    for (const QPointer<QNetworkReply> &reply : std::exchange(m_probes, {})) {
        if (reply) {
            reply->disconnect(this);
            reply->abort();
            reply->deleteLater();
        }
    }
}

void Tunnel::probed()
{
    if (m_state != State::Starting || m_pending == 0 || --m_pending > 0)
        return;
    m_answered = m_answered || m_seen || m_missing;
    if (m_missing)
        m_goodRounds = 0;
    else if (m_seen && ++m_goodRounds >= 5)
        becomeReady();
}

void Tunnel::becomeReady()
{
    m_poll.stop();
    m_timeout.stop();
    m_state = State::Ready;
    m_status.clear();
    Q_EMIT changed();
    Q_EMIT ready();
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
    m_disrupted = false;
    m_poll.stop();
    m_timeout.stop();
    m_pending = 0;
    abortProbes();
    m_dns.abort();
    m_zone.abort();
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
