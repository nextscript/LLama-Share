#include "mcptransport.h"

#include <QDir>
#include <QFileInfo>
#include <QNetworkReply>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

namespace {

constexpr qsizetype MaxMessage = 16 * 1024 * 1024;

// ${NAME} refers to the app's environment, as in other MCP clients.
QString expand(const QString &value)
{
    static const QRegularExpression variable(u"\\$\\{([A-Za-z_][A-Za-z0-9_]*)\\}"_s);
    QString out;
    qsizetype end = 0;
    for (auto it = variable.globalMatch(value); it.hasNext();) {
        const auto match = it.next();
        out += value.mid(end, match.capturedStart() - end) + qEnvironmentVariable(match.captured(1).toLatin1().constData());
        end = match.capturedEnd();
    }
    return out + value.mid(end);
}

// Servers only see what programs usually need. Secrets from the app's environment are not passed on.
QProcessEnvironment baseEnvironment()
{
    const QProcessEnvironment system = QProcessEnvironment::systemEnvironment();
    QProcessEnvironment out;
    for (const char *name :
#ifdef Q_OS_WIN
         {"APPDATA", "COMSPEC", "HOMEDRIVE", "HOMEPATH", "LOCALAPPDATA", "NUMBER_OF_PROCESSORS", "OS", "PATH", "PATHEXT",
          "PROCESSOR_ARCHITECTURE", "PROGRAMDATA", "PROGRAMFILES", "PROGRAMFILES(X86)", "SYSTEMDRIVE", "SYSTEMROOT",
          "TEMP", "TMP", "USERDOMAIN", "USERNAME", "USERPROFILE", "WINDIR"}
#else
         {"HOME", "LANG", "LC_ALL", "LOGNAME", "PATH", "SHELL", "TERM", "TMPDIR", "USER", "XDG_RUNTIME_DIR"}
#endif
    ) {
        const QString key = QString::fromLatin1(name);
        if (system.contains(key))
            out.insert(key, system.value(key));
    }
    return out;
}

} // namespace

McpTransport *McpTransport::create(const McpServerConfig &config, QObject *parent)
{
    if (config.transport == McpServerConfig::Transport::Stdio)
        return new McpStdioTransport(config, parent);
    return new McpHttpTransport(config, parent);
}

// ---------- stdio

McpStdioTransport::McpStdioTransport(const McpServerConfig &config, QObject *parent)
    : McpTransport(parent), m_config(config), m_process(new QProcess(this)),
      m_tree(std::make_unique<ProcessTree>(m_process))
{
    connect(m_process, &QProcess::started, this, &McpTransport::opened);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &McpStdioTransport::readLines);
    connect(m_process, &QProcess::readyReadStandardError, this, [this] {
        m_errors = (m_errors + m_process->readAllStandardError()).right(8 * 1024);
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            fail(u"The program does not start: %1"_s.arg(m_process->errorString()));
    });
    connect(m_process, &QProcess::finished, this, [this](int code) {
        fail(u"The server has ended (exit code %1)."_s.arg(code));
    });
}

McpStdioTransport::~McpStdioTransport()
{
    m_process->disconnect(this);
    if (m_process->state() == QProcess::NotRunning)
        return;
    // Closing stdin asks the server to end. Whoever does not react in time is terminated with
    // all its children. The process outlives this object for that, but not the app.
    QProcess *process = m_process;
    process->setParent(nullptr);
    process->closeWriteChannel();
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    const std::shared_ptr<ProcessTree> tree = std::move(m_tree);
    connect(timer, &QTimer::timeout, process, [tree] { tree->kill(); });
    // Even after a clean exit, child processes may still be running.
    connect(process, &QProcess::finished, process, [process, tree] {
        tree->kill();
        process->deleteLater();
    });
    timer->start(2s);
}

