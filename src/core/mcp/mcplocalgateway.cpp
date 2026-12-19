#include "mcplocalgateway.h"

#include "invitation.h"
#include "mcpjson.h"
#include "mcpmanager.h"
#include "mcppolicy.h"

#include <QSet>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;
using namespace mcpjson;

namespace {
constexpr int MaxSessions = 64;
constexpr int MaxStreams = 16;

QByteArray rpcError(int code, const QString &message)
{
    return dump(json{{"code", code}, {"message", message.toStdString()}});
}

QByteArray sseEvent(const QByteArray &message)
{
    return "event: message\ndata: " + message + "\n\n";
}
} // namespace

McpLocalGateway::McpLocalGateway(McpManager *manager, QObject *parent) : QObject(parent), m_manager(manager)
{
    m_http.setTokenVariable(u"LLAMA_SHARE_MCP_TOKEN"_s);
    connect(&m_http, &LocalHttpServer::requestReady, this, &McpLocalGateway::handle);
    // Several changes in quick succession are one for the agent.
    m_toolsTimer.setSingleShot(true);
    m_toolsTimer.setInterval(200ms);
    connect(&m_toolsTimer, &QTimer::timeout, this, [this] { notifyAll("notifications/tools/list_changed"); });
    connect(manager, &McpManager::toolsChanged, &m_toolsTimer, qOverload<>(&QTimer::start));
    connect(manager, &McpManager::peersChanged, &m_toolsTimer, qOverload<>(&QTimer::start));
    connect(manager, &McpManager::listChanged, this, [this](const QString &what) {
        notifyAll("notifications/" + what.toLatin1() + "/list_changed");
    });
    m_keepAlive.setInterval(20s);
    connect(&m_keepAlive, &QTimer::timeout, this, [this] {
        for (Session &session : m_sessions) {
            session.streams.removeIf([](const auto &stream) { return !stream; });
            for (const auto &stream : std::as_const(session.streams))
                stream->write(": keep-alive\n\n");
        }
    });
}

McpLocalGateway::~McpLocalGateway()
{
    blockSignals(true);
    close();
}

bool McpLocalGateway::listen(quint16 port, const QByteArray &token)
{
    close();
    m_token = token;
    m_http.setToken(token);
    m_listening = !token.isEmpty() && m_http.listen(port);
    if (m_listening)
        m_keepAlive.start();
    Q_EMIT changed();
    return m_listening;
}

void McpLocalGateway::close()
{
    if (!m_listening)
        return;
    m_listening = false;
    m_keepAlive.stop();
    m_http.close();
    const auto running = std::exchange(m_running, {});
    for (const auto &cancel : running)
        cancel();
    const auto sessions = std::exchange(m_sessions, {});
    for (const Session &session : sessions) {
        for (const auto &stream : session.streams) {
            if (stream)
                stream->finish();
        }
    }
    Q_EMIT changed();
}

QString McpLocalGateway::url() const
{
    return m_listening ? u"http://127.0.0.1:%1/mcp"_s.arg(m_http.port()) : QString();
}

QList<McpLocalGateway::Tool> McpLocalGateway::tools() const
{
    QList<Tool> out;
    const auto add = [&out](McpPeerBridge *peer, const QString &server, const McpTool &tool, const QString &place) {
        Tool entry;
        entry.peer = peer;
        entry.server = server;
        entry.tool = tool.name;
        entry.name = mcppolicy::gatewayName(peer ? peer->peerId().left(8) : QString(), server, tool.name);
        json definition = parse(tool.definition);
        definition["name"] = entry.name.toStdString();
        definition["description"] = (place + tool.description).toStdString();
        definition.erase("_meta");
        entry.definition = dump(definition);
        out.append(entry);
    };
    if (!m_manager->isActive())
        return out;
    for (const McpServerConfig &server : m_manager->servers()) {
        const McpClient *client = m_manager->client(server.id);
        if (client && client->state() == McpClient::State::Ready) {
            for (const McpTool &tool : client->tools())
                add(nullptr, server.id, tool, {});
        }
    }
    for (McpPeerBridge *peer : m_manager->peers()) {
        for (const auto &remote : peer->remoteTools())
            add(peer, remote.server, remote.tool,
                u"[Runs on the other computer \"%1\", not on this one] "_s.arg(peer->peerName()));
    }
    return out;
}

