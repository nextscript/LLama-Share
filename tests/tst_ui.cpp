// Operates both windows like a human. LLAMASHARE_SHOTS=<folder> produces screenshots.
#include "agentconfig.h"
#include "clientpage.h"
#include "fakellama.h"
#include "hostpage.h"
#include "mainwindow.h"
#include "mcpdialogs.h"
#include "mcppeerbridge.h"
#include "guestdialog.h"
#include "settingsdialog.h"
#include "signalingserver.h"
#include "theme.h"
#include "tunnel.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QScopeGuard>
#include <QSettings>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStackedWidget>
#include <QTest>

class UiTest : public QObject
{
    Q_OBJECT

    QTemporaryDir config;

    static void shot(QWidget &widget, const char *name)
    {
        const QString folder = qEnvironmentVariable("LLAMASHARE_SHOTS");
        if (folder.isEmpty())
            return;
        QTest::qWait(1500); // wait for the "Copied" confirmation
        widget.grab().save(QDir(folder).filePath(QString::fromLatin1(name) + QStringLiteral(".png")));
    }

    template <typename T>
    static T *find(QWidget &parent, const char *name)
    {
        T *widget = parent.findChild<T *>(QString::fromLatin1(name));
        Q_ASSERT(widget);
        return widget;
    }

    static void click(QWidget &parent, const char *name)
    {
        QTest::mouseClick(find<QPushButton>(parent, name), Qt::LeftButton);
    }

