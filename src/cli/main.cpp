// Host and client without a UI: for acceptance tests and computers without a desktop.
#include "agentconfig.h"
#include "clientsession.h"
#include "hostsession.h"
#include "mcplocalgateway.h"
#include "mcpmanager.h"
#include "transfermanager.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHostInfo>
#include <QTimer>

#include <algorithm>
#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

void print(const QString &text)
{
    std::printf("%s\n", text.toUtf8().constData());
    std::fflush(stdout);
}

QString pathName(PeerLink::Path path)
{
    switch (path) {
    case PeerLink::Path::Direct: return QStringLiteral("Direct · WebRTC");
    case PeerLink::Path::Relay: return QStringLiteral("Via TURN");
    default: return QStringLiteral("Determining path");
    }
}

void printStatus(const QString &line)
{
    static QString last;
    if (line != last)
        print(last = line);
}

// Files only move if this was asked for on the command line.
struct FileOptions {
    QStringList send;
    QString acceptFolder;       // empty = decline everything

    void apply(TransferManager *transfers) const
    {
        if (!acceptFolder.isEmpty())
            transfers->setFolder(acceptFolder);
        QObject::connect(transfers, &TransferManager::offerReceived, transfers, [transfers, accept = !acceptFolder.isEmpty()](quint64 key) {
            const auto offer = transfers->transfer(key);
            print(QStringLiteral("File from %1: %2 (%3 bytes), %4").arg(offer.peerName, offer.name, QString::number(offer.size),
                                                                      accept ? QStringLiteral("accepted") : QStringLiteral("declined")));
            if (accept)
                transfers->accept(key);
            else
                transfers->reject(key);
        }, Qt::QueuedConnection);
        // Every device receives the files once, also if it reconnects.
        QObject::connect(transfers, &TransferManager::peersChanged, transfers, [transfers, files = send, served = QSet<QString>()]() mutable {
            const auto peers = transfers->peers();
            for (const auto &peer : peers) {
                if (files.isEmpty() || served.contains(peer.id))
                    continue;
                served.insert(peer.id);
                if (const QString error = transfers->sendFiles(peer.id, files); !error.isEmpty())
                    print(QStringLiteral("Notice: ") + error);
            }
        }, Qt::QueuedConnection);
        QObject::connect(transfers, &TransferManager::changed, transfers, [transfers, reported = QSet<quint64>()]() mutable {
            const auto all = transfers->transfers();
            for (const auto &t : all) {
                if (!t.finished() || reported.contains(t.key))
                    continue;
                reported.insert(t.key);
                const bool ok = t.state == TransferManager::State::Completed;
                print(QStringLiteral("File %1 %2: %3").arg(t.name, t.outgoing ? QStringLiteral("sent") : QStringLiteral("received"),
                                                          ok ? QStringLiteral("complete, SHA-256 verified")
                                                             : t.error.isEmpty() ? QStringLiteral("not transferred") : t.error));
            }
        });
    }
};