void McpLocalGateway::handle(HttpExchange *exchange)
{
    if (exchange->path() != "/mcp") {
        exchange->respondError(404, u"not_found"_s, u"Only /mcp is available."_s);
        return;
    }
    // A browser always sends an Origin. No website has any business here.
    if (const QByteArray origin = exchange->header("origin"); !origin.isEmpty()) {
        const QUrl url(QString::fromLatin1(origin));
        if (!isLoopbackHost(url.host())) {
            exchange->respondError(403, u"invalid_origin"_s, u"Invalid Origin header."_s);
            return;
        }
    }
    const QByteArray session = exchange->header("mcp-session-id");
    if (!session.isEmpty() && !m_sessions.contains(session)) {
        exchange->respondError(404, u"session_not_found"_s, u"Unknown session. Please initialize again."_s);
        return;
    }
    if (!session.isEmpty())
        m_sessions[session].lastUse.start();

    if (exchange->method() == "POST") {
        handleMessage(exchange, session, exchange->body());
    } else if (exchange->method() == "GET" && !session.isEmpty()) {
        Session &entry = m_sessions[session];
        entry.streams.removeIf([](const auto &stream) { return !stream; });
        if (entry.streams.size() >= MaxStreams) {
            exchange->respondError(429, u"too_many_streams"_s, u"Too many open streams."_s);
            return;
        }
        exchange->begin(200, "text/event-stream");
        exchange->write(": connected\n\n");
        entry.streams.append(exchange);
    } else if (exchange->method() == "DELETE" && !session.isEmpty()) {
        const Session old = m_sessions.take(session);
        for (const auto &stream : old.streams) {
            if (stream)
                stream->finish();
        }
        exchange->respond(200, "application/json", "{}");
    } else {
        exchange->respond(405, "application/json", "{}", "Allow: GET, POST, DELETE\r\n");
    }
}

void McpLocalGateway::sendResult(HttpExchange *exchange, const QByteArray &id, const QByteArray &result, bool isError)
{
    const QByteArray message = "{\"jsonrpc\":\"2.0\",\"id\":" + id + (isError ? ",\"error\":" : ",\"result\":") + result + '}';
    if (exchange->headersSent()) {
        exchange->write(sseEvent(message));
        exchange->finish();
    } else {
        exchange->respond(200, "application/json", message);
    }
}

