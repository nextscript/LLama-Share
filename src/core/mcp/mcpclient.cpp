#include "mcpclient.h"

#include "mcpjson.h"

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;
using namespace mcpjson;

namespace {
constexpr int MaxPages = 100;
constexpr int MaxTools = 2000;
}

bool McpTool::parse(const QByteArray &definition, McpTool *tool)
{
    const json entry = mcpjson::parse(definition);
    tool->name = text(entry, "name");
    if (tool->name.isEmpty() || tool->name.size() > 256)
        return false;
    tool->title = text(entry, "title").left(200);
    tool->description = text(entry, "description");
    const json &schema = member(entry, "inputSchema");
    tool->inputSchema = schema.is_object() ? dump(schema) : QByteArray(R"({"type":"object"})");
    tool->definition = definition;
    const json &hints = member(entry, "annotations");
    tool->claimsReadOnly = member(hints, "readOnlyHint") == true;
    tool->claimsDestructive = member(hints, "destructiveHint") == true;
    return true;
}

// These share the handshake with "initialize". The server chooses one of them.
QStringList McpClient::supportedVersions()
{
    return {u"2025-11-25"_s, u"2025-06-18"_s, u"2025-03-26"_s, u"2024-11-05"_s};
}

McpClient::McpClient(const McpServerConfig &config, QObject *parent) : QObject(parent), m_config(config)
{
    m_clock.start();
    m_timeouts.setInterval(500ms);
    connect(&m_timeouts, &QTimer::timeout, this, [this] {
        const qint64 now = m_clock.elapsed();
        const QList<quint64> ids = m_pending.keys();
        for (const quint64 id : ids) {
            const auto it = m_pending.constFind(id);
            if (it == m_pending.cend() || now < it->deadline)
                continue;
            if (it->handshake) {
                fail(u"The server did not answer in time."_s);
                return;
            }
            const Done done = it->done;
            cancel(id);
            if (done)
                done({false, {}, -32001, u"The server did not answer within %1 seconds."_s.arg(m_config.timeoutSeconds)});
        }
        if (m_pending.isEmpty())
            m_timeouts.stop();
    });
    m_refresh.setSingleShot(true);
    m_refresh.setInterval(200ms);
    connect(&m_refresh, &QTimer::timeout, this, &McpClient::refreshTools);
}

McpClient::~McpClient()
{
    blockSignals(true);
    m_pending.clear();
}

void McpClient::open()
{
    if (m_state == State::Connecting || m_state == State::Ready)
        return;
    QString problem = m_config.validate();
    if (const QStringList missing = m_config.missingSecrets(); problem.isEmpty() && !missing.isEmpty())
        problem = u"Please enter a value for: %1"_s.arg(missing.join(u", "_s));
    if (!problem.isEmpty()) {
        m_state = State::Failed;
        m_error = problem;
        Q_EMIT stateChanged();
        return;
    }
    m_error.clear();
    m_state = State::Connecting;
    m_transport = McpTransport::create(m_config, this);
    connect(m_transport, &McpTransport::opened, this, &McpClient::initialize);
    connect(m_transport, &McpTransport::received, this, &McpClient::receive);
    connect(m_transport, &McpTransport::closed, this, &McpClient::fail);
    m_transport->open();
    Q_EMIT stateChanged();
}

void McpClient::close()
{
    if (m_state == State::Off)
        return;
    m_state = State::Off;
    m_error.clear();
    shutDown(u"The server was disconnected."_s);
    Q_EMIT stateChanged();
}

void McpClient::fail(const QString &reason)
{
    if (m_state != State::Connecting && m_state != State::Ready)
        return;
    m_state = State::Failed;
    m_error = reason;
    shutDown(reason);
    Q_EMIT stateChanged();
}

