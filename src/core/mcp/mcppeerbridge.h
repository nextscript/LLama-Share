#pragma once

#include "mcpclient.h"
#include "peerlink.h"

#include <QObject>
#include <QPointer>
#include <QSet>

class McpManager;

// Offers approved local tools to the other side of a connection and makes its tools available here.
// Works the same in both directions. Only tool metadata, arguments and results are transferred, never
// commands, addresses or credentials. The owner checks every call again.
//
// Wire format on the channel llamashare.mcp.v1 (big-endian): u8 version = 1 | u8 flags, bit 0 = last
// part | u32 message ID | part of a JSON object. This is internal to Llama Share, no MCP transport.
//   tools    {tools: [{server, confirm, definition}]}     replaces the previous list
//   call     {id, server, tool, arguments}
//   result   {id, result}        error {id, code, message}
//   progress {id, params}        cancel {id}
class McpPeerBridge : public QObject
{
    Q_OBJECT
public:
    struct RemoteTool {
        QString server;
        McpTool tool;
        bool confirm = false;           // the owner confirms every call
    };

    McpPeerBridge(McpManager *manager, const QString &peerId, QObject *parent = nullptr);
    ~McpPeerBridge() override;

    QString peerId() const { return m_peerId; }
    QString peerName() const { return m_peerName; }
    void setPeerName(const QString &name) { m_peerName = name; }

    void attach(PeerLink *link);
    void detach();
    bool isAttached() const { return m_link; }

    // What the peer may use in addition to the owner's approval of the tool itself.
    void setAllowedTools(const QSet<QString> &toolIds);
    void setAllowAllShared(bool allow);
    bool mayUse(const QString &server, const QString &tool) const;

    const QList<RemoteTool> &remoteTools() const { return m_remoteTools; }
    quint64 callRemote(const QString &server, const QString &tool, const QByteArray &arguments,
                       McpClient::Done done, McpClient::Progress progress = {});
    void cancelRemote(quint64 id);

Q_SIGNALS:
    void changed();

private:
    friend class McpManager;
    struct Outgoing {
        quint32 id = 0;
        QByteArray data;
        qsizetype sent = 0;
    };
    struct RemoteCall {
        McpClient::Done done;
        McpClient::Progress progress;
    };

    void offerTools();
    void post(const QByteArray &message);
    void pump();
    void receiveFrame(const QByteArray &frame);
    void receiveMessage(const QByteArray &data);

    McpManager *m_manager;
    QString m_peerId;
    QString m_peerName;
    QPointer<PeerLink> m_link;
    QSet<QString> m_allowed;
    bool m_allowAllShared = false;
    QByteArray m_offered;
    QList<RemoteTool> m_remoteTools;
    QHash<quint64, RemoteCall> m_remoteCalls;       // calls from here to the peer
    QHash<quint64, quint64> m_localCalls;           // the peer's call ID → call in the manager
    quint64 m_nextCall = 1;
    quint32 m_nextMessage = 1;
    QList<Outgoing> m_outgoing;
    QHash<quint32, QByteArray> m_incoming;
    qsizetype m_incomingBytes = 0;
};
