// Host and client without a UI: for acceptance tests and computers without a desktop.
#include "agentconfig.h"
#include "clientsession.h"
#include "hostsession.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QHostInfo>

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

int runHost(QCoreApplication &app, HostConfig config, const QString &wantedModel)
{
    LlamaServer probe;
    HostSession session;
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
        // When there is no guest, an invitation should always be open.
        const bool wantsInvite = session.state() == HostSession::State::Active
                                 && session.signalingOnline() && !session.hasGuest()
                                 && !session.guestConnecting();
        if (wantsInvite && !invited)
            QMetaObject::invokeMethod(&session, &HostSession::requestInvitation, Qt::QueuedConnection);
        invited = wantsInvite;
        const QString guest = session.hasGuest()
                                  ? session.guestName() + QStringLiteral(" · ") + pathName(session.path())
                                  : QStringLiteral("no guest");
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
        probe.fetchContextSize(model.id, [&, model](int context) {
            config.model = model.id;
            config.limits.setContext(context > 0 ? context : model.contextTokens);
            print(QStringLiteral("Model: %1 (context %2, output %3)")
                      .arg(model.id, QString::number(config.limits.contextTokens),
                           QString::number(config.limits.maxOutputTokens)));
            session.start(config);
        });
    });
    return app.exec();
}

int runClient(QCoreApplication &app, const ClientConfig &config)
{
    ClientSession session;
    bool announced = false;
    QObject::connect(&session, &ClientSession::changed, &app, [&] {
        if (session.state() == ClientSession::State::Connecting)
            return;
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
        "  llamashare-cli client <invitation-link> [--port 8787]\n\n"
        "Secrets come from the environment: LLAMASHARE_API_KEY (llama-server),\n"
        "LLAMASHARE_HOST_SECRET (Signaling), LLAMASHARE_TURN_PASSWORD."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("mode"), QStringLiteral("host or client"));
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
    const auto queue = option("queue", "Queue slots", "n", "4");
    const auto ttl = option("ttl", "Validity of the invitation in seconds", "s", "600");
    const auto port = option("port", "Local API port, 0 = pick a free one", "port", "8787");
    const auto stun = option("stun", "STUN server, empty = none", "url", DefaultStunUrl);
    const auto turn = option("turn", "TURN server as turn:host:port", "url", "");
    const auto turnUser = option("turn-user", "TURN user", "name", "");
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
        config.inviteTtlSeconds = parser.value(ttl).toInt();
        config.ice = ice;
        return runHost(app, config, parser.value(model));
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
        return runClient(app, config);
    }
    parser.showHelp(2);
}