// Connects the servers of a configuration file and lists their tools. With a port, it offers them
// to local agents until it is ended.
int runMcp(QCoreApplication &app, const QString &path, int gatewayPort)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        print(QStringLiteral("The configuration cannot be read: ") + file.errorString());
        return 2;
    }
    QString error;
    QList<McpServerConfig> servers = mcpconfig::import(file.readAll(), &error);
    if (!error.isEmpty() || servers.isEmpty()) {
        print(error.isEmpty() ? QStringLiteral("The configuration contains no servers.") : error);
        return 2;
    }
    for (McpServerConfig &server : servers)
        server.enabled = true; // naming the file on the command line is the approval
    McpManager manager;
    manager.setServers(servers);
    McpLocalGateway gateway(&manager);
    if (gatewayPort >= 0) {
        const QByteArray token = qgetenv(agentconfig::McpTokenVariable);
        if (!isValidGuestKey(token)) {
            print(QStringLiteral("Set %1 to a token of your choice (A-Z a-z 0-9 _ -).").arg(QLatin1String(agentconfig::McpTokenVariable)));
            return 2;
        }
        if (!gateway.listen(quint16(gatewayPort), token)) {
            print(QStringLiteral("The MCP port cannot be opened: ") + gateway.errorString());
            return 1;
        }
        print(QStringLiteral("MCP: ") + gateway.url());
    }
    QSet<QString> reported;
    bool failed = false;
    const auto report = [&] {
        for (const McpServerConfig &server : manager.servers()) {
            const McpClient *client = manager.client(server.id);
            if (!client || reported.contains(server.id))
                continue;
            if (client->state() == McpClient::State::Ready) {
                print(QStringLiteral("%1: %2, protocol %3, %4 tools").arg(server.id, client->serverName(), client->protocolVersion())
                          .arg(client->tools().size()));
                for (const McpTool &tool : client->tools())
                    print(QStringLiteral("  ") + tool.name);
            } else if (client->state() == McpClient::State::Failed) {
                failed = true;
                print(QStringLiteral("%1: %2").arg(server.id, client->error()));
            } else {
                continue;
            }
            reported.insert(server.id);
        }
        if (gatewayPort < 0 && reported.size() == manager.servers().size())
            app.exit(failed ? 1 : 0);
    };
    QObject::connect(&manager, &McpManager::changed, &app, report);
    QTimer::singleShot(0, &app, [&] {
        manager.setActive(true);
        report();
    });
    return app.exec();
}

int runHost(QCoreApplication &app, HostConfig config, const QString &wantedModel, const FileOptions &files)
{
    LlamaServer probe;
    HostSession session;
    files.apply(session.transfers());
    bool invited = false;
    QObject::connect(&session, &HostSession::notice, &app,
                     [](const QString &text) { print(QStringLiteral("Notice: ") + text); });
    QObject::connect(&session, &HostSession::invitationReady, &app,
                     [](const QString &link) { print(QStringLiteral("Invitation: ") + link); });
    QObject::connect(&session, &HostSession::changed, &app, [&] {
        if (session.state() == HostSession::State::Idle) {
            app.exit(1);
            return;
        }
        // As long as there is room, an invitation should always be open.
        const bool wantsInvite = session.state() == HostSession::State::Active && session.signalingOnline()
                                 && session.usedSlots() < session.maxGuests() && session.invitations().isEmpty();
        if (wantsInvite && !invited)
            QMetaObject::invokeMethod(&session, &HostSession::requestInvitation, Qt::QueuedConnection);
        invited = wantsInvite;
        QStringList guests;
        for (const GuestContext *context : session.guests()) {
            QString entry = context->name() + QStringLiteral(" (") + context->shortId() + QStringLiteral(") · ");
            switch (context->state()) {
            case GuestContext::State::Connecting: entry += QStringLiteral("connecting"); break;
            case GuestContext::State::Connected: entry += pathName(context->path()); break;
            case GuestContext::State::Reconnecting: entry += QStringLiteral("reconnecting"); break;
            case GuestContext::State::Disconnected: entry += QStringLiteral("disconnected"); break;
            }
            guests.append(entry);
        }
        const QString guest = guests.isEmpty() ? QStringLiteral("no guest") : guests.join(QStringLiteral(", "));
        printStatus(QStringLiteral("Status: %1 | server %2 | active %3 | waiting %4")
                        .arg(guest,
                             session.serverReachable() ? QStringLiteral("ok")
                                                       : QStringLiteral("unreachable"),
                             QString::number(session.activeRequests()),
                             QString::number(session.waitingRequests())));
    });

    probe.configure(config.serverUrl, config.apiKey);
    probe.fetchModels([&](const QList<LlamaModel> &models, const QString &error) {
        const auto it = std::find_if(models.begin(), models.end(), [&](const LlamaModel &m) {
            return wantedModel.isEmpty() || m.id == wantedModel;
        });
        if (it == models.end()) {
            print(error.isEmpty() ? QStringLiteral("This model is not loaded on the server.") : error);
            app.exit(1);
            return;
        }
        const LlamaModel model = *it;
        probe.fetchProps(model.id, [&, model](int context, int slotCount) {
            config.model = model.id;
            config.limits.setContext(context > 0 ? context : model.contextTokens);
            if (slotCount > 0) // more requests than slots would only wait inside llama-server
                config.limits.maxActive = qMin(config.limits.maxActive, slotCount);
            print(QStringLiteral("Model: %1 (context %2, output %3)")
                      .arg(model.id, QString::number(config.limits.contextTokens),
                           QString::number(config.limits.maxOutputTokens)));
            session.start(config);
        });
    });
    return app.exec();
}

