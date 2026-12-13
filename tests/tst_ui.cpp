// Operates both windows like a human. LLAMASHARE_SHOTS=<folder> produces screenshots.
#include "clientpage.h"
#include "fakellama.h"
#include "hostpage.h"
#include "mainwindow.h"
#include "settingsdialog.h"
#include "signalingserver.h"
#include "theme.h"
#include "tunnel.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QLineEdit>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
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

        HostPage host(&settings);
        ClientPage client(&clientSettings);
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
        QTRY_COMPARE(host.session()->path(), PeerLink::Path::Direct);
        QVERIFY(!invite->isEnabled());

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

        click(host, "disconnect");
        QTRY_VERIFY(!client.isBusy());
        QVERIFY(api->text().isEmpty());
        QTRY_VERIFY(invite->isEnabled());
        shot(client, "client-disconnected");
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
        HostPage host(&settings);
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
        HostPage host(&settings);
        ClientPage client(&settings);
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
        HostPage host(&settings);
        ClientPage client(&settings);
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
        QTRY_VERIFY_WITH_TIMEOUT(host.session()->config().signalingUrl.host().endsWith(QLatin1String(".trycloudflare.com"))
                                     && host.session()->state() == HostSession::State::Active, 180000);
        click(host, "invite");
        QTRY_VERIFY(clipboard().startsWith(QLatin1String("llamashare://")) && !clipboard().contains(QLatin1String("127.0.0.1")));
        find<QLineEdit>(client, "link")->setText(clipboard());
        click(client, "connect");
        QTRY_VERIFY_WITH_TIMEOUT(host.session()->hasGuest(), 20000);
        shot(host, "host-tunnel");
        click(host, "internet");
        QTRY_VERIFY(!host.isBusy() && !client.isBusy());
        QVERIFY(internet->text().contains(QLatin1String("Start")));
    }

    void invalidInvitation()
    {
        AppSettings settings;
        ClientPage client(&settings);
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
        HostPage host(&settings);
        host.show();
        click(host, "test");
        QTRY_VERIFY_WITH_TIMEOUT(find<QLabel>(host, "notice")->isVisible(), 10000);
        QVERIFY(!find<QPushButton>(host, "toggle")->isEnabled());
    }

    void windowsAndDialog()
    {
        MainWindow window;
        window.show();
        shot(window, "start");
        SettingsDialog dialog{AppSettings()};
        dialog.show();
        shot(dialog, "settings");
    }
};

QTEST_MAIN(UiTest)
#include "tst_ui.moc"