void McpClient::shutDown(const QString &reason)
{
    m_refresh.stop();
    m_timeouts.stop();
    m_loadingTools = m_toolsOutdated = false;
    m_capabilities.clear();
    if (m_transport) {
        m_lastDiagnostics = m_transport->diagnostics();
        m_transport->disconnect(this);
        std::exchange(m_transport, nullptr)->deleteLater();
    }
    const auto pending = std::exchange(m_pending, {});
    const bool hadTools = !m_tools.isEmpty();
    m_tools.clear();
    const QPointer<McpClient> guard(this);
    for (const Pending &call : pending) {
        if (call.done)
            call.done({false, {}, -32000, reason});
        if (!guard)
            return;
    }
    if (hadTools)
        Q_EMIT toolsChanged();
}

void McpClient::initialize()
{
    const json params{{"protocolVersion", supportedVersions().first().toStdString()},
                      {"capabilities", json::object()},
                      {"clientInfo", json{{"name", "llama-share"}, {"version", LLAMASHARE_VERSION}}}};
    const quint64 id = request(u"initialize"_s, dump(params), [this](const McpReply &reply) {
        if (m_state != State::Connecting)
            return;
        if (!reply.ok) {
            fail(reply.message);
            return;
        }
        const json result = parse(reply.result);
        m_protocol = text(result, "protocolVersion");
        if (!supportedVersions().contains(m_protocol)) {
            fail(u"The server uses the unsupported protocol version \"%1\"."_s.arg(m_protocol.left(40)));
            return;
        }
        m_serverName = text(member(result, "serverInfo"), "name").left(100);
        if (const json &capabilities = member(result, "capabilities"); capabilities.is_object()) {
            for (const auto &[name, value] : capabilities.items())
                m_capabilities.append(QString::fromStdString(name));
        }
        m_transport->initialized(m_protocol);
        m_transport->send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})", {});
        if (hasCapability("tools")) {
            loadTools({}, {}, 0);
        } else {
            m_state = State::Ready;
            Q_EMIT stateChanged();
        }
    });
    if (const auto it = m_pending.find(id); it != m_pending.end())
        it->handshake = true;
}

void McpClient::refreshTools()
{
    if (m_state != State::Ready || !hasCapability("tools"))
        return;
    if (m_loadingTools)
        m_toolsOutdated = true;
    else
        loadTools({}, {}, 0);
}

void McpClient::loadTools(const QByteArray &cursor, QList<McpTool> found, int page)
{
    m_loadingTools = true;
    request(u"tools/list"_s, cursor.isEmpty() ? QByteArray("{}") : "{\"cursor\":" + cursor + '}',
            [this, found = std::move(found), page](const McpReply &reply) mutable {
        if (m_state != State::Connecting && m_state != State::Ready)
            return;
        if (!reply.ok) {
            m_loadingTools = false;
            if (m_state == State::Connecting)
                fail(reply.message);
            return;
        }
        const json result = parse(reply.result);
        if (const json &tools = member(result, "tools"); tools.is_array()) {
            for (const json &entry : tools) {
                McpTool tool;
                const auto same = [&tool](const McpTool &other) { return other.name == tool.name; };
                if (found.size() < MaxTools && McpTool::parse(dump(entry), &tool)
                    && std::none_of(found.begin(), found.end(), same))
                    found.append(tool);
            }
        }
        const json &next = member(result, "nextCursor");
        if (next.is_string() && page + 1 < MaxPages && found.size() < MaxTools) {
            loadTools(dump(next), std::move(found), page + 1);
            return;
        }
        m_loadingTools = false;
        m_tools = std::move(found);
        if (m_state == State::Connecting) {
            m_state = State::Ready;
            Q_EMIT stateChanged();
        }
        Q_EMIT toolsChanged();
        if (std::exchange(m_toolsOutdated, false))
            refreshTools();
    });
}

