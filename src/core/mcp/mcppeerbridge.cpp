#include "mcppeerbridge.h"

#include "mcpjson.h"
#include "mcpmanager.h"
#include "mcppolicy.h"
#include "protocol.h"

#include <QtEndian>

using namespace Qt::StringLiterals;
using namespace mcpjson;

namespace {
constexpr char Version = 1;
constexpr char LastPart = 1;
constexpr qsizetype Header = 6;
constexpr qsizetype MaxMessage = 8 * 1024 * 1024;
constexpr qsizetype MaxIncoming = 16 * 1024 * 1024;
constexpr int MaxOpenMessages = 32;
constexpr int MaxRemoteTools = 500;

QString channel()
{
    return QLatin1String(protocol::McpChannel);
}
} // namespace

McpPeerBridge::McpPeerBridge(McpManager *manager, const QString &peerId, QObject *parent)
    : QObject(parent), m_manager(manager), m_peerId(peerId), m_peerName(peerId)
{
    manager->addPeer(this);
    connect(manager, &McpManager::toolsChanged, this, &McpPeerBridge::offerTools);
}

McpPeerBridge::~McpPeerBridge()
{
    blockSignals(true);
    detach();
    if (m_manager)
        m_manager->removePeer(this);
}

void McpPeerBridge::attach(PeerLink *link)
{
    detach();
    m_link = link;
    connect(link, &PeerLink::channelMessage, this, [this](const QString &label, const QByteArray &data) {
        if (label == channel())
            receiveFrame(data);
    });
    connect(link, &PeerLink::channelWritable, this, [this](const QString &label) {
        if (label == channel())
            pump();
    });
    offerTools();
    Q_EMIT changed();
}

void McpPeerBridge::detach()
{
    if (!m_link && m_remoteTools.isEmpty())
        return;
    if (m_link)
        m_link->disconnect(this);
    m_link = nullptr;
    m_offered.clear();
    m_outgoing.clear();
    m_incoming.clear();
    m_incomingBytes = 0;
    m_localCalls.clear();
    m_remoteTools.clear();
    if (m_manager)
        m_manager->dropPeerCalls(this);
    const auto calls = std::exchange(m_remoteCalls, {});
    for (const RemoteCall &call : calls)
        call.done({false, {}, -32000, u"The connection to the device running this tool was lost. "
                                      "It is not known whether the call was completed."_s});
    if (m_manager)
        Q_EMIT m_manager->peersChanged();
    Q_EMIT changed();
}

void McpPeerBridge::setAllowedTools(const QSet<QString> &toolIds)
{
    m_allowed = toolIds;
    if (m_manager)
        m_manager->enforceApprovals();
    offerTools();
}

void McpPeerBridge::setAllowAllShared(bool allow)
{
    m_allowAllShared = allow;
    if (m_manager)
        m_manager->enforceApprovals();
    offerTools();
}

bool McpPeerBridge::mayUse(const QString &server, const QString &tool) const
{
    return m_manager && m_manager->isActive() && m_manager->shareOf(server, tool) && m_manager->findTool(server, tool)
           && (m_allowAllShared || m_allowed.contains(McpManager::toolId(server, tool)));
}

void McpPeerBridge::offerTools()
{
    if (!m_link || !m_manager)
        return;
    json tools = json::array();
    for (const McpServerConfig &server : m_manager->servers()) {
        const McpClient *client = m_manager->client(server.id);
        if (!client || client->state() != McpClient::State::Ready)
            continue;
        for (const McpTool &tool : client->tools()) {
            if (!mayUse(server.id, tool.name))
                continue;
            const json source = parse(tool.definition);
            json definition;
            for (const char *key : {"name", "title", "description", "inputSchema", "outputSchema", "annotations"}) {
                if (source.contains(key))
                    definition[key] = source[key];
            }
            tools.push_back(json{{"server", server.id.toStdString()},
                                 {"confirm", server.share[tool.name] == McpShare::Ask},
                                 {"definition", std::move(definition)}});
        }
    }
    const QByteArray message = dump(json{{"t", "tools"}, {"tools", std::move(tools)}});
    if (message == m_offered)
        return;
    m_offered = message;
    post(message);
}

void McpPeerBridge::post(const QByteArray &message)
{
    if (!m_link)
        return;
    m_outgoing.append({m_nextMessage++, message, 0});
    pump();
}

void McpPeerBridge::pump()
{
    // One part per message in turn, so that a large result does not hold up the others.
    while (m_link && !m_outgoing.isEmpty() && m_link->canSendOn(channel())) {
        Outgoing next = m_outgoing.takeFirst();
        const QByteArray part = next.data.mid(next.sent, protocol::ChunkSize);
        next.sent += part.size();
        const bool last = next.sent >= next.data.size();
        QByteArray frame(Header, '\0');
        frame[0] = Version;
        frame[1] = last ? LastPart : 0;
        qToBigEndian(next.id, frame.data() + 2);
        m_link->sendOn(channel(), frame + part);
        if (!last)
            m_outgoing.append(next);
    }
}

