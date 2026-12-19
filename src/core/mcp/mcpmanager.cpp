#include "mcpmanager.h"

#include "mcppeerbridge.h"
#include "mcppolicy.h"

#include <algorithm>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

McpManager::McpManager(QObject *parent) : QObject(parent) {}

McpManager::~McpManager()
{
    blockSignals(true);
    m_calls.clear();
    for (McpPeerBridge *peer : std::as_const(m_peers))
        peer->m_manager = nullptr;
}

void McpManager::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    for (const McpServerConfig &server : std::as_const(m_servers)) {
        if (active && server.enabled)
            m_clients[server.id]->open();
        else if (!active)
            closeServer(server.id);
    }
    Q_EMIT toolsChanged();
    Q_EMIT changed();
}

void McpManager::setServers(const QList<McpServerConfig> &servers)
{
    const QStringList old = m_clients.keys();
    for (const QString &id : old) {
        closeServer(id);
        m_clients.take(id)->deleteLater();
    }
    m_servers = servers;
    for (const McpServerConfig &server : servers) {
        McpClient *client = createClient(server);
        if (m_active && server.enabled)
            client->open();
    }
    Q_EMIT toolsChanged();
    Q_EMIT changed();
}

const McpServerConfig *McpManager::server(const QString &id) const
{
    const auto it = std::find_if(m_servers.begin(), m_servers.end(), [&](const auto &s) { return s.id == id; });
    return it == m_servers.end() ? nullptr : &*it;
}

McpClient *McpManager::createClient(const McpServerConfig &config)
{
    auto *client = new McpClient(config, this);
    const QString id = config.id;
    m_clients.insert(id, client);
    connect(client, &McpClient::stateChanged, this, [this, client, id] {
        if (client->state() == McpClient::State::Failed && m_retries.contains(id))
            retryLater(id);
        else if (client->state() == McpClient::State::Ready)
            m_retries.insert(id, 0); // only what has worked before is retried
        Q_EMIT changed();
    });
    connect(client, &McpClient::toolsChanged, this, [this] {
        enforceApprovals();
        Q_EMIT toolsChanged();
        Q_EMIT changed();
    });
    connect(client, &McpClient::listChanged, this, &McpManager::listChanged);
    return client;
}

void McpManager::retryLater(const QString &id)
{
    int &attempt = m_retries[id];
    if (++attempt > 5)
        return;
    QTimer::singleShot(5s * (1 << (attempt - 1)), this, [this, id, client = QPointer<McpClient>(m_clients.value(id))] {
        const McpServerConfig *config = server(id);
        if (m_active && client && config && config->enabled && client->state() == McpClient::State::Failed)
            client->open();
    });
}

// Ends the server's connections, including those of the peers. Running calls end with an error.
void McpManager::closeServer(const QString &id)
{
    m_retries.remove(id);
    const QList<quint64> calls = m_calls.keys();
    for (const quint64 call : calls) {
        if (const auto it = m_calls.constFind(call); it != m_calls.cend() && it->server == id) {
            if (it->client)
                it->client->cancel(it->request);
            finishCall(call, {false, {}, -32000, u"The server was disconnected."_s});
        }
    }
    m_peerClients.removeIf([&id](const auto &it) {
        if (it.key().second != id)
            return false;
        it.value()->disconnect();
        it.value()->deleteLater();
        return true;
    });
    if (McpClient *client = m_clients.value(id))
        client->close();
}

void McpManager::putServer(const McpServerConfig &config)
{
    const auto it = std::find_if(m_servers.begin(), m_servers.end(), [&](const auto &s) { return s.id == config.id; });
    if (it != m_servers.end()) {
        closeServer(config.id);
        McpClient *old = m_clients.take(config.id);
        old->disconnect(this);
        old->deleteLater();
        *it = config;
    } else {
        m_servers.append(config);
    }
    McpClient *client = createClient(config);
    if (m_active && config.enabled)
        client->open();
    Q_EMIT configChanged();
    Q_EMIT toolsChanged();
    Q_EMIT changed();
}

void McpManager::removeServer(const QString &id)
{
    if (!server(id))
        return;
    closeServer(id);
    McpClient *client = m_clients.take(id);
    client->disconnect(this);
    client->deleteLater();
    m_servers.removeIf([&id](const auto &s) { return s.id == id; });
    Q_EMIT configChanged();
    Q_EMIT toolsChanged();
    Q_EMIT changed();
}