void McpStdioTransport::open()
{
    QString program = expand(m_config.command.trimmed());
    const bool isPath = program.contains(u'/') || program.contains(u'\\');
    if (!isPath)
        program = QStandardPaths::findExecutable(program);
    if (program.isEmpty() || !QFileInfo(program).isFile()) {
        QMetaObject::invokeMethod(this, [this] {
            fail(u"The program \"%1\" was not found. Is the required runtime installed?"_s.arg(m_config.command));
        }, Qt::QueuedConnection);
        return;
    }
    QStringList args;
    for (const QString &arg : std::as_const(m_config.args))
        args.append(expand(arg));
#ifdef Q_OS_WIN
    // Windows runs batch files through cmd.exe, which would interpret these characters.
    if (program.endsWith(".cmd"_L1, Qt::CaseInsensitive) || program.endsWith(".bat"_L1, Qt::CaseInsensitive)) {
        static const QRegularExpression special(u"[&|<>^%!\"\\r\\n]"_s);
        for (const QString &arg : std::as_const(args)) {
            if (arg.contains(special)) {
                QMetaObject::invokeMethod(this, [this] {
                    fail(u"Arguments for a .cmd or .bat file must not contain & | < > ^ % ! or quotation marks. "
                         u"Please start the program behind it directly."_s);
                }, Qt::QueuedConnection);
                return;
            }
        }
    }
#endif
    QProcessEnvironment environment = baseEnvironment();
    for (auto it = m_config.env.begin(); it != m_config.env.end(); ++it)
        environment.insert(it.key(), expand(it.value()));
    m_process->setProcessEnvironment(environment);
    if (!m_config.cwd.isEmpty())
        m_process->setWorkingDirectory(expand(m_config.cwd));
    m_process->start(QDir::toNativeSeparators(program), args);
}

void McpStdioTransport::send(const QByteArray &message, Failed failed)
{
    if (m_process->write(message + '\n') < 0 && failed)
        failed(u"The server is not running."_s);
}

void McpStdioTransport::readLines()
{
    m_buffer += m_process->readAllStandardOutput();
    qsizetype start = 0;
    const QPointer<McpStdioTransport> guard(this);
    for (qsizetype end; (end = m_buffer.indexOf('\n', start)) >= 0; start = end + 1) {
        const QByteArray line = m_buffer.mid(start, end - start).trimmed();
        if (line.startsWith('{') || line.startsWith('[')) // some servers also write their log here
            Q_EMIT received(line);
        if (!guard || m_closed)
            return;
    }
    m_buffer.remove(0, start);
    if (m_buffer.size() > MaxMessage)
        fail(u"The server sent a message that is too large."_s);
}

void McpStdioTransport::fail(const QString &reason)
{
    if (!std::exchange(m_closed, true))
        Q_EMIT closed(reason);
}

// ---------- Streamable HTTP

McpHttpTransport::McpHttpTransport(const McpServerConfig &config, QObject *parent)
    : McpTransport(parent), m_config(config)
{
    // A redirect could carry the credentials to another server.
    m_network.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
}

McpHttpTransport::~McpHttpTransport()
{
    m_closed = true;
    const QList<QNetworkReply *> replies = m_network.findChildren<QNetworkReply *>();
    for (QNetworkReply *reply : replies)
        reply->disconnect(this);
    if (m_session.isEmpty())
        return;
    auto *network = new QNetworkAccessManager; // ends the session; the answer does not matter
    QNetworkRequest goodbye = request();
    goodbye.setTransferTimeout(3000);
    QNetworkReply *reply = network->deleteResource(goodbye);
    connect(reply, &QNetworkReply::finished, network, &QObject::deleteLater);
}

void McpHttpTransport::open()
{
    QMetaObject::invokeMethod(this, &McpTransport::opened, Qt::QueuedConnection);
}