void McpPeerBridge::receiveFrame(const QByteArray &frame)
{
    if (frame.size() < Header || frame[0] != Version)
        return;
    const quint32 id = qFromBigEndian<quint32>(frame.constData() + 2);
    const bool known = m_incoming.contains(id);
    if (!known && m_incoming.size() >= MaxOpenMessages) {
        detach(); // does not keep to the protocol
        return;
    }
    QByteArray &data = m_incoming[id];
    data += frame.sliced(Header);
    m_incomingBytes += frame.size() - Header;
    if (data.size() > MaxMessage || m_incomingBytes > MaxIncoming) {
        detach();
        return;
    }
    if (frame[1] & LastPart) {
        const QByteArray message = m_incoming.take(id);
        m_incomingBytes -= message.size();
        receiveMessage(message);
    }
}

void McpPeerBridge::receiveMessage(const QByteArray &data)
{
    const json message = parse(data);
    const QString type = text(message, "t");
    const json &idValue = member(message, "id");
    const quint64 id = idValue.is_number_unsigned() ? idValue.get<quint64>() : 0;

    if (type == "tools"_L1) {
        m_remoteTools.clear();
        if (const json &tools = member(message, "tools"); tools.is_array()) {
            for (const json &entry : tools) {
                RemoteTool tool;
                tool.server = text(entry, "server");
                tool.confirm = member(entry, "confirm") == true;
                if (McpServerConfig::isValidId(tool.server) && m_remoteTools.size() < MaxRemoteTools
                    && McpTool::parse(dump(member(entry, "definition")), &tool.tool))
                    m_remoteTools.append(tool);
            }
        }
        if (m_manager)
            Q_EMIT m_manager->peersChanged();
        Q_EMIT changed();
    } else if (type == "call"_L1) {
        if (id == 0 || m_localCalls.contains(id) || !m_manager)
            return;
        const json &arguments = member(message, "arguments");
        const QPointer<McpPeerBridge> guard(this);
        const auto isCurrent = [guard, id, link = m_link] {
            return guard && guard->m_link && guard->m_link == link && guard->m_localCalls.contains(id);
        };
        m_localCalls.insert(id, 0);
        const quint64 call = m_manager->call(
            this, text(message, "server"), text(message, "tool"),
            arguments.is_object() ? dump(arguments) : QByteArray("{}"),
            [this, id, isCurrent](const McpReply &reply) {
                if (!isCurrent())
                    return; // the result belongs to an old connection
                m_localCalls.remove(id);
                const QByteArray result = reply.ok ? mcppolicy::textOnlyResult(reply.result, {}) : QByteArray();
                if (reply.ok && result.size() < MaxMessage - 1024)
                    post("{\"t\":\"result\",\"id\":" + QByteArray::number(id) + ",\"result\":" + result + '}');
                else
                    post(dump(json{{"t", "error"},
                                   {"id", id},
                                   {"code", reply.ok ? -32000 : reply.code},
                                   {"message", reply.ok ? "The result is too large." : reply.message.toStdString()}}));
            },
            [this, id, isCurrent](const QByteArray &params) {
                if (isCurrent())
                    post("{\"t\":\"progress\",\"id\":" + QByteArray::number(id) + ",\"params\":" + params + '}');
            });
        if (const auto it = m_localCalls.find(id); it != m_localCalls.end())
            *it = call;
    } else if (type == "cancel"_L1) {
        if (const quint64 call = m_localCalls.take(id); call && m_manager)
            m_manager->cancelCall(call);
    } else if (type == "result"_L1 || type == "error"_L1) {
        const auto it = m_remoteCalls.constFind(id);
        if (it == m_remoteCalls.cend())
            return;
        const auto done = it->done;
        m_remoteCalls.erase(it);
        if (type == "result"_L1) {
            // Do not rely on the peer having removed binary data.
            done({true, mcppolicy::textOnlyResult(dump(member(message, "result")), {}), 0, {}});
        } else {
            const json &code = member(message, "code");
            done({false, {}, code.is_number_integer() ? code.get<int>() : -32000, text(message, "message").left(2000)});
        }
    } else if (type == "progress"_L1) {
        if (const auto it = m_remoteCalls.constFind(id); it != m_remoteCalls.cend() && it->progress) {
            const auto progress = it->progress;
            progress(dump(member(message, "params")));
        }
    }
}

quint64 McpPeerBridge::callRemote(const QString &server, const QString &tool, const QByteArray &arguments,
                                  McpClient::Done done, McpClient::Progress progress)
{
    const quint64 id = m_nextCall++;
    if (!m_link) {
        QMetaObject::invokeMethod(this, [done] {
            done({false, {}, -32000, u"The device running this tool is not connected."_s});
        }, Qt::QueuedConnection);
        return id;
    }
    m_remoteCalls.insert(id, {std::move(done), std::move(progress)});
    post("{\"t\":\"call\",\"id\":" + QByteArray::number(id) + ",\"server\":" + dump(string(server))
         + ",\"tool\":" + dump(string(tool)) + ",\"arguments\":" + arguments + '}');
    return id;
}

void McpPeerBridge::cancelRemote(quint64 id)
{
    if (m_remoteCalls.remove(id))
        post("{\"t\":\"cancel\",\"id\":" + QByteArray::number(id) + '}');
}
