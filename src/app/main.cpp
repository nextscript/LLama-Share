#include "mainwindow.h"
#include "theme.h"

#include <QApplication>
#include <QCommandLineParser>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("LlamaShare"));
    app.setApplicationName(QStringLiteral("LlamaShare"));
    app.setApplicationVersion(QStringLiteral(LLAMASHARE_VERSION));

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption host(QStringLiteral("host"), QStringLiteral("Start directly in host mode"));
    const QCommandLineOption client(QStringLiteral("client"), QStringLiteral("Start directly in client mode"));
    const QCommandLineOption signaling(QStringLiteral("signaling"),
                                       QStringLiteral("Signaling address for this launch only"), QStringLiteral("url"));
    parser.addOptions({host, client, signaling});
    parser.addPositionalArgument(QStringLiteral("invitation"), QStringLiteral("llamashare:// link"),
                                 QStringLiteral("[invitation]"));
    parser.process(app);

    theme::apply();
    MainWindow window(parser.value(signaling));
    const QString invitation = parser.positionalArguments().value(0);
    if (!invitation.isEmpty() || parser.isSet(client))
        window.showClient(invitation);
    else if (parser.isSet(host))
        window.showHost();
    else
        window.showLast();
    window.show();
    return app.exec();
}