QNetworkRequest McpHttpTransport::request() const
{
    QNetworkRequest request{QUrl(m_config.url, QUrl::StrictMode)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
    request.setRawHeader("Accept", "application/json, text/event-stream");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    for (auto it = m_config.headers.begin(); it != m_config.headers.end(); ++it)
        request.setRawHeader(it.key().toLatin1(), expand(it.value()).toUtf8());
    if (!m_session.isEmpty())
        request.setRawHeader("Mcp-Session-Id", m_session);
    if (!m_version.isEmpty())
        request.setRawHeader("MCP-Protocol-Version", m_version);
    return request;
}

void McpHttpTransport::send(const QByteArray &message, Failed failed)
{
    if (m_phase == Phase::Announcing) {
        m_held.append({message, std::move(failed)});
        return;
    }
    // Qt repeats a POST if a reused connection has just been closed. A tool must not run twice,
    // so every message gets a new connection.
    auto *network = new QNetworkAccessManager(&m_network);
    network->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    QNetworkReply *reply = network->post(request(), message);
    connect(reply, &QObject::destroyed, network, &QObject::deleteLater);
    // The first answer names the session. It is needed before a streamed answer ends.
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply] {
        const QByteArray session = reply->rawHeader("Mcp-Session-Id");
        if (m_session.isEmpty() && !session.isEmpty() && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() / 100 == 2)
            m_session = session;
    });
    const auto stream = std::make_shared<Stream>();
    const auto isStream = [reply] {
        return reply->header(QNetworkRequest::ContentTypeHeader).toString().startsWith("text/event-stream"_L1);
    };
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, stream, isStream] {
        if (isStream())
            parseEvents(*stream, reply->readAll());
        else if (reply->bytesAvailable() > MaxMessage)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, stream, isStream, failed = std::move(failed)] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QPointer<McpHttpTransport> guard(this);
        if (status >= 200 && status < 300 && reply->error() == QNetworkReply::NoError) {
            const QByteArray body = reply->readAll();
            if (isStream())
                parseEvents(*stream, body + "\n\n");
            else if (!body.trimmed().isEmpty())
                Q_EMIT received(body);
            if (guard && failed)
                failed(u"The server ended the answer without a result."_s); // ignored if a result has arrived
            return;
        }
        const QString reason = status == 401 || status == 403 ? u"The server rejects the credentials (HTTP %1)."_s.arg(status)
                               : status >= 300 && status < 400 ? u"The server redirects to another address. Please enter that one directly."_s
                               : status >= 400                 ? u"The server reports HTTP %1."_s.arg(status)
                                                               : u"The server is unreachable: %1"_s.arg(reply->errorString());
        if (status == 404 && !m_session.isEmpty()) {
            m_session.clear();
            fail(u"The server has ended the session."_s);
        } else if (failed) {
            failed(reason);
        } else if (m_version.isEmpty()) {
            fail(reason);
        }
    });
    if (m_phase == Phase::Announce) {
        m_phase = Phase::Announcing;
        connect(reply, &QNetworkReply::finished, this, &McpHttpTransport::announced);
    }
}

void McpHttpTransport::initialized(const QString &protocolVersion)
{
    m_version = protocolVersion.toLatin1();
    m_phase = Phase::Announce; // the next message is the notification
}

void McpHttpTransport::announced()
{
    if (m_closed)
        return;
    m_phase = Phase::Open;
    listen();
    for (auto &[message, failed] : std::exchange(m_held, {}))
        send(message, std::move(failed));
}

void McpHttpTransport::listen()
{
    QNetworkRequest get = request();
    get.setRawHeader("Accept", "text/event-stream");
    QNetworkReply *reply = m_network.get(get);
    const auto stream = std::make_shared<Stream>();
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, stream] {
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
            m_listenAttempts = 0;
            parseEvents(*stream, reply->readAll());
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        // 405 means: the server offers no such stream. Everything else may be a short interruption.
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (m_closed || (status >= 400 && status < 500) || ++m_listenAttempts > 5)
            return;
        QTimer::singleShot(m_listenAttempts * 2s, this, [this] {
            if (!m_closed)
                listen();
        });
    });
}

void McpHttpTransport::parseEvents(Stream &stream, const QByteArray &chunk)
{
    stream.buffer += chunk;
    qsizetype start = 0;
    const QPointer<McpHttpTransport> guard(this);
    for (qsizetype end; (end = stream.buffer.indexOf('\n', start)) >= 0; start = end + 1) {
        QByteArray line = stream.buffer.mid(start, end - start);
        if (line.endsWith('\r'))
            line.chop(1);
        if (line.startsWith("data:")) {
            if (!stream.data.isEmpty())
                stream.data += '\n';
            stream.data += line.mid(line.startsWith("data: ") ? 6 : 5);
        } else if (line.isEmpty() && !stream.data.isEmpty()) {
            const QByteArray message = std::exchange(stream.data, {});
            if (!message.trimmed().isEmpty())
                Q_EMIT received(message);
            if (!guard || m_closed)
                return;
        }
    }
    stream.buffer.remove(0, start);
    if (stream.buffer.size() + stream.data.size() > MaxMessage)
        fail(u"The server sent a message that is too large."_s);
}

void McpHttpTransport::fail(const QString &reason)
{
    if (!std::exchange(m_closed, true))
        Q_EMIT closed(reason);
}