void McpManager::setEnabled(const QString &id, bool enabled)
{
    for (McpServerConfig &config : m_servers) {
        if (config.id != id || config.enabled == enabled)
            continue;
        config.enabled = enabled;
        if (!enabled)
            closeServer(id);
        else if (m_active)
            m_clients[id]->open();
        Q_EMIT configChanged();
        Q_EMIT toolsChanged();
        Q_EMIT changed();
    }
}

void McpManager::reconnect(const QString &id)
{
    const McpServerConfig *config = server(id);
    if (!config || !config->enabled || !m_active)
        return;
    closeServer(id);
    m_clients[id]->open();
}

void McpManager::setShare(const QString &serverId, const QString &tool, std::optional<McpShare> share)
{
    for (McpServerConfig &config : m_servers) {
        if (config.id != serverId)
            continue;
        if (share)
            config.share.insert(tool, *share);
        else
            config.share.remove(tool);
        enforceApprovals();
        Q_EMIT configChanged();
        Q_EMIT toolsChanged();
        Q_EMIT changed();
    }
}

int McpManager::readyServers() const
{
    return int(std::count_if(m_clients.begin(), m_clients.end(),
                             [](const McpClient *c) { return c->state() == McpClient::State::Ready; }));
}

const McpTool *McpManager::findTool(const QString &serverId, const QString &tool) const
{
    const McpClient *owner = m_clients.value(serverId);
    if (!owner || owner->state() != McpClient::State::Ready)
        return nullptr;
    const auto it = std::find_if(owner->tools().begin(), owner->tools().end(), [&](const auto &t) { return t.name == tool; });
    return it == owner->tools().end() ? nullptr : &*it;
}

std::optional<McpShare> McpManager::shareOf(const QString &serverId, const QString &tool) const
{
    const McpServerConfig *config = server(serverId);
    if (!config || !config->share.contains(tool))
        return std::nullopt;
    return config->share[tool];
}

quint64 McpManager::call(McpPeerBridge *peer, const QString &serverId, const QString &tool,
                         const QByteArray &arguments, McpClient::Done done, McpClient::Progress progress)
{
    const quint64 id = m_nextCall++;
    const auto refuse = [&](int code, const QString &message) {
        QMetaObject::invokeMethod(this, [done, code, message] { done({false, {}, code, message}); },
                                  Qt::QueuedConnection);
        return id;
    };
    const McpTool *known = m_active ? findTool(serverId, tool) : nullptr;
    // A peer does not learn whether a tool exists that it must not use.
    if (!known || (peer && !peer->mayUse(serverId, tool)))
        return refuse(-32602, u"This tool is not available."_s);
    if (const QString problem = mcppolicy::checkArguments(known->inputSchema, arguments); !problem.isEmpty())
        return refuse(-32602, problem);
    const auto own = std::count_if(m_calls.begin(), m_calls.end(), [peer](const Call &c) { return c.peer == peer; });
    if (m_calls.size() >= MaxCalls || (peer && own >= MaxCallsPerPeer))
        return refuse(-32000, u"Too many tool calls at the same time."_s);

    Call call;
    call.peer = peer;
    call.server = serverId;
    call.tool = tool;
    call.arguments = arguments;
    call.done = std::move(done);
    call.progress = std::move(progress);
    call.clock.start();
    call.confirming = peer && shareOf(serverId, tool) == McpShare::Ask;
    m_calls.insert(id, call);
    if (!call.confirming) {
        startCall(id);
        return id;
    }
    QTimer::singleShot(ConfirmationSeconds * 1000, this, [this, id] {
        if (const auto it = m_calls.constFind(id); it != m_calls.cend() && it->confirming)
            finishCall(id, {false, {}, -32000, u"Nobody confirmed the call in time."_s});
    });
    const Confirmation confirmation{id, peer->peerName(), serverId, tool, arguments};
    QMetaObject::invokeMethod(this, [this, confirmation] {
        if (m_calls.contains(confirmation.id))
            Q_EMIT confirmationNeeded(confirmation);
    }, Qt::QueuedConnection);
    return id;
}