    static QString clipboard() { return QGuiApplication::clipboard()->text(); }

private Q_SLOTS:
    void initTestCase()
    {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, config.path());
        QCoreApplication::setOrganizationName(QStringLiteral("LlamaShareTest"));
        QCoreApplication::setApplicationName(QStringLiteral("LlamaShareTest"));
        theme::apply();
    }

    void settingsSurviveReload()
    {
        AppSettings s = AppSettings::load();
        s.clientPort = 1234;
        s.relayOnly = true;
        s.apiKey = QStringLiteral("secret-këy");
        s.apiKeyForGuests = true;
        s.save();
        const AppSettings loaded = AppSettings::load();
        QCOMPARE(loaded.clientPort, 1234);
        QCOMPARE(loaded.relayOnly, true);
        QCOMPARE(loaded.apiKeyForGuests, true);
#ifdef Q_OS_WIN
        QCOMPARE(loaded.apiKey, s.apiKey);
        QVERIFY(!QSettings().value(QStringLiteral("secrets/apiKey")).toByteArray().contains("secret"));
#endif
        AppSettings().save();
    }

    void guestKeyInSettings()
    {
        SettingsDialog dialog{AppSettings()};
        dialog.show();
        auto *key = find<QLineEdit>(dialog, "apiKey");
        auto *forGuests = find<QCheckBox>(dialog, "apiKeyForGuests");
        // On and off must differ clearly, otherwise the option wrongly appears active.
        const auto indicator = [forGuests] {
            return forGuests->grab().toImage().pixelColor(4, forGuests->height() / 2);
        };
        shot(dialog, "settings-host-off");
        const QColor off = indicator();
        QTest::mouseClick(forGuests, Qt::LeftButton, {}, QPoint(8, forGuests->height() / 2));
        QVERIFY(forGuests->isChecked());
        QVERIFY(qAbs(indicator().lightness() - off.lightness()) > 60);
        key->setText(QStringLiteral("with spaces"));
        QMetaObject::invokeMethod(&dialog, [&dialog] { static_cast<QDialog &>(dialog).accept(); });
        QVERIFY(dialog.isVisible());
        key->setText(QStringLiteral("short"));
        shot(dialog, "settings-host");
        QMetaObject::invokeMethod(&dialog, [&dialog] { static_cast<QDialog &>(dialog).accept(); });
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QVERIFY(dialog.settings().apiKeyForGuests);
        dialog.settings().save();
        QVERIFY(AppSettings::load().apiKeyForGuests);
        AppSettings().save();
    }

    void fullSession()
    {
        FakeLlama llama;
        SignalingConfig signalingConfig;
        signalingConfig.port = 0;
        SignalingServer signaling(signalingConfig);
        QVERIFY(signaling.listen());
        QTcpServer blocker; // occupies the configured port
        QVERIFY(blocker.listen(QHostAddress::LocalHost));

        AppSettings settings;
        settings.serverUrl = llama.url().toString();
        settings.signalingUrl = QStringLiteral("ws://127.0.0.1:%1").arg(signaling.port());
        settings.guestName = QStringLiteral("<b>Kevin's guest</b>");
        settings.clientPort = blocker.serverPort();
        settings.stunUrl.clear();
        AppSettings clientSettings = settings;

        AppContext hostContext(settings);
        HostPage host(&hostContext);
        AppContext clientContext(clientSettings);
        ClientPage client(&clientContext);
        host.resize(560, 700);
        client.resize(560, 700);
        host.show();
        client.show();
        shot(host, "host-start");
        shot(client, "client-start");

        auto *toggle = find<QPushButton>(host, "toggle");
        auto *invite = find<QPushButton>(host, "invite");
        QVERIFY(!toggle->isEnabled());
        click(host, "test");
        QTRY_COMPARE(find<QComboBox>(host, "model")->currentText(), QStringLiteral("test-model"));
        QTRY_VERIFY(toggle->isEnabled());
        QVERIFY(!invite->isEnabled());
        click(host, "toggle");
        QTRY_VERIFY(invite->isEnabled());
        click(host, "invite");
        QTRY_VERIFY(clipboard().startsWith(QLatin1String("llamashare://127.0.0.1:")));
        shot(host, "host-active");

        // Port conflict, then connect with a free port.
        auto *link = find<QLineEdit>(client, "link");
        link->setText(clipboard());
        click(client, "connect");
        auto *port = find<QSpinBox>(client, "port");
        QVERIFY(port->isVisible());
        shot(client, "client-port-conflict");
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost));
        const int freePort = probe.serverPort();
        probe.close();
        port->setValue(freePort);
        click(client, "connect");
        auto *api = find<QLineEdit>(client, "api");
        QTRY_COMPARE_WITH_TIMEOUT(api->text(), QStringLiteral("http://127.0.0.1:%1/v1").arg(freePort), 15000);
        QVERIFY(!port->isVisible());
        QTRY_VERIFY(host.session()->hasGuest());
        QTRY_COMPARE(host.session()->guests().first()->path(), PeerLink::Path::Direct);
        QVERIFY(invite->isEnabled()); // three more may join

        click(client, "copyConfig");
        QVERIFY(clipboard().contains(QLatin1String("\"$LLAMA_SHARE_TOKEN\"")));
        click(client, "tabOmp");
        QTest::qWait(1500);
        click(client, "copyConfig");
        QVERIFY(clipboard().contains(QLatin1String("apiKey: LLAMA_SHARE_TOKEN")));
        click(client, "copyToken");
        QVERIFY(clipboard().startsWith(QLatin1String("$env:LLAMA_SHARE_TOKEN = '")));
        shot(host, "host-connected");
        shot(client, "client-connected");

        // The invitation is used up, but the access it led to allows a return.
        QVERIFY(host.session()->invitations().isEmpty());
        click(host, "disconnect");
        QTRY_VERIFY(!client.isBusy());
        QVERIFY(api->text().isEmpty());
        QCOMPARE(host.session()->connectedGuests(), 0);
        shot(client, "client-disconnected");
        click(client, "again");
        QTRY_COMPARE_WITH_TIMEOUT(client.session()->state(), ClientSession::State::Connected, 15000);
        QTRY_COMPARE(host.session()->connectedGuests(), 1);
        QCOMPARE(host.session()->guests().size(), 1);
        host.session()->revokeGuest(host.session()->guests().first()->id());
        QTRY_VERIFY(!client.isBusy());
        QVERIFY(!client.session()->canReconnect());
        QVERIFY(!find<QPushButton>(client, "again")->isVisible());
        click(host, "toggle");
        QTRY_VERIFY(!host.isBusy());
        QVERIFY(!invite->isEnabled());
    }

    // If no service is running, the host starts one itself for a local address.
    void startsLocalSignaling()
    {
        FakeLlama llama;
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost));
        const int port = probe.serverPort();
        probe.close();
        AppSettings settings;
        settings.serverUrl = llama.url().toString();
        settings.signalingUrl = QStringLiteral("ws://127.0.0.1:%1").arg(port);
        AppContext hostContext(settings);
        HostPage host(&hostContext);
        host.show();
        for (int round = 0; round < 2; ++round) { // restarting the share must work too
            click(host, "test");
            QTRY_VERIFY(find<QPushButton>(host, "toggle")->isEnabled());
            click(host, "toggle");
            QTRY_COMPARE(host.session()->state(), HostSession::State::Active);
            click(host, "toggle");
            QCOMPARE(host.session()->state(), HostSession::State::Ended);
        }
    }

    // Needs a real address of this computer, e.g. LLAMASHARE_LAN_IP=192.168.0.200.
    void sharesInLocalNetwork()
    {
        const QString ip = qEnvironmentVariable("LLAMASHARE_LAN_IP");
        if (ip.isEmpty())
            QSKIP("LLAMASHARE_LAN_IP is not set");
        FakeLlama llama;
        AppSettings settings;
        settings.serverUrl = llama.url().toString();
        settings.signalingUrl = QStringLiteral("ws://%1:18790").arg(ip);
        settings.clientPort = 18787;
        AppContext hostContext(settings);
        HostPage host(&hostContext);
        AppContext clientContext(settings);
        ClientPage client(&clientContext);
        host.show();
        client.show();
        click(host, "test");
        QTRY_VERIFY(find<QPushButton>(host, "toggle")->isEnabled());
        click(host, "toggle");
        QTRY_COMPARE(host.session()->state(), HostSession::State::Active);
        click(host, "invite");
        QTRY_VERIFY(clipboard().contains(ip));
        find<QLineEdit>(client, "link")->setText(clipboard());
        click(client, "connect");
        QTRY_VERIFY_WITH_TIMEOUT(host.session()->hasGuest(), 15000);
    }

    void rejectsForeignSignature()
    {
        QVERIFY(!Tunnel::isSignedByCloudflare(QCoreApplication::applicationFilePath()));
#ifdef Q_OS_WIN
        QVERIFY(!Tunnel::isSignedByCloudflare(QStringLiteral("C:/Windows/explorer.exe"))); // valid, but someone else's
#endif
        const QString real = qEnvironmentVariable("LLAMASHARE_CLOUDFLARED");
        if (!real.isEmpty())
            QVERIFY(Tunnel::isSignedByCloudflare(real));
    }

    // Establishes a real Cloudflare Quick Tunnel, only with LLAMASHARE_TUNNEL=1.
    void sharesOverInternet()
    {
        if (qEnvironmentVariableIsEmpty("LLAMASHARE_TUNNEL"))
            QSKIP("LLAMASHARE_TUNNEL is not set");
        FakeLlama llama;
        AppSettings settings;
        settings.serverUrl = llama.url().toString();
        settings.signalingUrl = QStringLiteral("ws://127.0.0.1:18791");
        settings.clientPort = 18788;
        AppContext hostContext(settings);
        HostPage host(&hostContext);
        AppContext clientContext(settings);
        ClientPage client(&clientContext);
        host.resize(560, 700);
        host.show();
        client.show();
        auto *internet = find<QPushButton>(host, "internet");
        QVERIFY(!internet->isEnabled());
        click(host, "test");
        QTRY_VERIFY(internet->isEnabled());
        click(host, "toggle"); // already running locally and must switch to the tunnel
        QTRY_COMPARE(host.session()->state(), HostSession::State::Active);
        click(host, "internet");
        shot(host, "host-tunnel-start");
        QElapsedTimer clock;
        clock.start();
        QTimer progress; // shows what took long if this fails
        connect(&progress, &QTimer::timeout, &host, [&host, &clock, last = QString()]() mutable {
            const QString now = find<QLabel>(host, "tunnelStatus")->text() + u' ' + find<QLabel>(host, "internetHint")->text()
                                + u' ' + find<QLabel>(host, "notice")->text();
            if (std::exchange(last, now) != now)
                qInfo("%.1f s: %s", double(clock.elapsed()) / 1000, qPrintable(now));
        });
        progress.start(100);
        (void)QTest::qWaitFor([&] {
            return host.session()->config().signalingUrl.host().endsWith(QLatin1String(".trycloudflare.com"))
                   || find<QLabel>(host, "notice")->isVisible();
        }, 180000);
        QVERIFY2(!find<QLabel>(host, "notice")->isVisible(), qPrintable(find<QLabel>(host, "notice")->text()));
        QTRY_VERIFY_WITH_TIMEOUT(host.session()->config().signalingUrl.host().endsWith(QLatin1String(".trycloudflare.com"))
                                     && host.session()->state() == HostSession::State::Active, 1000);
        (void)QTest::qWaitFor([&] { return host.session()->signalingOnline(); }, 90000); // registered at the new address
        QVERIFY2(host.session()->signalingOnline(), qPrintable(host.session()->signalingProblem()));
        click(host, "invite");
        QTRY_VERIFY(clipboard().startsWith(QLatin1String("llamashare://")) && !clipboard().contains(QLatin1String("127.0.0.1")));
        find<QLineEdit>(client, "link")->setText(clipboard());
        click(client, "connect");
        (void)QTest::qWaitFor([&] { return host.session()->hasGuest() || !client.isBusy(); }, 100000);
        QVERIFY2(host.session()->hasGuest(), qPrintable(client.session()->reason()));
        qInfo("%.1f s: guest connected", double(clock.elapsed()) / 1000);
        shot(host, "host-tunnel");
        click(host, "stopInternet");
        QTRY_VERIFY(!host.isBusy() && !client.isBusy());
        QTRY_VERIFY(internet->isVisible() && internet->text().contains(QLatin1String("Start")));
    }

    void invalidInvitation()
    {
        AppSettings settings;
        AppContext clientContext(settings);
        ClientPage client(&clientContext);
        client.show();
        find<QLineEdit>(client, "link")->setText(QStringLiteral("https://example.com"));
        click(client, "connect");
        QCOMPARE(client.session()->state(), ClientSession::State::InvalidInvitation);
        QVERIFY(find<QLabel>(client, "notice")->isVisible());
    }

    void unreachableServer()
    {
        AppSettings settings;
        settings.serverUrl = QStringLiteral("http://127.0.0.1:1");
        AppContext hostContext(settings);
        HostPage host(&hostContext);
        host.show();
        click(host, "test");
        QTRY_VERIFY_WITH_TIMEOUT(find<QLabel>(host, "notice")->isVisible(), 10000);
        QVERIFY(!find<QPushButton>(host, "toggle")->isEnabled());
    }

    void windowsAndDialog()
    {
        MainWindow window;
        window.showLast();
        window.show();
        shot(window, "start");
        click(window, "modeClient");
        QVERIFY(find<QPushButton>(window, "modeClient")->isChecked());
        QVERIFY(find<QLineEdit>(window, "link")->isVisible());
        QVERIFY(AppSettings::load().clientMode);
        shot(window, "client-window");
        click(window, "modeHost");
        AppSettings settings;
        settings.maxGuests = 3;
        SettingsDialog dialog(settings);
        QCOMPARE(dialog.settings().maxGuests, 3);
        QCOMPARE(dialog.settings().credentialHours, settings.credentialHours);
        dialog.show();
        auto *tabs = dialog.findChild<QTabWidget *>();
        for (int i = 0; i < tabs->count(); ++i) {
            tabs->setCurrentIndex(i);
            shot(dialog, qPrintable(QStringLiteral("settings-%1").arg(i)));
        }
        AppSettings().save();
    }

    // Close the guest's app and start it again: it returns by itself, for the agent nothing changes.
    void remembersConnection()
    {
        if (!AppSettings::canStoreSecrets())
            QSKIP("Secrets are not stored on this system");
        const auto cleanup = qScopeGuard([] { AppSettings().save(); });
        FakeLlama llama;
        SignalingConfig signalingConfig;
        signalingConfig.port = 0;
        SignalingServer signaling(signalingConfig);
        QVERIFY(signaling.listen());
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost));
        AppSettings settings;
        settings.serverUrl = llama.url().toString();
        settings.signalingUrl = QStringLiteral("ws://127.0.0.1:%1").arg(signaling.port());
        settings.stunUrl.clear();
        settings.clientPort = probe.serverPort();
        probe.close();
        AppContext hostContext(settings);
        HostPage host(&hostContext);
        host.show();
        click(host, "test");
        QTRY_VERIFY(find<QPushButton>(host, "toggle")->isEnabled());
        click(host, "toggle");
        QTRY_VERIFY(find<QPushButton>(host, "invite")->isEnabled());
        click(host, "invite");
        QTRY_VERIFY(clipboard().startsWith(QLatin1String("llamashare://127.0.0.1:")));
        settings.clientMode = true;
        settings.rememberConnection = true;
        settings.save();

        QString api;
        QByteArray token;
        {
            MainWindow window;
            window.showClient(clipboard());
            window.show();
            click(window, "connect");
            ClientSession *session = window.findChild<ClientPage *>()->session();
            QTRY_COMPARE_WITH_TIMEOUT(session->state(), ClientSession::State::Connected, 15000);
            QTRY_VERIFY(!AppSettings::load().savedAccess.isEmpty());
            api = session->apiUrl();
            token = session->token();
            window.close();
            QTRY_VERIFY(!window.isVisible());
        }
        QTRY_COMPARE(host.session()->connectedGuests(), 0);
        {
            MainWindow window;
            window.showLast();
            window.show();
            ClientSession *session = window.findChild<ClientPage *>()->session();
            QTRY_COMPARE_WITH_TIMEOUT(session->state(), ClientSession::State::Connected, 15000);
            QCOMPARE(session->apiUrl(), api);
            QCOMPARE(session->token(), token);
            QTRY_COMPARE(host.session()->connectedGuests(), 1);
            QCOMPARE(host.session()->guests().size(), 1);
            // Disconnected deliberately: stays disconnected at the next start.
            click(window, "disconnect");
            QTRY_VERIFY(!window.findChild<ClientPage *>()->isBusy());
        }
        MainWindow window;
        window.showLast();
        window.show();
        QTest::qWait(500);
        QVERIFY(!window.findChild<ClientPage *>()->isBusy());
    }

    // Several guests, MCP and files in both windows, as in the design reference.
    void manyGuests()
    {
        FakeLlama llama;
        SignalingConfig signalingConfig;
        signalingConfig.port = 0;
        auto signaling = std::make_unique<SignalingServer>(signalingConfig);
        QVERIFY(signaling->listen());
        AppSettings settings;
        settings.serverUrl = llama.url().toString();
        settings.signalingUrl = QStringLiteral("ws://127.0.0.1:%1").arg(signaling->port());
        settings.stunUrl.clear();
        settings.clientPort = 0;
        settings.gatewayEnabled = false;
        settings.save();
        QTemporaryDir files, received;
        {
            MainWindow window;
            window.showHost();
            window.show();
            HostPage &host = *window.findChild<HostPage *>();
            AppContext &hostContext = *window.context();
            auto *toggle = find<QPushButton>(host, "toggle");
            QTRY_VERIFY(toggle->isEnabled());

            McpServerConfig server;
            server.id = QStringLiteral("fake");
            server.command = QCoreApplication::applicationDirPath() + QStringLiteral("/fakemcp");
#ifdef Q_OS_WIN
            server.command += QStringLiteral(".exe");
#endif
            server.env = {{QStringLiteral("TOKEN"), QStringLiteral("very-secret")}};
            server.enabled = true;
            hostContext.mcp.putServer(server);
            QVERIFY(!hostContext.mcp.client(server.id) || hostContext.mcp.client(server.id)->state() == McpClient::State::Off);
            click(host, "navMcp");
            QTest::mouseClick(find<QCheckBox>(host, "mcpActive"), Qt::LeftButton, {}, QPoint(8, 10));
            QTRY_COMPARE_WITH_TIMEOUT(hostContext.mcp.readyServers(), 1, 15000);
            hostContext.mcp.setShare(server.id, QStringLiteral("echo"), McpShare::Ask);
            QVERIFY(!hostContext.settings.mcpServers.contains(QLatin1String("very-secret")));
#ifdef Q_OS_WIN
            QVERIFY(AppSettings::load().mcpSecrets.contains(QLatin1String("very-secret")));
#endif
            shot(window, "host-mcp");
            {
                McpToolsDialog tools(&hostContext.mcp, server.id, nullptr);
                tools.show();
                shot(tools, "mcp-tools");
                McpServerDialog edit(server, {});
                edit.show();
                shot(edit, "mcp-edit");
                QCOMPARE(edit.config().env, server.env); // hidden, but kept
                McpImportDialog import({server.id});
                import.show();
                find<QPlainTextEdit>(import, "importJson")->setPlainText(QStringLiteral(
                    R"({"mcpServers":{"fake":{"command":"x"},"other":{"command":"npx","args":["-y","thing"]}}})"));
                QCOMPARE(import.result().size(), 1);
                QVERIFY(!import.result().first().enabled);
                shot(import, "mcp-import");
            }

            host.showTab(ModePage::Main);
            click(host, "toggle");
            QTRY_VERIFY(find<QPushButton>(host, "invite")->isEnabled());
            QTRY_VERIFY(host.session()->signalingOnline());
            std::vector<std::unique_ptr<AppContext>> contexts;
            std::vector<std::unique_ptr<ClientPage>> clients;
            for (int i = 0; i < 4; ++i) {
                settings.guestName = i == 3 ? QStringLiteral("A guest with an unusually long device name") : QStringLiteral("Guest %1").arg(i + 1);
                settings.downloadFolder = received.path();
                contexts.push_back(std::make_unique<AppContext>(settings));
                contexts.back()->settings.mcpServers.clear();
                clients.push_back(std::make_unique<ClientPage>(contexts.back().get()));
                clients.back()->resize(560, 640);
                clients.back()->show();
                QGuiApplication::clipboard()->clear();
                QTRY_VERIFY(find<QPushButton>(host, "invite")->isEnabled());
                click(host, "invite");
                QTRY_VERIFY(clipboard().startsWith(QLatin1String("llamashare://")));
                find<QLineEdit>(*clients.back(), "link")->setText(clipboard());
                if (i == 2)
                    shot(window, "host-invited");
                click(*clients.back(), "connect");
                (void)QTest::qWaitFor([&] { return host.session()->connectedGuests() == i + 1; }, 15000);
                QVERIFY2(host.session()->connectedGuests() == i + 1,
                         qPrintable(QStringLiteral("guest %1: %2 / %3").arg(i + 1).arg(clients.back()->session()->reason(), find<QLabel>(host, "notice")->text())));
            }
            QVERIFY(!find<QPushButton>(host, "invite")->isEnabled()); // full
            QCOMPARE(find<QLabel>(host, "guestCount")->text(), QStringLiteral("4/4"));
            shot(window, "host-four");
            shot(*clients[0], "client-connected-new");

            // Rights of a single guest
            GuestContext *first = host.session()->guests().first();
            GuestDialog rights(&hostContext, host.session(), first->id());
            rights.setAttribute(Qt::WA_DeleteOnClose, false);
            rights.show();
            auto *tool = find<QCheckBox>(rights, "rightTool");
            QTest::mouseClick(tool, Qt::LeftButton, {}, QPoint(8, tool->height() / 2));
            QVERIFY(first->permissions().mcpTools.contains(QStringLiteral("fake/echo")));
            QTRY_COMPARE(clients[0]->session()->mcpBridge()->remoteTools().size(), 1);
            QVERIFY(clients[1]->session()->mcpBridge()->remoteTools().isEmpty());
            shot(rights, "guest-rights");
            clients[0]->showTab(ModePage::Mcp);
            shot(*clients[0], "client-mcp");

            // The owner is asked and refuses, then allows.
            QList<bool> results;
            const auto ask = [&] {
                clients[0]->session()->mcpBridge()->callRemote(QStringLiteral("fake"), QStringLiteral("echo"), R"({"text":"hi"})",
                                                               [&results](const McpReply &reply) { results.append(reply.ok && !reply.result.contains("\"isError\":true")); });
            };
            ask();
            QTRY_VERIFY(window.findChild<McpConfirmDialog *>());
            shot(*window.findChild<McpConfirmDialog *>(), "mcp-confirm");
            window.findChild<McpConfirmDialog *>()->reject();
            QTRY_COMPARE(results.size(), 1);
            QVERIFY(!results.takeFirst());
            QTRY_VERIFY(!window.findChild<McpConfirmDialog *>());
            ask();
            QTRY_VERIFY(window.findChild<McpConfirmDialog *>());
            click(*window.findChild<McpConfirmDialog *>(), "confirmAllow");
            QTRY_COMPARE(results.size(), 1);
            QVERIFY(results.first());

            // Files in both directions. Accepting is always a click.
            QFile file(files.filePath(QStringLiteral("report.bin")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QByteArray(3'000'000, 'x'));
            file.close();
            QTRY_COMPARE(host.session()->transfers()->peers().size(), 4);
            QVERIFY(!find<QPushButton>(host, "sendFiles")->isEnabled()); // a recipient has to be chosen
            QCOMPARE(host.session()->transfers()->sendFiles(first->id(), {file.fileName()}), QString());
            clients[0]->showTab(ModePage::Files);
            QTRY_COMPARE(clients[0]->session()->transfers()->openOffers(), 1);
            QVERIFY(QDir(received.path()).isEmpty());
            shot(*clients[0], "client-files-offer");
            QCOMPARE(clients[1]->session()->transfers()->transfers().size(), 0);
            click(*clients[0], "accept");
            QTRY_VERIFY(QFile::exists(received.filePath(QStringLiteral("report.bin"))));
            QTRY_COMPARE(clients[0]->session()->transfers()->transfers().first().state, TransferManager::State::Completed);
            QCOMPARE(clients[1]->session()->transfers()->sendFiles(clients[1]->session()->transfers()->peers().first().id, {file.fileName()}), QString());
            QTRY_COMPARE(host.session()->transfers()->openOffers(), 1);
            shot(window, "host-files"); // the window has switched to the tab on its own
            const auto acceptButtons = host.findChildren<QPushButton *>(QStringLiteral("accept"));
            QCOMPARE(std::count_if(acceptButtons.begin(), acceptButtons.end(), [](auto *b) { return b->isVisible(); }), 1);

            host.showTab(ModePage::Main);
            // A guest disappears without saying goodbye.
            clients[2]->session()->disconnect();
            clients[2].reset();
            clients[1]->session()->stop();
            QTRY_COMPARE(host.session()->connectedGuests(), 2);
            shot(window, "host-reconnect");
            window.resize(440, 560);
            shot(window, "host-narrow");
            QCOMPARE(window.width(), 440);
            // Also with the wider fonts of other systems.
            QStringList tooWide;
            for (QWidget *page : {static_cast<QWidget *>(&host), static_cast<QWidget *>(clients[0].get())}) {
                for (QScrollArea *area : page->findChildren<QScrollArea *>()) {
                    const int width = area->widget()->minimumSizeHint().width();
                    if (width > 440)
                        tooWide.append(QStringLiteral("%1/%2: %3").arg(QLatin1String(page->metaObject()->className()),
                                                                       QLatin1String(area->widget()->metaObject()->className()))
                                           .arg(width));
                }
            }
            QVERIFY2(tooWide.isEmpty(), qPrintable(QStringLiteral("Cut off in narrow windows: ") + tooWide.join(QStringLiteral(", "))));

            // Without the signaling service the client keeps trying and says so.
            signaling.reset();
            QTRY_VERIFY(!host.session()->signalingOnline());
            QCOMPARE(host.session()->connectedGuests(), 2); // unaffected
            rights.close();
            host.session()->disconnectGuest(first->id());
            QTRY_VERIFY(!clients[0]->isBusy());
            clients[0]->showTab(ModePage::Main);
            click(*clients[0], "again");
            QTRY_VERIFY(find<QLabel>(*clients[0], "status")->text().contains(QLatin1String(" in ")));
            shot(*clients[0], "client-reconnect");
            click(*clients[0], "disconnect");
            QVERIFY(!clients[0]->isBusy());
            click(host, "toggle");
            QTRY_VERIFY(!clients[3]->isBusy());
            clients.clear();
        }
        AppSettings().save();
    }

    void agentConfigKeepsOthers()
    {
        QString error;
        const QByteArray merged = agentconfig::mergeMcpConfig(
            R"({"mcpServers":{"mine":{"command":"x"}},"other":1})", agentconfig::Agent::Pi, QStringLiteral("http://127.0.0.1:1/mcp"), &error);
        const QJsonObject root = QJsonDocument::fromJson(merged).object();
        QCOMPARE(root[QLatin1String("other")].toInt(), 1);
        QVERIFY(root[QLatin1String("mcpServers")].toObject().contains(QLatin1String("mine")));
        QVERIFY(root[QLatin1String("mcpServers")].toObject().contains(QLatin1String(agentconfig::ProviderId)));
        QVERIFY(agentconfig::mergeMcpConfig("{ // comment\n}", agentconfig::Agent::Pi, {}, &error).isEmpty());
        QVERIFY(!error.isEmpty());

        QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("sub/mcp.json"));
        QString backup;
        QVERIFY(agentconfig::writeWithBackup(path, "old", &backup, &error));
        QVERIFY(backup.isEmpty());
        QVERIFY(agentconfig::writeWithBackup(path, "new", &backup, &error));
        QFile saved(backup);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), "old");
    }
};

QTEST_MAIN(UiTest)
#include "tst_ui.moc"