quint64 McpClient::request(const QString &method, const QByteArray &params, Done done, Progress progress)
{
    const quint64 id = m_nextId++;
    if (!m_transport) {
        QMetaObject::invokeMethod(this, [done = std::move(done)] {
            if (done)
                done({false, {}, -32000, u"The server is not connected."_s});
        }, Qt::QueuedConnection);
        return id;
    }
    m_pending.insert(id, {std::move(done), std::move(progress), m_clock.elapsed() + m_config.timeoutSeconds * 1000LL});
    m_timeouts.start();
    const QPointer<McpClient> guard(this);
    m_transport->send("{\"jsonrpc\":\"2.0\",\"id\":" + QByteArray::number(id) + ",\"method\":\"" + method.toLatin1()
                          + "\",\"params\":" + params + '}',
                      [guard, id](const QString &reason) {
                          if (guard)
                              guard->finish(id, {false, {}, -32000, reason});
                      });
    return id;
}

quint64 McpClient::callTool(const QString &tool, const QByteArray &arguments, Done done, Progress progress)
{
    // The token of the progress notifications is the ID that request() assigns next.
    QByteArray params = "{\"name\":" + dump(string(tool)) + ",\"arguments\":" + arguments;
    if (progress)
        params += ",\"_meta\":{\"progressToken\":" + QByteArray::number(m_nextId) + '}';
    return request(u"tools/call"_s, params + '}', std::move(done), std::move(progress));
}

void McpClient::cancel(quint64 id)
{
    if (!m_pending.remove(id) || !m_transport)
        return;
    m_transport->send("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":"
                          + QByteArray::number(id) + "}}",
                      {});
}

void McpClient::finish(quint64 id, const McpReply &reply)
{
    const auto it = m_pending.constFind(id);
    if (it == m_pending.cend())
        return; // cancelled or timed out
    const Done done = it->done;
    m_pending.erase(it);
    if (done)
        done(reply);
}

void McpClient::receive(const QByteArray &data)
{
    const json message = parse(data);
    const QPointer<McpClient> guard(this);
    if (message.is_array()) { // batches exist in 2025-03-26
        for (const json &entry : message) {
            if (guard && entry.is_object())
                receive(dump(entry));
        }
        return;
    }
    if (!message.is_object())
        return;
    const json &id = member(message, "id");
    const QString method = text(message, "method");
    if (method.isEmpty()) {
        if (!id.is_number_unsigned())
            return;
        if (const json &error = member(message, "error"); error.is_object()) {
            const json &code = member(error, "code");
            finish(id.get<quint64>(), {false, {}, code.is_number_integer() ? code.get<int>() : -32000,
                                       text(error, "message").left(2000)});
        } else {
            finish(id.get<quint64>(), {true, dump(member(message, "result")), 0, {}});
        }
        return;
    }
    if (!id.is_null()) {
        // Sampling, roots and elicitation are not announced and therefore not answered either.
        if (method == "ping"_L1)
            m_transport->send("{\"jsonrpc\":\"2.0\",\"id\":" + dump(id) + ",\"result\":{}}", {});
        else
            m_transport->send("{\"jsonrpc\":\"2.0\",\"id\":" + dump(id)
                                  + ",\"error\":{\"code\":-32601,\"message\":\"Method not supported\"}}", {});
        return;
    }
    if (method == "notifications/progress"_L1) {
        const json &token = member(member(message, "params"), "progressToken");
        const auto it = token.is_number_unsigned() ? m_pending.constFind(token.get<quint64>()) : m_pending.cend();
        if (it != m_pending.cend() && it->progress) {
            const Progress progress = it->progress;
            progress(dump(member(message, "params")));
        }
    } else if (method == "notifications/tools/list_changed"_L1) {
        m_refresh.start();
    } else if (method == "notifications/prompts/list_changed"_L1) {
        Q_EMIT listChanged(u"prompts"_s);
    } else if (method == "notifications/resources/list_changed"_L1) {
        Q_EMIT listChanged(u"resources"_s);
    }
}