void McpManager::answerConfirmation(quint64 id, bool allow)
{
    const auto it = m_calls.find(id);
    if (it == m_calls.end() || !it->confirming)
        return;
    if (!allow) {
        finishCall(id, {false, {}, -32000, u"The owner of the tool has declined the call."_s});
        return;
    }
    it->confirming = false;
    Q_EMIT confirmationClosed(id);
    startCall(id);
}

void McpManager::startCall(quint64 id)
{
    Call &call = m_calls[id];
    if (!call.peer) {
        call.client = m_clients.value(call.server);
        runCall(id);
        return;
    }
    McpClient *&client = m_peerClients[{call.peer, call.server}];
    if (client && client->state() == McpClient::State::Failed) {
        client->disconnect();
        client->deleteLater();
        client = nullptr;
    }
    if (!client)
        client = new McpClient(*server(call.server), this);
    call.client = client;
    if (client->state() == McpClient::State::Ready) {
        runCall(id);
        return;
    }
    connect(client, &McpClient::stateChanged, this, [this, id, client] {
        const auto it = m_calls.constFind(id);
        if (it == m_calls.cend() || it->client != client || it->request != 0)
            return;
        if (client->state() == McpClient::State::Ready)
            runCall(id);
        else if (client->state() == McpClient::State::Failed)
            finishCall(id, {false, {}, -32000, client->error()});
    });
    client->open();
}

void McpManager::runCall(quint64 id)
{
    Call &call = m_calls[id];
    McpClient *client = call.client;
    McpClient::Progress progress;
    if (call.progress) {
        progress = [this, id](const QByteArray &params) {
            if (const auto it = m_calls.constFind(id); it != m_calls.cend() && it->progress) {
                const auto forward = it->progress;
                forward(params);
            }
        };
    }
    const quint64 request = client->callTool(call.tool, call.arguments,
                                             [this, id](const McpReply &reply) { finishCall(id, reply); },
                                             std::move(progress));
    if (const auto it = m_calls.find(id); it != m_calls.end())
        it->request = request;
}

void McpManager::finishCall(quint64 id, const McpReply &source)
{
    const auto it = m_calls.constFind(id);
    if (it == m_calls.cend())
        return;
    const Call call = *it;
    m_calls.erase(it);
    if (call.confirming)
        Q_EMIT confirmationClosed(id);
    m_lastCalls.insert(toolId(call.server, call.tool),
                       {QDateTime::currentDateTime(), source.ok, call.clock.elapsed(), source.message});
    McpReply reply = source;
    if (call.peer && !reply.ok && call.request == 0 && !call.confirming)
        reply.message = u"The server is currently not available."_s; // details may contain local paths
    call.done(reply);
    Q_EMIT changed();
}

void McpManager::cancelCall(quint64 id)
{
    const auto it = m_calls.constFind(id);
    if (it == m_calls.cend())
        return;
    const Call call = *it;
    m_calls.erase(it);
    if (call.client && call.request)
        call.client->cancel(call.request);
    if (call.confirming)
        Q_EMIT confirmationClosed(id);
}

// After a change of approvals: running calls that are no longer allowed end immediately.
void McpManager::enforceApprovals()
{
    const QList<quint64> ids = m_calls.keys();
    for (const quint64 id : ids) {
        const auto it = m_calls.constFind(id);
        if (it == m_calls.cend() || !it->peer || it->peer->mayUse(it->server, it->tool))
            continue;
        if (it->client && it->request)
            it->client->cancel(it->request);
        finishCall(id, {false, {}, -32000, u"The owner has withdrawn the tool."_s});
    }
}

void McpManager::addPeer(McpPeerBridge *peer)
{
    m_peers.append(peer);
}

void McpManager::removePeer(McpPeerBridge *peer)
{
    dropPeerCalls(peer);
    m_peers.removeAll(peer);
    Q_EMIT peersChanged();
}

void McpManager::dropPeerCalls(McpPeerBridge *peer)
{
    const QList<quint64> ids = m_calls.keys();
    for (const quint64 id : ids) {
        if (m_calls.value(id).peer == peer)
            cancelCall(id);
    }
    m_peerClients.removeIf([peer](const auto &it) {
        if (it.key().first != peer)
            return false;
        it.value()->disconnect();
        it.value()->deleteLater();
        return true;
    });
}