int runClient(QCoreApplication &app, const ClientConfig &config, const FileOptions &files)
{
    ClientSession session;
    files.apply(session.transfers());
    bool announced = false;
    QObject::connect(&session, &ClientSession::changed, &app, [&] {
        if (session.state() == ClientSession::State::Connecting)
            return;
        if (session.state() == ClientSession::State::Reconnecting) {
            printStatus(QStringLiteral("Status: reconnecting, attempt %1").arg(session.reconnectAttempt()));
            return;
        }
        if (session.state() != ClientSession::State::Connected) {
            print(QStringLiteral("Ended: ") + session.reason());
            app.exit(1);
            return;
        }
        if (!std::exchange(announced, true)) {
            print(QStringLiteral("Model: ") + session.model());
            print(QStringLiteral("API: ") + session.apiUrl());
            print(agentconfig::powerShellTokenCommand(session.token()));
            const agentconfig::Provider provider{session.apiUrl(), session.model(),
                                                 session.contextTokens(), session.maxOutputTokens()};
            print(QStringLiteral("--- Pi: ~/.pi/agent/models.json\n") + agentconfig::pi(provider));
            print(QStringLiteral("--- Oh My Pi: ~/.omp/agent/models.yml\n") + agentconfig::ohMyPi(provider));
        }
        printStatus(QStringLiteral("Status: ") + pathName(session.path()));
    });
    // Start only inside the event loop, so that app.exit() also works for immediate errors.
    QMetaObject::invokeMethod(&session, [&] { session.start(config); }, Qt::QueuedConnection);
    return app.exec();
}

} // namespace

