#include "signalingserver.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>

#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
int fail(const QString &message)
{
    std::fprintf(stderr, "%s\n", message.toUtf8().constData());
    return 1;
}
} // namespace

int main(int argc, char **argv)
{
#ifdef Q_OS_WIN
    SetConsoleOutputCP(CP_UTF8);
#endif
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("llamashare-signaling"));
    app.setApplicationVersion(QStringLiteral(LLAMASHARE_VERSION));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral(
        "Signaling service for Llama Share.\n\n"
        "Secrets come from the environment:\n"
        "  LLAMASHARE_TURN_KEY_ID, LLAMASHARE_TURN_API_TOKEN  Cloudflare Realtime TURN\n"
        "  LLAMASHARE_HOST_SECRET                             only admit hosts with this secret"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption listen(QStringLiteral("listen"), QStringLiteral("Address (default 127.0.0.1)."),
                                    QStringLiteral("address"), QStringLiteral("127.0.0.1"));
    const QCommandLineOption port(QStringLiteral("port"), QStringLiteral("Port (default 8790)."),
                                  QStringLiteral("port"), QStringLiteral("8790"));
    const QCommandLineOption cert(QStringLiteral("cert"), QStringLiteral("TLS certificate chain (PEM)."),
                                  QStringLiteral("file"));
    const QCommandLineOption key(QStringLiteral("key"), QStringLiteral("Private TLS key (PEM)."),
                                 QStringLiteral("file"));
    const QCommandLineOption behindProxy(
        QStringLiteral("behind-proxy"),
        QStringLiteral("Allow ws:// outside loopback too, because a proxy in front terminates TLS."));
    const QCommandLineOption iceServers(
        QStringLiteral("ice-servers"),
        QStringLiteral("JSON file with additional iceServers (W3C format), e.g. for coturn."),
        QStringLiteral("file"));
    const QCommandLineOption turnTtl(
        QStringLiteral("turn-ttl"),
        QStringLiteral("Lifetime of the Cloudflare TURN credentials in seconds (default 43200)."),
        QStringLiteral("s"), QStringLiteral("43200"));
    parser.addOptions({listen, port, cert, key, behindProxy, iceServers, turnTtl});
    parser.process(app);

    SignalingConfig config;
    if (!config.address.setAddress(parser.value(listen)))
        return fail(QStringLiteral("Invalid address: %1").arg(parser.value(listen)));
    bool portOk = false, ttlOk = false;
    config.port = parser.value(port).toUShort(&portOk);
    config.turnTtlSeconds = parser.value(turnTtl).toInt(&ttlOk);
    if (!portOk || !ttlOk || config.turnTtlSeconds < 60 || config.turnTtlSeconds > 172800)
        return fail(QStringLiteral("Invalid port or invalid TURN lifetime (60 to 172800)."));

    if (parser.isSet(cert) != parser.isSet(key))
        return fail(QStringLiteral("--cert and --key belong together."));
    if (parser.isSet(cert)) {
        const QList<QSslCertificate> chain = QSslCertificate::fromPath(parser.value(cert));
        QFile keyFile(parser.value(key));
        if (chain.isEmpty() || !keyFile.open(QIODevice::ReadOnly))
            return fail(QStringLiteral("Certificate or key is not readable."));
        const QByteArray pem = keyFile.readAll();
        QSslKey privateKey(pem, QSsl::Rsa);
        if (privateKey.isNull())
            privateKey = QSslKey(pem, QSsl::Ec);
        if (privateKey.isNull())
            return fail(QStringLiteral("The private key is not a valid RSA or EC PEM."));
        // Qt's Windows backend only fails with EC keys during the handshake.
        if (privateKey.algorithm() == QSsl::Ec && QSslSocket::activeBackend() == QLatin1String("schannel"))
            return fail(QStringLiteral("On Windows the service needs an RSA key. "
                                       "Alternatively use --behind-proxy with a TLS proxy."));
        config.tls = QSslConfiguration::defaultConfiguration();
        config.tls.setLocalCertificateChain(chain);
        config.tls.setPrivateKey(privateKey);
        config.tls.setPeerVerifyMode(QSslSocket::VerifyNone); // no client certificates
        config.useTls = true;
    } else if (!config.address.isLoopback() && !config.address.isPrivateUse() && !parser.isSet(behindProxy)) {
        return fail(QStringLiteral("Without TLS the service only listens on loopback or a private IP address. "
                                   "Specify either --cert/--key or --behind-proxy."));
    }

    if (parser.isSet(iceServers)) {
        QFile file(parser.value(iceServers));
        if (!file.open(QIODevice::ReadOnly))
            return fail(QStringLiteral("The iceServers file is not readable."));
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        config.staticIceServers = document.isArray()
                                      ? document.array()
                                      : document.object()[QLatin1String("iceServers")].toArray();
        if (config.staticIceServers.isEmpty())
            return fail(QStringLiteral("The file contains no iceServers."));
    }
    config.turnKeyId = qEnvironmentVariable("LLAMASHARE_TURN_KEY_ID");
    config.turnApiToken = qEnvironmentVariable("LLAMASHARE_TURN_API_TOKEN");
    config.hostSecret = qEnvironmentVariable("LLAMASHARE_HOST_SECRET");

    SignalingServer server(config);
    QString error;
    if (!server.listen(&error))
        return fail(QStringLiteral("Startup failed: %1").arg(error));
    const char *turn = !config.turnKeyId.isEmpty()           ? "Cloudflare"
                       : !config.staticIceServers.isEmpty() ? "from file"
                                                            : "no";
    std::printf("Signaling ready: %s://%s:%d  TURN: %s\n", config.useTls ? "wss" : "ws",
                config.address.toString().toUtf8().constData(), server.port(), turn);
    std::fflush(stdout);
    return app.exec();
}