void McpLocalGateway::handleMessage(HttpExchange *exchange, const QByteArray &session, const QByteArray &body)
{
    const json message = parse(body);
    if (!message.is_object() || text(message, "jsonrpc") != "2.0"_L1) {
        exchange->respond(400, "application/json",
                          "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":" + rpcError(-32700, u"Invalid JSON-RPC message."_s) + '}');
        return;
    }
    const json &idValue = member(message, "id");
    const QString method = text(message, "method");
    const json &paramsValue = member(message, "params");
    const QByteArray params = paramsValue.is_object() ? dump(paramsValue) : QByteArray("{}");
    if (!idValue.is_string() && !idValue.is_number()) {
        if (method == "notifications/cancelled"_L1) {
            const QByteArray key = session + '\n' + dump(member(paramsValue, "requestId"));
            if (const auto cancel = m_running.take(key))
                cancel();
        }
        exchange->respond(202, "application/json", {});
        return;
    }
    const QByteArray id = dump(idValue);
    if (method == "initialize"_L1) {
        initialize(exchange, id, params);
        return;
    }
    if (method == "ping"_L1) {
        sendResult(exchange, id, "{}", false);
        return;
    }
    if (session.isEmpty()) {
        exchange->respond(400, "application/json",
                          "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"error\":"
                              + rpcError(-32600, u"Mcp-Session-Id is missing. Please initialize first."_s) + '}');
        return;
    }
    const QPointer<HttpExchange> target(exchange);
    const Reply reply = [target, id](const QByteArray &result, bool isError) {
        if (target)
            sendResult(target, id, result, isError);
    };
    const auto list = [&](const char *key) {
        collect(method, key, [reply](const QByteArray &result) { reply(result, false); });
    };
    if (method == "tools/list"_L1) {
        QByteArrayList entries;
        const QList<Tool> all = tools();
        for (const Tool &tool : all)
            entries.append(tool.definition);
        reply("{\"tools\":[" + entries.join(',') + "]}", false);
    } else if (method == "tools/call"_L1) {
        callTool(exchange, session, id, params);
    } else if (method == "prompts/list"_L1) {
        list("prompts");
    } else if (method == "prompts/get"_L1) {
        getPrompt(params, reply);
    } else if (method == "resources/list"_L1) {
        list("resources");
    } else if (method == "resources/templates/list"_L1) {
        list("resourceTemplates");
    } else if (method == "resources/read"_L1) {
        readResource(params, reply);
    } else {
        reply(rpcError(-32601, u"Method not supported."_s), true);
    }
}

void McpLocalGateway::initialize(HttpExchange *exchange, const QByteArray &id, const QByteArray &params)
{
    const QStringList versions = McpClient::supportedVersions();
    const QString wanted = text(parse(params), "protocolVersion");
    const QString version = versions.contains(wanted) ? wanted : versions.first();
    if (m_sessions.size() >= MaxSessions) {
        const auto oldest = std::max_element(m_sessions.begin(), m_sessions.end(), [](const auto &a, const auto &b) {
            return a.lastUse.elapsed() < b.lastUse.elapsed();
        });
        m_sessions.erase(oldest);
    }
    const QByteArray session = randomToken();
    m_sessions[session].lastUse.start();
    const json result{
        {"protocolVersion", version.toStdString()},
        {"capabilities", json{{"tools", json{{"listChanged", true}}},
                              {"prompts", json{{"listChanged", true}}},
                              {"resources", json{{"listChanged", true}}}}},
        {"serverInfo", json{{"name", "llama-share"}, {"title", "Llama Share"}, {"version", LLAMASHARE_VERSION}}},
        {"instructions", "Tools of the MCP servers configured in Llama Share. Tools marked as running on the other "
                         "computer only see the files there, not the ones here."}};
    exchange->respond(200, "application/json",
                      "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"result\":" + dump(result) + '}',
                      "Mcp-Session-Id: " + session + "\r\n");
}

void McpLocalGateway::callTool(HttpExchange *exchange, const QByteArray &session, const QByteArray &id,
                               const QByteArray &params)
{
    const json request = parse(params);
    const QString name = text(request, "name");
    const json &argumentsValue = member(request, "arguments");
    const QByteArray arguments = argumentsValue.is_object() ? dump(argumentsValue) : QByteArray("{}");
    const QList<Tool> all = tools();
    const auto tool = std::find_if(all.begin(), all.end(), [&](const Tool &t) { return t.name == name; });
    if (tool == all.end()) {
        sendResult(exchange, id, rpcError(-32602, u"Unknown tool: %1"_s.arg(name.left(100))), true);
        return;
    }
    const QByteArray key = session + '\n' + id;
    if (m_running.contains(key)) {
        sendResult(exchange, id, rpcError(-32600, u"This request ID is already in use."_s), true);
        return;
    }

    const QPointer<HttpExchange> target(exchange);
    const QPointer<McpLocalGateway> guard(this);
    const bool local = !tool->peer;
    const McpClient::Done done = [guard, target, id, key, local](const McpReply &reply) {
        if (guard)
            guard->m_running.remove(key);
        if (!target || !guard)
            return;
        // The model should see what went wrong: an error is a normal tool result for the agent.
        sendResult(target, id,
                   reply.ok ? (local ? mcppolicy::textOnlyResult(reply.result, guard->m_artifacts) : reply.result)
                            : mcppolicy::errorResult(reply.message),
                   false);
    };
    McpClient::Progress progress;
    const json &progressToken = member(member(request, "_meta"), "progressToken");
    if (!progressToken.is_null() && exchange->header("accept").contains("text/event-stream")) {
        exchange->begin(200, "text/event-stream");
        progress = [target, token = dump(progressToken)](const QByteArray &source) {
            json values = parse(source);
            if (!target || !values.is_object())
                return;
            values["progressToken"] = parse(token);
            target->write(sseEvent("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/progress\",\"params\":" + dump(values) + '}'));
        };
    }
    const auto finishCancelled = [target] {
        if (target && target->headersSent())
            target->finish();
        else if (target)
            target->respond(202, "application/json", {});
    };
    if (tool->peer) {
        const QPointer<McpPeerBridge> peer = tool->peer;
        const quint64 call = peer->callRemote(tool->server, tool->tool, arguments, done, progress);
        m_running.insert(key, [peer, call, finishCancelled] {
            if (peer)
                peer->cancelRemote(call);
            finishCancelled();
        });
    } else {
        // Insert first: done may be called before call() returns.
        const auto call = std::make_shared<quint64>(0);
        m_running.insert(key, [manager = QPointer<McpManager>(m_manager), call, finishCancelled] {
            if (manager)
                manager->cancelCall(*call);
            finishCancelled();
        });
        *call = m_manager->call(nullptr, tool->server, tool->tool, arguments, done, progress);
    }
}

void McpLocalGateway::collect(const QString &method, const char *key, std::function<void(const QByteArray &)> done)
{
    struct State {
        json entries = json::array();
        int open = 1;
    };
    const auto state = std::make_shared<State>();
    const auto finished = [state, key, done = std::move(done)] {
        if (--state->open == 0)
            done(dump(json{{key, state->entries}}));
    };
    const bool prompts = qstrcmp(key, "prompts") == 0;
    for (const McpServerConfig &server : m_manager->servers()) {
        McpClient *client = m_manager->client(server.id);
        if (!m_manager->isActive() || !client || client->state() != McpClient::State::Ready
            || !client->hasCapability(prompts ? "prompts" : "resources"))
            continue;
        ++state->open;
        client->request(method, "{}", [this, guard = QPointer<McpLocalGateway>(this), state, finished, key, prompts,
                                       id = server.id](const McpReply &reply) {
            const json result = parse(reply.result);
            if (const json &entries = member(result, key); guard && reply.ok && entries.is_array()) {
                for (json entry : entries) {
                    if (prompts)
                        entry["name"] = mcppolicy::gatewayName({}, id, text(entry, "name")).toStdString();
                    else
                        m_resourceOwners.insert((text(entry, "uri") + text(entry, "uriTemplate")).toUtf8(), id);
                    state->entries.push_back(std::move(entry));
                }
            }
            finished();
        });
    }
    finished();
}

void McpLocalGateway::getPrompt(const QByteArray &params, Reply reply)
{
    const json request = parse(params);
    const QString name = text(request, "name");
    // The names have to be read again, because only the servers know them.
    const auto left = std::make_shared<int>(1);
    const auto found = std::make_shared<bool>(false);
    const auto finished = [left, found, reply] {
        if (--*left == 0 && !*found)
            reply(rpcError(-32602, u"Unknown prompt."_s), true);
    };
    for (const McpServerConfig &server : m_manager->servers()) {
        const QPointer<McpClient> client = m_manager->client(server.id);
        if (!client || client->state() != McpClient::State::Ready || !client->hasCapability("prompts"))
            continue;
        ++*left;
        client->request(u"prompts/list"_s, "{}", [=, id = server.id](const McpReply &list) {
            const json result = parse(list.result);
            const json &prompts = member(result, "prompts");
            for (const json &entry : prompts.is_array() ? prompts : json::array()) {
                const QString original = text(entry, "name");
                if (*found || !client || mcppolicy::gatewayName({}, id, original) != name)
                    continue;
                *found = true;
                json target = request;
                target["name"] = original.toStdString();
                target.erase("_meta");
                client->request(u"prompts/get"_s, dump(target), [reply](const McpReply &answer) {
                    reply(answer.ok ? answer.result : rpcError(answer.code, answer.message), !answer.ok);
                });
            }
            finished();
        });
    }
    finished();
}

void McpLocalGateway::readResource(const QByteArray &params, Reply reply)
{
    const json request = parse(params);
    const QByteArray uri = text(request, "uri").toUtf8();
    QString owner = m_resourceOwners.value(uri);
    if (owner.isEmpty()) { // from a template: the fixed beginning decides
        qsizetype best = 0;
        for (auto it = m_resourceOwners.cbegin(); it != m_resourceOwners.cend(); ++it) {
            const qsizetype brace = it.key().indexOf('{');
            if (brace > best && uri.startsWith(it.key().left(brace))) {
                best = brace;
                owner = it.value();
            }
        }
    }
    McpClient *client = m_manager->client(owner);
    if (!client || client->state() != McpClient::State::Ready) {
        reply(rpcError(-32002, u"Unknown resource. Please list the resources first."_s), true);
        return;
    }
    client->request(u"resources/read"_s, dump(json{{"uri", uri.toStdString()}}), [reply](const McpReply &answer) {
        reply(answer.ok ? answer.result : rpcError(answer.code, answer.message), !answer.ok);
    });
}

void McpLocalGateway::notifyAll(const QByteArray &method)
{
    for (const Session &session : std::as_const(m_sessions)) {
        // One stream per session is enough, otherwise the agent would receive the message several times.
        for (const auto &stream : session.streams) {
            if (stream) {
                stream->write(sseEvent("{\"jsonrpc\":\"2.0\",\"method\":\"" + method + "\"}"));
                break;
            }
        }
    }
    Q_EMIT changed();
}