int main(int argc, char **argv)
{
#ifdef Q_OS_WIN
    SetConsoleOutputCP(CP_UTF8);
#endif
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("llamashare-cli"));
    app.setApplicationVersion(QStringLiteral(LLAMASHARE_VERSION));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral(
        "Llama Share without a UI.\n\n"
        "  llamashare-cli host --signaling wss://... [--server http://127.0.0.1:8080] [--model ID]\n"
        "  llamashare-cli client <invitation-link> [--port 8787]\n"
        "  llamashare-cli mcp <configuration.json> [--mcp-port 8788]\n\n"
        "mcp starts the servers in the file, lists their tools and ends, or offers them to local\n"
        "agents with --mcp-port.\n\n"
        "Secrets come from the environment: LLAMASHARE_API_KEY (llama-server),\n"
        "LLAMASHARE_HOST_SECRET (Signaling), LLAMASHARE_TURN_PASSWORD,\n"
        "LLAMA_SHARE_MCP_TOKEN (--mcp-port)."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("mode"), QStringLiteral("host, client or mcp"));
    const auto option = [&parser](const char *name, const char *text, const char *value, const char *fallback) {
        const QCommandLineOption result(QString::fromLatin1(name), QString::fromUtf8(text),
                                        QString::fromLatin1(value), QString::fromLatin1(fallback));
        parser.addOption(result);
        return result;
    };
    const auto server = option("server", "Address of the llama-server", "url", "http://127.0.0.1:8080");
    const auto model = option("model", "Model ID (default: first one loaded)", "id", "");
    const auto signaling = option("signaling", "Signaling service", "url", "ws://127.0.0.1:8790");
    const auto maxOutput = option("max-output", "Output limit in tokens", "n", "8192");
    const auto queue = option("queue", "Queue slots per guest", "n", "4");
    const auto parallel = option("parallel", "Requests at the same time for all guests", "n", "1");
    const auto guests = option("max-guests", "Guests at the same time", "n", "4");
    const auto ttl = option("ttl", "Validity of the invitation in seconds", "s", "600");
    const auto port = option("port", "Local API port, 0 = pick a free one", "port", "8787");
    const auto stun = option("stun", "STUN server, empty = none", "url", DefaultStunUrl);
    const auto turn = option("turn", "TURN server as turn:host:port", "url", "");
    const auto turnUser = option("turn-user", "TURN user", "name", "");
    const auto sendFile = option("send", "Offer this file to every connected device, repeatable", "file", "");
    const auto acceptFiles = option("accept-files", "Accept all offered files into this folder (default: decline)", "folder", "");
    const auto mcpPort = option("mcp-port", "Local MCP port for agents, 0 = pick a free one", "port", "");
    const QCommandLineOption relay(QStringLiteral("relay-only"), QStringLiteral("Allow TURN paths only"));
    parser.addOption(relay);
    parser.process(app);

    IceConfig ice;
    ice.relayOnly = parser.isSet(relay);
    if (!parser.value(stun).isEmpty() && !ice.addUrl(parser.value(stun))) {
        print(QStringLiteral("Invalid STUN address."));
        return 2;
    }
    if (!parser.value(turn).isEmpty()
        && !ice.addUrl(parser.value(turn), parser.value(turnUser),
                       qEnvironmentVariable("LLAMASHARE_TURN_PASSWORD"))) {
        print(QStringLiteral("Invalid TURN details (only turn: over UDP, with user and password)."));
        return 2;
    }

    const QStringList args = parser.positionalArguments();
    FileOptions files;
    files.send = parser.values(sendFile);
    files.send.removeAll(QString());
    if (const QString folder = parser.value(acceptFiles); !folder.isEmpty())
        files.acceptFolder = QDir(folder).absolutePath();
    if (args.size() == 2 && args[0] == QLatin1String("mcp")) {
        bool ok = true;
        const int number = parser.value(mcpPort).isEmpty() ? -1 : parser.value(mcpPort).toUShort(&ok);
        if (!ok) {
            print(QStringLiteral("Invalid port."));
            return 2;
        }
        return runMcp(app, args[1], number);
    }
    if (args.size() == 1 && args[0] == QLatin1String("host")) {
        const auto url = LlamaServer::normalizeUrl(parser.value(server));
        if (!url) {
            print(QStringLiteral("The server address must use http:// and point to loopback."));
            return 2;
        }
        HostConfig config;
        config.serverUrl = *url;
        config.apiKey = qgetenv("LLAMASHARE_API_KEY");
        config.signalingUrl = QUrl(parser.value(signaling));
        config.signalingSecret = qEnvironmentVariable("LLAMASHARE_HOST_SECRET");
        config.limits.maxOutputTokens = qMax(1, parser.value(maxOutput).toInt());
        config.limits.maxQueued = qMax(0, parser.value(queue).toInt());
        config.limits.maxActive = qMax(1, parser.value(parallel).toInt());
        config.maxGuests = qBound(1, parser.value(guests).toInt(), 64);
        config.inviteTtlSeconds = parser.value(ttl).toInt();
        config.ice = ice;
        return runHost(app, config, parser.value(model), files);
    }
    if (args.size() == 2 && args[0] == QLatin1String("client")) {
        bool portOk = false;
        ClientConfig config;
        config.invitation = args[1];
        config.guestName = QHostInfo::localHostName();
        config.port = parser.value(port).toUShort(&portOk);
        config.ice = ice;
        if (!portOk) {
            print(QStringLiteral("Invalid port."));
            return 2;
        }
        return runClient(app, config, files);
    }
    parser.showHelp(2);
}
