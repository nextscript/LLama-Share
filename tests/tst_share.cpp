// Several guests, reconnecting, MCP tools and file transfer, end to end with real WebRTC.
#include "clientsession.h"
#include "fakellama.h"
#include "hostsession.h"
#include "mcplocalgateway.h"
#include "mcpmanager.h"
#include "mcppeerbridge.h"
#include "protocol.h"
#include "signalingserver.h"
#include "transfermanager.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using State = ClientSession::State;
using FileState = TransferManager::State;

// Forwards connections to a local port until the test cuts them.
class CuttableProxy : public QObject
{
public:
    explicit CuttableProxy(quint16 target)
    {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this, target] {
            QTcpSocket *in = server.nextPendingConnection();
            auto *out = new QTcpSocket(in);
            out->connectToHost(QHostAddress(QHostAddress::LocalHost), target);
            connect(in, &QTcpSocket::readyRead, out, [in, out] { out->write(in->readAll()); });
            connect(out, &QTcpSocket::readyRead, in, [in, out] { in->write(out->readAll()); });
            connect(out, &QTcpSocket::disconnected, in, [in] { in->disconnectFromHost(); });
            connect(in, &QTcpSocket::disconnected, in, &QObject::deleteLater);
        });
    }
    quint16 port() const { return server.serverPort(); }
    void cut()
    {
        const auto sockets = server.findChildren<QTcpSocket *>(Qt::FindDirectChildrenOnly);
        for (QTcpSocket *socket : sockets)
            socket->abort();
    }

private:
    QTcpServer server;
};

// HTTP MCP server that insists on the rules like the official SDK: streamed answers that stay open for
// a moment, the session from the first answer on and nothing before the handshake is complete.
class StrictMcpServer : public QObject
{
public:
    StrictMcpServer()
    {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *socket = server.nextPendingConnection();
            auto buffer = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
                *buffer += socket->readAll();
                const qsizetype end = buffer->indexOf("\r\n\r\n");
                if (end < 0)
                    return;
                const QByteArray head = buffer->left(end).toLower();
                const qsizetype at = head.indexOf("content-length: ");
                const qsizetype length = at < 0 ? 0 : head.mid(at + 16, head.indexOf("\r\n", at) < 0 ? -1 : head.indexOf("\r\n", at) - at - 16).toInt();
                if (buffer->size() >= end + 4 + length)
                    answer(socket, head, std::exchange(*buffer, {}).mid(end + 4));
            });
        });
    }
    QString url() const { return u"http://127.0.0.1:%1/mcp"_s.arg(server.serverPort()); }
    QStringList errors;

private:
    void answer(QTcpSocket *socket, const QByteArray &head, const QByteArray &body)
    {
        const auto plain = [socket](const char *status) {
            socket->write(QByteArray("HTTP/1.1 ") + status + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            socket->disconnectFromHost();
        };
        const auto stream = [socket](const QByteArray &json) {
            socket->write("HTTP/1.1 200 OK\r\nMcp-Session-Id: s1\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\ndata: " + json + "\n\n");
            QTimer::singleShot(150, socket, [socket] { socket->disconnectFromHost(); });
        };
        const QString method = QJsonDocument::fromJson(body).object()["method"_L1].toString();
        if (method == "initialize"_L1) {
            stream(R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-11-25","capabilities":{"tools":{}},"serverInfo":{"name":"strict","version":"1"}}})");
            return;
        }
        if (!head.contains("mcp-session-id: s1")) {
            errors.append(u"no session: "_s + method);
            plain("400 Bad Request");
        } else if (method == "notifications/initialized"_L1) {
            QTimer::singleShot(150, socket, [this, plain] { ready = true, plain("202 Accepted"); });
        } else if (!ready) {
            errors.append(u"too early: "_s + method);
            plain("400 Bad Request");
        } else if (method == "tools/list"_L1) {
            stream(R"({"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"one","inputSchema":{"type":"object"}}]}})");
        } else {
            plain("405 Method Not Allowed");
        }
    }
    QTcpServer server;
    bool ready = false;
};

class ShareTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> dir;
    std::unique_ptr<FakeLlama> llama;
    std::unique_ptr<SignalingServer> signaling;
    std::unique_ptr<McpManager> hostMcp;
    std::unique_ptr<HostSession> host;
    std::vector<std::unique_ptr<McpManager>> guestMcp;
    std::vector<std::unique_ptr<ClientSession>> guests;
    QNetworkAccessManager network;

    QUrl startSignaling(quint16 port = 0)
    {
        signaling.reset();
        SignalingConfig config;
        config.port = port;
        signaling = std::make_unique<SignalingServer>(config);
        if (!signaling->listen())
            qFatal("signaling port");
        return QUrl(u"ws://127.0.0.1:%1"_s.arg(signaling->port()));
    }

    void startHost(std::function<void(HostConfig &)> change = {})
    {
        HostConfig config;
        config.signalingUrl = startSignaling();
        config.serverUrl = llama->url();
        config.model = u"test-model"_s;
        config.limits.setContext(4096);
        if (change)
            change(config);
        // Listeners take "idle" for "could not start", as the CLI does.
        bool idleSeen = false;
        const auto watch = connect(host.get(), &HostSession::changed, this,
                                   [&] { idleSeen = idleSeen || host->state() == HostSession::State::Idle; });
        host->start(config);
        QTRY_COMPARE(host->state(), HostSession::State::Active);
        disconnect(watch);
        QVERIFY(!idleSeen);
    }

    QString invite()
    {
        QSignalSpy spy(host.get(), &HostSession::invitationReady);
        host->requestInvitation();
        return spy.isEmpty() && !spy.wait() ? QString() : spy.first().first().toString();
    }

    static ClientConfig clientConfig(const QString &link, const QString &name)
    {
        ClientConfig config;
        config.invitation = link;
        config.guestName = name;
        config.port = 0;
        config.reconnect.minDelayMs = 50;
        config.reconnect.maxDelayMs = 200;
        config.reconnect.fastAttempts = 100;
        return config;
    }

    ClientSession *addGuest(const QString &link = {}, bool withMcp = false)
    {
        guests.push_back(std::make_unique<ClientSession>());
        ClientSession *guest = guests.back().get();
        if (withMcp) {
            guestMcp.push_back(std::make_unique<McpManager>());
            guestMcp.back()->setActive(true);
            guest->setMcpManager(guestMcp.back().get());
        }
        guest->transfers()->setFolder(dir->filePath(u"guest%1"_s.arg(guests.size())));
        guest->start(clientConfig(link.isEmpty() ? invite() : link, u"Guest %1"_s.arg(guests.size())));
        return guest;
    }

    // Connected, and the access for returning has been handed over.
    bool isReady(ClientSession *guest)
    {
        GuestContext *context = host->guest(guest->guestId());
        return guest->state() == State::Connected && guest->canReconnect() && context && context->canReconnect();
    }

    GuestContext *contextOf(ClientSession *guest) { return host->guest(guest->guestId()); }

    static PeerLink *linkOf(ClientSession *guest) { return guest->findChild<PeerLink *>(); }

    static void loseConnection(ClientSession *guest) { Q_EMIT linkOf(guest)->closed(u"lost"_s); }

    QNetworkReply *chat(ClientSession *guest, const QString &text)
    {
        QNetworkRequest request(QUrl(guest->apiUrl() + u"/chat/completions"_s));
        request.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
        request.setRawHeader("Authorization", "Bearer " + guest->token());
        const QJsonObject body{{u"model"_s, u"test-model"_s},
                               {u"stream"_s, true},
                               {u"messages"_s, QJsonArray{QJsonObject{{u"role"_s, u"user"_s}, {u"content"_s, text}}}}};
        QNetworkReply *reply = network.post(request, QJsonDocument(body).toJson());
        reply->setParent(this);
        return reply;
    }

    static int status(QNetworkReply *reply)
    {
        return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }

    QString chatText(int index) const
    {
        return QJsonDocument::fromJson(llama->chats.value(index))["messages"_L1][0]["content"_L1].toString();
    }

    static McpServerConfig fakeServer(const QString &id = u"fake"_s)
    {
        McpServerConfig config;
        config.id = id;
        config.command = QCoreApplication::applicationDirPath() + u"/fakemcp"_s;
#ifdef Q_OS_WIN
        config.command += u".exe"_s;
#endif
        config.env.insert(u"FAKE_VALUE"_s, u"geheim"_s);
        config.enabled = true;
        return config;
    }

    static QString text(const McpReply &reply)
    {
        return QJsonDocument::fromJson(reply.result)["content"_L1][0]["text"_L1].toString();
    }

    QString writeFile(const QString &name, qint64 size, quint32 seed = 1)
    {
        const QString path = dir->filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            qFatal("test file");
        QRandomGenerator random(seed);
        for (qint64 left = size; left > 0;) {
            QByteArray block(int(qMin<qint64>(left, 1024 * 1024)), Qt::Uninitialized);
            for (char &c : block)
                c = char(random.generate());
            file.write(block);
            left -= block.size();
        }
        return path;
    }

    static QByteArray hashOf(const QString &path)
    {
        QFile file(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result() : QByteArray();
    }

    static FileState stateOf(const TransferManager *files, qsizetype index = 0)
    {
        return files->transfers().value(index).state;
    }

private Q_SLOTS:
    void init()
    {
        dir = std::make_unique<QTemporaryDir>();
        llama = std::make_unique<FakeLlama>();
        hostMcp = std::make_unique<McpManager>();
        host = std::make_unique<HostSession>();
        host->setMcpManager(hostMcp.get());
        host->transfers()->setFolder(dir->filePath(u"host"_s));
    }

    void cleanup()
    {
        guests.clear();
        guestMcp.clear();
        host.reset();
        hostMcp.reset();
        signaling.reset();
        llama.reset();
        dir.reset();
    }

    // ---------- Several guests

    void fourGuestsThenFull()
    {
        startHost();
        QStringList links;
        for (int i = 0; i < 5; ++i)
            links.append(invite());
        QCOMPARE(QSet<QString>(links.begin(), links.end()).size(), 5);
        for (int i = 0; i < 4; ++i)
            addGuest(links[i]);
        for (int i = 0; i < 4; ++i)
            QTRY_VERIFY_WITH_TIMEOUT(isReady(guests[i].get()), 20000);
        QCOMPARE(host->connectedGuests(), 4);
        QTRY_COMPARE(host->invitations().size(), 1);

        ClientSession *fifth = addGuest(links[4]);
        QTRY_VERIFY(fifth->state() != State::Connecting);
        QCOMPARE(fifth->state(), State::Disconnected);
        QCOMPARE(host->connectedGuests(), 4);

        // Its invitation is still valid as soon as there is room. Only the chosen guest leaves.
        host->disconnectGuest(guests[1]->guestId());
        QTRY_COMPARE(guests[1]->state(), State::Disconnected);
        QCOMPARE(host->connectedGuests(), 3);
        QTest::qWait(100);
        fifth->start(clientConfig(links[4], u"Fifth"_s));
        QTRY_COMPARE_WITH_TIMEOUT(fifth->state(), State::Connected, 15000);

        // Everyone gets their own answer.
        QCOMPARE(guests[0]->state(), State::Connected);
        for (int i : {0, 2, 3, 4}) {
            QNetworkReply *reply = chat(guests[i].get(), u"x"_s);
            QTRY_VERIFY(reply->isFinished());
            QCOMPARE(status(reply), 200);
        }
    }

    void shareSurvivesWithoutGuests()
    {
        startHost();
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        guest->stop();
        QTRY_COMPARE(host->connectedGuests(), 0);
        QVERIFY(host->signalingOnline());
        QCOMPARE(host->state(), HostSession::State::Active);
        ClientSession *next = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(next), 15000);
    }

    void guestsTakeTurns()
    {
        startHost();
        addGuest();
        addGuest();
        QTRY_COMPARE_WITH_TIMEOUT(host->connectedGuests(), 2, 15000);
        QTRY_VERIFY(guests[0]->state() == State::Connected && guests[1]->state() == State::Connected);
        llama->hold = true;
        chat(guests[0].get(), u"a1"_s);
        QTRY_COMPARE(llama->chats.size(), 1);
        chat(guests[0].get(), u"a2"_s);
        QTRY_COMPARE(host->waitingRequests(), 1);
        chat(guests[0].get(), u"a3"_s);
        QTRY_COMPARE(host->waitingRequests(), 2);
        chat(guests[1].get(), u"b1"_s);
        QTRY_COMPARE(host->waitingRequests(), 3);
        QCOMPARE(host->activeRequests(), 1);
        for (int i = 2; i <= 4; ++i) {
            llama->finishHeld();
            QTRY_COMPARE(llama->chats.size(), i);
        }
        llama->finishHeld();
        QCOMPARE(QStringList({chatText(0), chatText(1), chatText(2), chatText(3)}),
                 QStringList({u"a1"_s, u"b1"_s, u"a2"_s, u"a3"_s}));
        QTRY_COMPARE(contextOf(guests[0].get())->stats().requests, 3);
        QCOMPARE(contextOf(guests[1].get())->stats().requests, 1);
    }

    void modelPermissionIsPerGuest()
    {
        startHost();
        addGuest();
        addGuest();
        QTRY_COMPARE_WITH_TIMEOUT(host->connectedGuests(), 2, 15000);
        QTRY_VERIFY(guests[0]->state() == State::Connected && guests[1]->state() == State::Connected);
        GuestPermissions none;
        none.model = false;
        contextOf(guests[0].get())->setPermissions(none);
        QNetworkReply *refused = chat(guests[0].get(), u"x"_s);
        QNetworkReply *allowed = chat(guests[1].get(), u"x"_s);
        QTRY_VERIFY(refused->isFinished() && allowed->isFinished());
        QCOMPARE(status(refused), 403);
        QCOMPARE(status(allowed), 200);
    }

    // ---------- Returning

    void guestReturnsAfterLoss()
    {
        startHost();
        ClientSession *guest = addGuest();
        ClientSession *other = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest) && isReady(other), 15000);
        const QString id = guest->guestId(), url = guest->apiUrl();
        const QByteArray token = guest->token(), oldSecret = guest->access().credential.secret;
        const quint32 generation = contextOf(guest)->generation();

        llama->hold = true;
        QNetworkReply *othersStream = chat(other, u"long"_s);
        QTRY_VERIFY(othersStream->bytesAvailable() > 0);

        loseConnection(guest);
        QCOMPARE(guest->state(), State::Reconnecting);
        QCOMPARE(guest->apiUrl(), url);
        QNetworkReply *meanwhile = chat(guest, u"x"_s);
        QTRY_VERIFY(meanwhile->isFinished());
        QCOMPARE(status(meanwhile), 503);
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 20000);

        QCOMPARE(guest->guestId(), id);
        QCOMPARE(guest->apiUrl(), url);
        QCOMPARE(guest->token(), token);
        QVERIFY(contextOf(guest)->generation() > generation);
        QTRY_VERIFY(guest->access().credential.secret != oldSecret); // used once
        QCOMPARE(host->guests().size(), 2);
        // The other guest has not noticed anything, not even in the middle of an answer.
        QCOMPARE(other->state(), State::Connected);
        QVERIFY(!othersStream->isFinished());
        llama->finishHeld();
        QTRY_VERIFY(othersStream->isFinished());
        QCOMPARE(othersStream->error(), QNetworkReply::NoError);
        QCOMPARE(llama->chats.size(), 1); // nothing was repeated
    }

    void savedAccessWorksOnce()
    {
        startHost();
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        const SavedAccess access = SavedAccess::fromJson(guest->access().toJson());
        QVERIFY(access.isValid());
        guest->stop();
        QTRY_COMPARE(host->connectedGuests(), 0);

        ClientSession restarted;
        restarted.resume(clientConfig({}, u"Restarted"_s), access);
        QTRY_VERIFY2_WITH_TIMEOUT(restarted.state() == State::Connected, qPrintable(restarted.reason()), 5000);
        QCOMPARE(restarted.token(), access.localToken);
        QTRY_VERIFY(isReady(&restarted));
        QTRY_VERIFY(restarted.access().credential.secret != access.credential.secret);

        // After the handover, the old access is worthless.
        ClientSession copy;
        copy.resume(clientConfig({}, u"Copy"_s), access);
        QTRY_COMPARE(copy.state(), State::Disconnected);
        QVERIFY(!copy.canReconnect());
        QCOMPARE(restarted.state(), State::Connected);
    }

    void revokedGuestStaysOut()
    {
        startHost();
        ClientSession *guest = addGuest();
        ClientSession *other = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest) && isReady(other), 15000);
        const SavedAccess access = guest->access();
        host->revokeGuest(guest->guestId());
        QTRY_COMPARE(guest->state(), State::Disconnected);
        QVERIFY(!guest->canReconnect());
        ClientSession again;
        again.resume(clientConfig({}, u"Again"_s), access);
        QTRY_COMPARE(again.state(), State::Disconnected);
        QVERIFY(!again.canReconnect());
        QCOMPARE(host->guests().size(), 1);
        QCOMPARE(other->state(), State::Connected);
    }

    void disconnectedGuestMayReturnManually()
    {
        startHost();
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        host->disconnectGuest(guest->guestId());
        QTRY_COMPARE(guest->state(), State::Disconnected);
        QTest::qWait(400);
        QCOMPARE(guest->state(), State::Disconnected); // not on its own
        guest->reconnectNow();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        QCOMPARE(host->guests().size(), 1);
    }

    // The service restarts and forgets everything. Connected guests get a new access for the new room.
    void signalingRestart()
    {
        startHost();
        const quint16 port = signaling->port();
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        const QString share = guest->access().credential.share;
        signaling.reset();
        QTRY_VERIFY(!host->signalingOnline());
        QCOMPARE(guest->state(), State::Connected);
        startSignaling(port);
        QTRY_VERIFY_WITH_TIMEOUT(host->signalingOnline(), 15000);
        QTRY_VERIFY(guest->access().credential.share != share);
        QTRY_VERIFY(isReady(guest));
        loseConnection(guest);
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 20000);
    }

    // A short interruption between host and service: the same room, guests and invitations included.
    void hostReturnsToItsRoom()
    {
        const QUrl service = startSignaling();
        CuttableProxy proxy(quint16(service.port()));
        HostConfig config;
        config.signalingUrl = QUrl(u"ws://127.0.0.1:%1"_s.arg(proxy.port()));
        config.serverUrl = llama->url();
        config.model = u"test-model"_s;
        host->start(config);
        QTRY_COMPARE(host->state(), HostSession::State::Active);
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        const QString share = guest->access().credential.share, link = invite();
        proxy.cut();
        QTRY_VERIFY(!host->signalingOnline());
        loseConnection(guest);
        QTRY_VERIFY_WITH_TIMEOUT(host->signalingOnline(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 20000);
        QCOMPARE(guest->access().credential.share, share);
        ClientSession *second = addGuest(link);
        QTRY_VERIFY_WITH_TIMEOUT(isReady(second), 15000);
    }

    void newTunnelAddress()
    {
        startHost();
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        SignalingServer second{SignalingConfig{.port = 0}};
        QVERIFY(second.listen());
        const QUrl url(u"ws://127.0.0.1:%1"_s.arg(second.port()));
        host->moveSignaling(url);
        QTRY_COMPARE(guest->access().credential.signalingUrl, url);
        QTRY_VERIFY(isReady(guest));
        QCOMPARE(guest->state(), State::Connected);
        signaling.reset();
        loseConnection(guest);
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 20000);
        guests.clear();
        host.reset();
    }

    void reservationExpires()
    {
        startHost([](HostConfig &config) {
            config.maxGuests = 1;
            config.reserveSeconds = 1;
        });
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        const QString link = invite();
        guest->setAutoReconnect(false);
        loseConnection(guest);
        QTRY_COMPARE(host->connectedGuests(), 0);
        QCOMPARE(host->usedSlots(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(host->usedSlots(), 0, 5000);
        ClientSession *next = addGuest(link);
        QTRY_VERIFY_WITH_TIMEOUT(isReady(next), 15000);
    }

    // ---------- MCP

    void localServer()
    {
        qputenv("LLAMASHARE_TEST_LEAK", "leak");
        hostMcp->putServer(fakeServer());
        QCOMPARE(hostMcp->client(u"fake"_s)->state(), McpClient::State::Off); // nothing starts by itself
        hostMcp->setActive(true);
        McpClient *client = hostMcp->client(u"fake"_s);
        QTRY_COMPARE(client->state(), McpClient::State::Ready);
        QCOMPARE(client->tools().size(), 8); // both pages
        QCOMPARE(client->protocolVersion(), u"2025-06-18"_s);

        McpReply reply;
        int answers = 0;
        const auto done = [&](const McpReply &r) { reply = r, ++answers; };
        hostMcp->call(nullptr, u"fake"_s, u"env"_s, "{}", done);
        QTRY_COMPARE(answers, 1);
        QCOMPARE(text(reply), u"geheim|"_s); // only what was configured

        hostMcp->call(nullptr, u"fake"_s, u"echo"_s, "{}", done);
        QTRY_COMPARE(answers, 2);
        QVERIFY(!reply.ok && reply.message.contains("text"_L1)); // required argument is missing

        const quint64 hanging = hostMcp->call(nullptr, u"fake"_s, u"hang"_s, "{}", done);
        QTest::qWait(50);
        hostMcp->cancelCall(hanging);
        QTRY_VERIFY(client->diagnostics().contains("cancelled"_L1));
        QCOMPARE(answers, 2);

        hostMcp->call(nullptr, u"fake"_s, u"grow"_s, "{}", done);
        QTRY_COMPARE(client->tools().size(), 9); // list_changed

        hostMcp->call(nullptr, u"fake"_s, u"exit"_s, "{}", done);
        QTRY_COMPARE(client->state(), McpClient::State::Failed);
        QCOMPARE(answers, 4); // the open call was answered with an error
        QVERIFY(!reply.ok);

        McpServerConfig slow = fakeServer(u"slow"_s);
        slow.timeoutSeconds = 1;
        hostMcp->putServer(slow);
        QTRY_COMPARE(hostMcp->client(u"slow"_s)->state(), McpClient::State::Ready);
        hostMcp->call(nullptr, u"slow"_s, u"hang"_s, "{}", done);
        QTRY_COMPARE(answers, 5);
        QVERIFY(reply.message.contains("did not answer"_L1));

        McpServerConfig missing = fakeServer(u"missing"_s);
        missing.command = u"no-such-program-here"_s;
        hostMcp->putServer(missing);
        QTRY_COMPARE(hostMcp->client(u"missing"_s)->state(), McpClient::State::Failed);
        qunsetenv("LLAMASHARE_TEST_LEAK");
    }

    void remoteToolsNeedPermission()
    {
        hostMcp->setActive(true);
        hostMcp->putServer(fakeServer());
        QTRY_COMPARE(hostMcp->client(u"fake"_s)->state(), McpClient::State::Ready);
        startHost();
        ClientSession *a = addGuest({}, true);
        ClientSession *b = addGuest({}, true);
        QTRY_VERIFY_WITH_TIMEOUT(isReady(a) && isReady(b), 15000);
        QTRY_VERIFY(a->mcpBridge()->isAttached() && b->mcpBridge()->isAttached());

        // Neither the permission for the guest nor the one for the tool is enough on its own.
        GuestPermissions permissions;
        permissions.mcpTools = {u"fake/echo"_s, u"fake/count"_s, u"fake/hang"_s};
        contextOf(a)->setPermissions(permissions);
        QTest::qWait(200);
        QVERIFY(a->mcpBridge()->remoteTools().isEmpty());
        hostMcp->setShare(u"fake"_s, u"echo"_s, McpShare::Ask);
        hostMcp->setShare(u"fake"_s, u"count"_s, McpShare::Allow);
        hostMcp->setShare(u"fake"_s, u"hang"_s, McpShare::Allow);
        hostMcp->setShare(u"fake"_s, u"env"_s, McpShare::Allow); // not permitted for anyone
        QTRY_COMPARE(a->mcpBridge()->remoteTools().size(), 3);
        QVERIFY(b->mcpBridge()->remoteTools().isEmpty());

        McpReply reply;
        int answers = 0;
        const auto done = [&](const McpReply &r) { reply = r, ++answers; };
        a->mcpBridge()->callRemote(u"fake"_s, u"env"_s, "{}", done);
        QTRY_COMPARE(answers, 1);
        QVERIFY(!reply.ok);
        b->mcpBridge()->callRemote(u"fake"_s, u"count"_s, "{}", done);
        QTRY_COMPARE(answers, 2);
        QVERIFY(!reply.ok);

        // Confirmation: declined, then allowed
        QSignalSpy asks(hostMcp.get(), &McpManager::confirmationNeeded);
        a->mcpBridge()->callRemote(u"fake"_s, u"echo"_s, R"({"text":"hi"})", done);
        QTRY_COMPARE(asks.size(), 1);
        auto ask = asks.takeFirst().first().value<McpManager::Confirmation>();
        QCOMPARE(ask.peer, u"Guest 1"_s);
        QCOMPARE(ask.arguments, QByteArray(R"({"text":"hi"})"));
        hostMcp->answerConfirmation(ask.id, false);
        QTRY_COMPARE(answers, 3);
        QVERIFY(!reply.ok);
        a->mcpBridge()->callRemote(u"fake"_s, u"echo"_s, R"({"text":"hi"})", done);
        QTRY_COMPARE(asks.size(), 1);
        hostMcp->answerConfirmation(asks.takeFirst().first().value<McpManager::Confirmation>().id, true);
        QTRY_COMPARE(answers, 4);
        QCOMPARE(text(reply), u"hi"_s);

        // Each guest has its own server process.
        contextOf(b)->setPermissions(permissions);
        QTRY_COMPARE(b->mcpBridge()->remoteTools().size(), 3);
        for (int i = 0; i < 2; ++i) {
            a->mcpBridge()->callRemote(u"fake"_s, u"count"_s, "{}", done);
            QTRY_COMPARE(answers, 5 + i);
        }
        QCOMPARE(text(reply), u"2"_s);
        b->mcpBridge()->callRemote(u"fake"_s, u"count"_s, "{}", done);
        QTRY_COMPARE(answers, 7);
        QCOMPARE(text(reply), u"1"_s);

        // Withdrawing ends running calls.
        a->mcpBridge()->callRemote(u"fake"_s, u"hang"_s, "{}", done);
        QTest::qWait(100);
        contextOf(a)->setPermissions({});
        QTRY_COMPARE(answers, 8);
        QVERIFY(!reply.ok);
        QTRY_VERIFY(a->mcpBridge()->remoteTools().isEmpty());
        QCOMPARE(b->mcpBridge()->remoteTools().size(), 3);

        // A lost connection does as well, without a repetition.
        b->mcpBridge()->callRemote(u"fake"_s, u"hang"_s, "{}", done);
        QTest::qWait(50);
        loseConnection(b);
        QTRY_COMPARE(answers, 9);
        QVERIFY(reply.message.contains("not known whether"_L1));
        QTRY_VERIFY_WITH_TIMEOUT(isReady(b), 20000);
        QTRY_COMPARE(b->mcpBridge()->remoteTools().size(), 3); // the permissions belong to the guest
    }

    void guestSharesToolsWithHost()
    {
        hostMcp->setActive(true);
        startHost();
        ClientSession *guest = addGuest({}, true);
        McpManager *tools = guestMcp.back().get();
        tools->putServer(fakeServer());
        tools->setShare(u"fake"_s, u"image"_s, McpShare::Allow);
        guest->mcpBridge()->setAllowAllShared(true);
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        McpPeerBridge *bridge = contextOf(guest)->mcpBridge();
        QTRY_COMPARE(bridge->remoteTools().size(), 1);

        // The host's agent finds the tool at the host's gateway. Binary data does not end up in the chat.
        McpLocalGateway gateway(hostMcp.get());
        QVERIFY(gateway.listen(0, "0123456789abcdef"));
        McpServerConfig http;
        http.id = u"gateway"_s;
        http.transport = McpServerConfig::Transport::Http;
        http.url = gateway.url();
        http.headers.insert(u"Authorization"_s, u"Bearer 0123456789abcdef"_s);
        McpClient agent(http);
        agent.open();
        QTRY_COMPARE(agent.state(), McpClient::State::Ready);
        QCOMPARE(agent.tools().size(), 1);
        QVERIFY(agent.tools().first().description.contains("other computer"_L1));
        McpReply reply;
        bool finished = false;
        agent.callTool(agent.tools().first().name, "{}", [&](const McpReply &r) { reply = r, finished = true; });
        QTRY_VERIFY(finished);
        QVERIFY(reply.ok);
        QVERIFY(text(reply).contains("not transferred"_L1));
        QVERIFY(!reply.result.contains(QByteArray("PNGDATA").toBase64()));
    }

    void strictHttpServer()
    {
        StrictMcpServer server;
        McpServerConfig http;
        http.id = u"strict"_s;
        http.transport = McpServerConfig::Transport::Http;
        http.url = server.url();
        McpClient client(http);
        client.open();
        QTRY_VERIFY(client.state() == McpClient::State::Ready || client.state() == McpClient::State::Failed);
        QCOMPARE(server.errors, QStringList());
        QCOMPARE(client.error(), QString());
        QCOMPARE(client.tools().size(), 1);
    }

    void gateway()
    {
        hostMcp->setActive(true);
        hostMcp->putServer(fakeServer());
        hostMcp->putServer(fakeServer(u"second"_s));
        McpLocalGateway gateway(hostMcp.get());
        gateway.setArtifactFolder(dir->filePath(u"artifacts"_s));
        const QByteArray token = "0123456789abcdef";
        QVERIFY(gateway.listen(0, token));
        QTRY_COMPARE(hostMcp->readyServers(), 2);

        const auto post = [&](const QByteArray &authorization, const QByteArray &origin) {
            QNetworkRequest request{QUrl(gateway.url())};
            request.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
            if (!authorization.isEmpty())
                request.setRawHeader("Authorization", authorization);
            if (!origin.isEmpty())
                request.setRawHeader("Origin", origin);
            QNetworkReply *reply = network.post(request, R"({"jsonrpc":"2.0","id":1,"method":"ping"})");
            reply->setParent(this);
            QSignalSpy(reply, &QNetworkReply::finished).wait();
            return status(reply);
        };
        QCOMPARE(post({}, {}), 401);
        QCOMPARE(post("Bearer wrong", {}), 401);
        QCOMPARE(post("Bearer " + token, "https://example.com"), 403);
        QCOMPARE(post("Bearer " + token, {}), 200);

        McpServerConfig http;
        http.id = u"gateway"_s;
        http.transport = McpServerConfig::Transport::Http;
        http.url = gateway.url();
        http.headers.insert(u"Authorization"_s, QString::fromLatin1("Bearer " + token));
        McpClient agent(http);
        agent.open();
        QTRY_COMPARE(agent.state(), McpClient::State::Ready);
        QCOMPARE(agent.tools().size(), 16); // same tools on two servers, all names unique
        QSet<QString> names;
        for (const McpTool &tool : agent.tools())
            names.insert(tool.name);
        QCOMPARE(names.size(), 16);
        QVERIFY(names.contains(u"fake__echo"_s));

        McpReply reply;
        int answers = 0;
        const auto done = [&](const McpReply &r) { reply = r, ++answers; };
        agent.callTool(u"second__echo"_s, R"({"text":"Grüße"})", done);
        QTRY_COMPARE(answers, 1);
        QCOMPARE(text(reply), u"Grüße"_s);
        bool progress = false;
        agent.callTool(u"fake__progress"_s, "{}", done, [&](const QByteArray &) { progress = true; });
        QTRY_COMPARE(answers, 2);
        QVERIFY(progress);
        agent.callTool(u"fake__image"_s, "{}", done);
        QTRY_COMPARE(answers, 3);
        QVERIFY(text(reply).contains("saved as"_L1));
        QCOMPARE(QDir(dir->filePath(u"artifacts"_s)).entryList(QDir::Files).size(), 1);
        agent.request(u"prompts/get"_s, R"({"name":"fake__greet"})", done);
        QTRY_COMPARE(answers, 4);
        QVERIFY(reply.result.contains("got greet"));
        agent.request(u"resources/list"_s, "{}", done);
        QTRY_COMPARE(answers, 5);
        agent.request(u"resources/read"_s, "{\"uri\":\"test://one\"}", done);
        QTRY_COMPARE(answers, 6);
        QVERIFY(reply.result.contains("content"));

        // Cancelling reaches the server, and changed tools reach the agent.
        const quint64 hanging = agent.callTool(u"fake__hang"_s, "{}", done);
        QTest::qWait(100);
        agent.cancel(hanging);
        QTRY_VERIFY(hostMcp->client(u"fake"_s)->diagnostics().contains("cancelled"_L1));
        hostMcp->setEnabled(u"second"_s, false);
        QTRY_COMPARE(agent.tools().size(), 8);
    }

    // ---------- Files

    void filesInBothDirections()
    {
        startHost();
        ClientSession *guest = addGuest();
        ClientSession *other = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest) && isReady(other), 15000);
        TransferManager *here = host->transfers(), *there = guest->transfers();
        QTRY_VERIFY(here->peers().size() == 2 && there->peers().size() == 1);

        const QStringList toGuest{writeFile(u"empty.bin"_s, 0), writeFile(u"one.bin"_s, 1, 2),
                                  writeFile(u"chunk.bin"_s, transfer::ChunkSize, 3),
                                  writeFile(u"chunk1.bin"_s, transfer::ChunkSize + 1, 4),
                                  writeFile(u"große datei.bin"_s, 30 * 1024 * 1024 + 7, 5)};
        const QString toHost = writeFile(u"back.bin"_s, 20 * 1024 * 1024, 6);
        QCOMPARE(here->sendFiles(guest->guestId(), toGuest), QString());
        QCOMPARE(there->sendFiles(guest->guestId(), {toHost}), QString());
        QTRY_COMPARE(there->transfers().size(), 6);
        QTRY_COMPARE(here->transfers().size(), 6);
        QVERIFY(other->transfers()->transfers().isEmpty());
        QTest::qWait(200);
        QVERIFY(!QDir(there->folder()).exists()); // nothing arrives without consent

        llama->hold = true;
        QNetworkReply *stream = chat(guest, u"meanwhile"_s);
        for (TransferManager *files : {here, there}) {
            for (const auto &transfer : files->transfers())
                files->accept(transfer.key); // only affects incoming ones
        }
        QTRY_VERIFY(stream->bytesAvailable() > 0);
        const auto allDone = [](const TransferManager *files) {
            const auto list = files->transfers();
            return std::all_of(list.begin(), list.end(), [](const auto &t) { return t.state == FileState::Completed; });
        };
        QTRY_VERIFY_WITH_TIMEOUT(allDone(here) && allDone(there), 60000);
        llama->finishHeld();
        for (const QString &path : toGuest)
            QCOMPARE(hashOf(there->folder() + u'/' + QFileInfo(path).fileName()), hashOf(path));
        QCOMPARE(hashOf(here->folder() + u"/back.bin"_s), hashOf(toHost));
        QVERIFY(QDir(there->folder()).entryList({u"*part"_s}, QDir::Files).isEmpty());

        // The same name again: the first file stays as it is.
        here->clearFinished();
        there->clearFinished();
        here->sendFiles(guest->guestId(), {toGuest[1]});
        QTRY_COMPARE(there->transfers().size(), 1);
        there->accept(there->transfers().first().key);
        QTRY_COMPARE(stateOf(there), FileState::Completed);
        QVERIFY(there->transfers().first().path.endsWith("one (1).bin"_L1));
    }

    void pauseCancelReject()
    {
        startHost();
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        TransferManager *here = host->transfers(), *there = guest->transfers();
        QTRY_VERIFY(!here->peers().isEmpty() && !there->peers().isEmpty());
        TransferLimits slow;
        slow.bytesPerSecond = 4 * 1024 * 1024;
        here->setLimits(slow);
        const QString path = writeFile(u"a.bin"_s, 6 * 1024 * 1024);
        here->sendFiles(guest->guestId(), {path, path});
        QTRY_COMPARE(there->transfers().size(), 2);
        there->reject(there->transfers()[1].key);
        QTRY_COMPARE(stateOf(here, 1), FileState::Rejected);

        const quint64 key = there->transfers()[0].key;
        there->accept(key);
        QTRY_VERIFY(there->transfer(key).confirmed > 0);
        there->pause(key);
        QTRY_VERIFY(here->transfers()[0].pausedThere);
        QTest::qWait(300);
        const qint64 position = there->transfer(key).confirmed;
        QTest::qWait(500);
        QCOMPARE(there->transfer(key).confirmed, position);
        QVERIFY(position < 6 * 1024 * 1024);
        there->resume(key);
        QTRY_VERIFY(there->transfer(key).confirmed > position);
        here->cancel(here->transfers()[0].key);
        QTRY_COMPARE(there->transfer(key).state, FileState::Cancelled);
        QTRY_VERIFY(QDir(there->folder()).entryList(QDir::Files).isEmpty()); // nothing is left behind
    }

    void continuesAfterReconnect()
    {
        startHost();
        ClientSession *guest = addGuest();
        ClientSession *other = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest) && isReady(other), 15000);
        TransferManager *here = host->transfers(), *there = guest->transfers();
        QTRY_VERIFY(here->peers().size() == 2 && !there->peers().isEmpty() && !other->transfers()->peers().isEmpty());
        TransferLimits slow;
        slow.bytesPerSecond = 4 * 1024 * 1024;
        there->setLimits(slow);
        const QString path = writeFile(u"long.bin"_s, 6 * 1024 * 1024);
        there->sendFiles(guest->guestId(), {path});
        QTRY_COMPARE(here->transfers().size(), 1);
        const quint64 key = here->transfers().first().key;
        here->accept(key);
        QTRY_VERIFY(here->transfer(key).confirmed > 1024 * 1024);
        loseConnection(guest);
        QTRY_COMPARE(here->transfer(key).state, FileState::Interrupted);

        // Another guest cannot take over the transfer with its ID: it becomes an ordinary new offer.
        const QUuid id = here->transfer(key).id;
        linkOf(other)->sendOn(QLatin1String(protocol::FileControlChannel),
                              QJsonDocument(QJsonObject{{u"t"_s, u"offer"_s}, {u"v"_s, 1}, {u"name"_s, u"long.bin"_s},
                                                        {u"id"_s, id.toString(QUuid::WithoutBraces)},
                                                        {u"size"_s, QString::number(6 * 1024 * 1024)},
                                                        {u"again"_s, true}}).toJson());
        QTRY_COMPARE(here->transfers().size(), 2);
        QCOMPARE(here->transfers()[1].peerId, other->guestId());
        QVERIFY(!here->transfers()[1].continuation);

        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 20000);
        QTRY_COMPARE(here->transfer(key).state, FileState::Offered); // consent is asked for again
        QVERIFY(here->transfer(key).continuation);
        const qint64 part = here->transfer(key).confirmed;
        QVERIFY(part > 1024 * 1024);
        here->accept(key);
        QTRY_VERIFY(here->transfer(key).state == FileState::Active);
        QVERIFY(here->transfer(key).confirmed >= part);
        QTRY_COMPARE_WITH_TIMEOUT(here->transfer(key).state, FileState::Completed, 20000);
        QCOMPARE(hashOf(here->folder() + u"/long.bin"_s), hashOf(path));
    }

    void refusesBadTransfers()
    {
        startHost();
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        TransferManager *here = host->transfers(), *there = guest->transfers();
        QTRY_VERIFY(!here->peers().isEmpty() && !there->peers().isEmpty());

        // The disk is "full", the file is too large.
        TransferLimits limits;
        limits.reserveBytes = Q_INT64_C(1) << 58;
        limits.maxFileBytes = 100;
        here->setLimits(limits);
        there->sendFiles(guest->guestId(), {writeFile(u"small.bin"_s, 50), writeFile(u"big.bin"_s, 101)});
        QTRY_COMPARE(stateOf(there, 1), FileState::Rejected);
        here->accept(here->transfers().first().key);
        QTRY_COMPARE(stateOf(there, 0), FileState::Failed);
        QVERIFY(there->transfers()[0].error.contains("disk space"_L1));
        here->setLimits({});
        here->clearFinished();

        // A guest that does not keep to the rules: a path as a name, gaps, too much data, a wrong hash.
        PeerLink *link = linkOf(guest);
        const auto control = [&](const QUuid &id, QJsonObject message) {
            message.insert(u"id"_s, id.toString(QUuid::WithoutBraces));
            link->sendOn(QLatin1String(protocol::FileControlChannel), QJsonDocument(message).toJson());
        };
        const auto data = [&](const QUuid &id, qint64 offset, const QByteArray &bytes) {
            link->sendOn(QLatin1String(protocol::FileDataChannel), transfer::encodeChunk(id, offset, bytes));
        };
        const auto offered = [&](const QUuid &id) {
            control(id, {{u"t"_s, u"offer"_s}, {u"v"_s, 1}, {u"name"_s, u"..\\..\\evil.exe"_s}, {u"size"_s, u"10"_s}});
            [&] { QTRY_VERIFY(!here->transfers().isEmpty()); }();
            return here->transfers().first().key;
        };
        for (int round = 0; round < 4; ++round) {
            const QUuid id = QUuid::createUuid();
            const quint64 key = offered(id);
            QCOMPARE(here->transfer(key).name, u"evil.exe"_s);
            data(id, 0, "early"); // not accepted yet
            QTest::qWait(50);
            QCOMPARE(here->transfer(key).confirmed, 0);
            here->accept(key);
            QTRY_COMPARE(here->transfer(key).state, FileState::Active);
            if (round == 0) {
                data(id, 5, "xxxxx");
            } else if (round == 1) {
                data(id, 0, "xxxxxxxxxxx");
            } else if (round == 2) {
                data(id, 0, "xxxxx");
                data(id, 0, "xxxxx"); // duplicate
            } else {
                data(id, 0, "xxxxxxxxxx");
                control(id, {{u"t"_s, u"finish"_s}, {u"size"_s, u"10"_s}, {u"sha256"_s, QString(64, u'a')}});
            }
            QTRY_COMPARE(here->transfer(key).state, FileState::Failed);
            QTRY_VERIFY(QDir(here->folder()).entryList(QDir::Files).isEmpty());
            here->clearFinished();
        }

        // Withdrawn permission
        GuestPermissions none;
        none.files = false;
        contextOf(guest)->setPermissions(none);
        there->clearFinished();
        there->sendFiles(guest->guestId(), {writeFile(u"c.bin"_s, 5)});
        QTRY_COMPARE(stateOf(there), FileState::Rejected);
        QVERIFY(here->transfers().isEmpty());
    }

    // Only with LLAMASHARE_BIG_TEST=<MiB>, for example 5000.
    void bigFile()
    {
        const qint64 size = qEnvironmentVariableIntValue("LLAMASHARE_BIG_TEST") * 1024LL * 1024 + 12345;
        if (size <= 12345)
            QSKIP("LLAMASHARE_BIG_TEST is not set");
        startHost();
        ClientSession *guest = addGuest();
        QTRY_VERIFY_WITH_TIMEOUT(isReady(guest), 15000);
        TransferManager *here = host->transfers(), *there = guest->transfers();
        QTRY_VERIFY(!here->peers().isEmpty() && !there->peers().isEmpty());
        const QString path = writeFile(u"big.bin"_s, size);
        here->sendFiles(guest->guestId(), {path});
        QTRY_COMPARE(there->transfers().size(), 1);
        QElapsedTimer clock;
        clock.start();
        there->accept(there->transfers().first().key);
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(here), FileState::Completed, 1800000);
        qInfo("%.1f MiB/s", double(size) / 1048576 / (double(clock.elapsed()) / 1000));
        QCOMPARE(hashOf(there->folder() + u"/big.bin"_s), hashOf(path));
    }
};

QTEST_GUILESS_MAIN(ShareTest)
#include "tst_share.moc"
