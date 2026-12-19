// End to end: signaling, host and guest run in one process with real WebRTC.
// llama-server is replaced by a small HTTP server whose pace the test controls.
#include "clientsession.h"
#include "fakellama.h"
#include "hostsession.h"
#include "signalingserver.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

#include <juice/juice.h>

namespace {
constexpr char ModelId[] = "test-model";

QByteArray chatBody(bool stream, const QString &text = QStringLiteral("hello"),
                    const QString &model = QString::fromLatin1(ModelId))
{
    return QJsonDocument(
               QJsonObject{{QStringLiteral("model"), model},
                           {QStringLiteral("stream"), stream},
                           {QStringLiteral("messages"),
                            QJsonArray{QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                                   {QStringLiteral("content"), text}}}}})
        .toJson(QJsonDocument::Compact);
}
} // namespace

class SessionTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<FakeLlama> llama;
    std::unique_ptr<SignalingServer> signaling;
    std::unique_ptr<HostSession> host;
    std::unique_ptr<ClientSession> client;
    QNetworkAccessManager network;

    QUrl signalingUrl() const
    {
        return QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(signaling->port()));
    }

    void startSignaling(const QJsonArray &ice = {}, const QString &secret = {})
    {
        SignalingConfig config;
        config.port = 0;
        config.staticIceServers = ice;
        config.hostSecret = secret;
        signaling = std::make_unique<SignalingServer>(config);
        QVERIFY(signaling->listen());
    }

    HostConfig hostConfig() const
    {
        HostConfig config;
        config.serverUrl = llama->url();
        config.model = QString::fromLatin1(ModelId);
        config.limits.setContext(4096);
        config.limits.maxQueued = 1;
        config.signalingUrl = signalingUrl();
        return config;
    }

    void startHost(const HostConfig &config)
    {
        host->start(config);
        QTRY_COMPARE(host->state(), HostSession::State::Active);
    }

    QString invite()
    {
        QSignalSpy spy(host.get(), &HostSession::invitationReady);
        host->requestInvitation();
        if (spy.isEmpty())
            spy.wait();
        return spy.isEmpty() ? QString() : spy.first().first().toString();
    }

    void join(ClientSession &session, const QString &link, const IceConfig &ice = {}, quint16 port = 0)
    {
        ClientConfig config;
        config.invitation = link;
        config.guestName = QStringLiteral("Test guest");
        config.port = port;
        config.ice = ice;
        session.start(config);
    }

    void connectBoth()
    {
        startSignaling();
        startHost(hostConfig());
        join(*client, invite());
        QTRY_COMPARE_WITH_TIMEOUT(client->state(), ClientSession::State::Connected, 15000);
        QTRY_VERIFY(host->hasGuest());
    }

    QNetworkReply *chat(const QByteArray &body)
    {
        QNetworkRequest request(QUrl(client->apiUrl() + QStringLiteral("/chat/completions")));
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setRawHeader("Authorization", "Bearer " + client->token());
        QNetworkReply *reply = network.post(request, body);
        reply->setParent(this);
        return reply;
    }

    static int status(QNetworkReply *reply)
    {
        return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }

private Q_SLOTS:
    void init()
    {
        llama = std::make_unique<FakeLlama>();
        host = std::make_unique<HostSession>();
        client = std::make_unique<ClientSession>();
    }

    void cleanup()
    {
        client.reset();
        host.reset();
        signaling.reset();
        llama.reset();
    }

    // A new tunnel address is not reachable at once: keep trying without using up the invitation.
    void joinWaitsForSignaling()
    {
        startSignaling();
        startHost(hostConfig());
        auto invitation = Invitation::parse(invite());
        QVERIFY(invitation);
        const QUrl service = signalingUrl();
        QTcpServer gate; // refuses connections at first, then passes them on
        QVERIFY(gate.listen(QHostAddress::LocalHost));
        int attempts = 0;
        connect(&gate, &QTcpServer::newConnection, &gate, [&] {
            QTcpSocket *in = gate.nextPendingConnection();
            if (++attempts < 3) {
                in->abort();
                in->deleteLater();
                return;
            }
            auto *out = new QTcpSocket(in);
            connect(in, &QTcpSocket::readyRead, out, [in, out] { out->write(in->readAll()); });
            connect(out, &QTcpSocket::readyRead, in, [in, out] { in->write(out->readAll()); });
            out->connectToHost(service.host(), quint16(service.port()));
        });
        invitation->signalingUrl.setPort(gate.serverPort());
        ClientConfig config;
        config.invitation = invitation->toLink();
        config.port = 0;

        client->start(config); // on the home network an error is shown at once
        QTRY_COMPARE(client->state(), ClientSession::State::Disconnected);
        QCOMPARE(attempts, 1);
        config.joinPatienceMs = 20000;
        client->start(config);
        QTRY_COMPARE_WITH_TIMEOUT(client->state(), ClientSession::State::Connected, 15000);
        QCOMPARE(attempts, 3);
        QVERIFY(client->reason().isEmpty());
        client->stop();

        gate.close();
        config.joinPatienceMs = 1000; // and does not try forever
        client->start(config);
        QTRY_COMPARE_WITH_TIMEOUT(client->state(), ClientSession::State::Disconnected, 10000);
        QVERIFY(!client->reason().isEmpty());
    }

    void roundTrip()
    {
        connectBoth();
        QCOMPARE(host->guests().value(0)->name(), QStringLiteral("Test guest"));
        QCOMPARE(client->model(), QString::fromLatin1(ModelId));
        QCOMPARE(client->contextTokens(), 4096);
        QTRY_COMPARE(client->path(), PeerLink::Path::Direct);
        QTRY_COMPARE(host->guests().value(0)->path(), PeerLink::Path::Direct);

        QNetworkReply *reply = chat(chatBody(false));
        QTRY_VERIFY(reply->isFinished());
        QCOMPARE(status(reply), 200);
        QCOMPARE(reply->readAll(), llama->payload);
        QTRY_COMPARE(host->activeRequests(), 0);
    }

    // The key set by the host stays the same after a new invitation and replaces the random token.
    void fixedGuestKey()
    {
        startSignaling();
        HostConfig config = hostConfig();
        config.guestKey = "1234";
        startHost(config);
        for (int round = 0; round < 2; ++round) {
            join(*client, invite());
            QTRY_COMPARE_WITH_TIMEOUT(client->state(), ClientSession::State::Connected, 15000);
            QCOMPARE(client->token(), config.guestKey);
            QVERIFY(client->hasFixedToken());
            QNetworkReply *reply = chat(chatBody(false));
            QTRY_VERIFY(reply->isFinished());
            QCOMPARE(status(reply), 200);
            QNetworkRequest wrong(QUrl(client->apiUrl() + QStringLiteral("/models")));
            wrong.setRawHeader("Authorization", "Bearer wrong-key");
            QNetworkReply *refused = network.get(wrong);
            refused->setParent(this);
            QTRY_VERIFY(refused->isFinished());
            QCOMPARE(status(refused), 401);
            client->stop();
            QTRY_VERIFY(!host->hasGuest() && !host->guestConnecting());
        }
    }

    // More than the send buffer in both directions: flow control must not lose anything.
    void largePayloads()
    {
        connectBoth();
        const QString text(6 * 1024 * 1024, u'x');
        llama->payload = QByteArray(10 * 1024 * 1024, 'y') + "END";
        QNetworkReply *reply = chat(chatBody(false, text));
        QTRY_VERIFY_WITH_TIMEOUT(reply->isFinished(), 60000);
        QCOMPARE(status(reply), 200);
        QVERIFY(reply->readAll() == llama->payload);
        const QJsonArray messages
            = QJsonDocument::fromJson(llama->chats.value(0)).object()[QLatin1String("messages")].toArray();
        QVERIFY(messages[0].toObject()[QLatin1String("content")].toString() == text);
    }

    void tooLargeRequest()
    {
        connectBoth();
        QNetworkReply *reply = chat(chatBody(false, QString(17 * 1024 * 1024, u'x')));
        QTRY_VERIFY_WITH_TIMEOUT(reply->isFinished(), 30000);
        QCOMPARE(status(reply), 413);
        QVERIFY(llama->chats.isEmpty());
    }

    void rejectsForeignModel()
    {
        connectBoth();
        QNetworkReply *reply = chat(chatBody(false, QStringLiteral("x"), QStringLiteral("other")));
        QTRY_VERIFY(reply->isFinished());
        QCOMPARE(status(reply), 404);
        QVERIFY(llama->chats.isEmpty());
    }

    void abortFreesSlotForNext()
    {
        connectBoth();
        llama->hold = true;
        QNetworkReply *first = chat(chatBody(true));
        QTRY_VERIFY(first->bytesAvailable() > 0); // the stream is already running
        QNetworkReply *second = chat(chatBody(true));
        QTRY_COMPARE(host->waitingRequests(), 1);
        QNetworkReply *third = chat(chatBody(true));
        QTRY_VERIFY(third->isFinished());
        QCOMPARE(status(third), 429);

        first->abort();
        QTRY_COMPARE(llama->aborted, 1);
        QTRY_VERIFY(second->bytesAvailable() > 0); // moves up automatically
        llama->finishHeld();
        QTRY_VERIFY(second->isFinished());
        QCOMPARE(second->error(), QNetworkReply::NoError);
        QVERIFY(second->readAll().endsWith("data: [DONE]\n\n"));
        QCOMPARE(llama->chats.size(), 2); // nothing was repeated
    }

    void waitingRequestCanBeCancelled()
    {
        connectBoth();
        llama->hold = true;
        QNetworkReply *first = chat(chatBody(true));
        QTRY_VERIFY(first->bytesAvailable() > 0);
        QNetworkReply *second = chat(chatBody(true));
        QTRY_COMPARE(host->waitingRequests(), 1);
        second->abort();
        QTRY_COMPARE(host->waitingRequests(), 0);
        QCOMPARE(host->activeRequests(), 1);
        QCOMPARE(llama->chats.size(), 1);
    }

    // Stage 5: ending the share resolves the active and the waiting request.
    void stopResolvesAllRequests()
    {
        connectBoth();
        llama->hold = true;
        QNetworkReply *active = chat(chatBody(true));
        QTRY_VERIFY(active->bytesAvailable() > 0);
        QNetworkReply *waiting = chat(chatBody(true));
        QTRY_COMPARE(host->waitingRequests(), 1);

        host->stop();
        QCOMPARE(host->state(), HostSession::State::Ended);
        QTRY_VERIFY(active->isFinished());
        QTRY_VERIFY(waiting->isFinished());
        QVERIFY(active->error() != QNetworkReply::NoError); // aborted, not finished cleanly
        QCOMPARE(status(waiting), 503);
        QCOMPARE(llama->aborted, 1);
        QTRY_COMPARE(client->state(), ClientSession::State::Disconnected);
        QVERIFY(client->apiUrl().isEmpty());
    }

    void disconnectGuestThenReinvite()
    {
        connectBoth();
        host->disconnectGuest(host->guests().value(0)->id());
        QTRY_COMPARE(client->state(), ClientSession::State::Disconnected);
        QVERIFY(!host->hasGuest());
        QCOMPARE(host->state(), HostSession::State::Active);
        join(*client, invite());
        QTRY_COMPARE_WITH_TIMEOUT(client->state(), ClientSession::State::Connected, 15000);
    }

    void guestLeaves()
    {
        connectBoth();
        client->stop();
        QTRY_VERIFY(!host->hasGuest());
    }

    // The peer connection survives an outage of the signaling service.
    void survivesSignalingLoss()
    {
        connectBoth();
        signaling.reset();
        QTRY_VERIFY(!host->signalingOnline());
        QVERIFY(host->hasGuest());
        QNetworkReply *reply = chat(chatBody(false));
        QTRY_VERIFY(reply->isFinished());
        QCOMPARE(status(reply), 200);
    }

    void usedInvitation()
    {
        startSignaling();
        startHost(hostConfig());
        const QString link = invite();
        join(*client, link);
        QTRY_COMPARE_WITH_TIMEOUT(client->state(), ClientSession::State::Connected, 15000);
        ClientSession second;
        join(second, link);
        QTRY_COMPARE(second.state(), ClientSession::State::InvalidInvitation);
        QVERIFY(second.reason().contains(QLatin1String("already been used")));
        QCOMPARE(client->state(), ClientSession::State::Connected);
    }

    void expiredInvitation()
    {
        startSignaling();
        HostConfig config = hostConfig();
        config.inviteTtlSeconds = 1;
        startHost(config);
        const QString link = invite();
        QTest::qWait(1200);
        join(*client, link);
        QTRY_COMPARE(client->state(), ClientSession::State::InvalidInvitation);
        QVERIFY(client->reason().contains(QLatin1String("expired")));
    }

    void revokedInvitation()
    {
        startSignaling();
        startHost(hostConfig());
        const QString link = invite();
        host->stop();
        QTest::qWait(200);
        join(*client, link);
        QTRY_COMPARE(client->state(), ClientSession::State::InvalidInvitation);
        QVERIFY(client->reason().contains(QLatin1String("revoked")));
    }

    // A wrong key stands for a signaling service that swaps the description.
    void tamperedDescriptionIsRejected()
    {
        startSignaling();
        startHost(hostConfig());
        auto invitation = Invitation::parse(invite());
        QVERIFY(invitation);
        invitation->code.clear(); // the old format carries token and key separately
        invitation->key = randomToken();
        join(*client, invitation->toLink());
        QTRY_COMPARE(client->state(), ClientSession::State::Disconnected);
        QVERIFY(client->reason().contains(QLatin1String("does not match the invitation")));
        QVERIFY(!host->hasGuest());
    }

    void portConflictKeepsInvitation()
    {
        startSignaling();
        startHost(hostConfig());
        const QString link = invite();
        QTcpServer blocker;
        QVERIFY(blocker.listen(QHostAddress::LocalHost));
        QSignalSpy conflict(client.get(), &ClientSession::portConflict);
        join(*client, link, {}, blocker.serverPort());
        QCOMPARE(conflict.size(), 1);
        join(*client, link);
        QTRY_COMPARE_WITH_TIMEOUT(client->state(), ClientSession::State::Connected, 15000);
    }

    void hostSecretIsEnforced()
    {
        startSignaling({}, QStringLiteral("secret"));
        QSignalSpy notice(host.get(), &HostSession::notice);
        host->start(hostConfig());
        QTRY_COMPARE(notice.size(), 1);
        QCOMPARE(host->state(), HostSession::State::Idle);
        HostConfig config = hostConfig();
        config.signalingSecret = QStringLiteral("secret");
        startHost(config);
    }

    // Stage 3: force the relay. As with Cloudflare, the credentials come from the signaling service.
    void relayOnlyPath()
    {
        juice_server_credentials_t credentials{"user", "password", 16};
        juice_server_config_t turnConfig{};
        turnConfig.credentials = &credentials;
        turnConfig.credentials_count = 1;
        turnConfig.max_allocations = 16;
        turnConfig.max_peers = 16;
        turnConfig.bind_address = "127.0.0.1";
        turnConfig.external_address = "127.0.0.1";
        turnConfig.realm = "llamashare-test";
        juice_server_t *turn = juice_server_create(&turnConfig);
        QVERIFY(turn);
        const auto guard = qScopeGuard([&] {
            client.reset();
            host.reset();
            QTest::qWait(200);
            juice_server_destroy(turn);
        });

        startSignaling({QJsonObject{
            {QStringLiteral("urls"),
             QJsonArray{QStringLiteral("turn:127.0.0.1:%1?transport=udp").arg(juice_server_get_port(turn)),
                        QStringLiteral("turns:127.0.0.1:5349?transport=tcp")}},
            {QStringLiteral("username"), QStringLiteral("user")},
            {QStringLiteral("credential"), QStringLiteral("password")}}});
        startHost(hostConfig());
        // Only the guest forces the relay. Both sides must show "Via TURN".
        IceConfig ice;
        ice.relayOnly = true;
        join(*client, invite(), ice);
        QTRY_COMPARE_WITH_TIMEOUT(client->state(), ClientSession::State::Connected, 20000);
        QTRY_COMPARE(client->path(), PeerLink::Path::Relay);
        QTRY_COMPARE(host->guests().value(0)->path(), PeerLink::Path::Relay);
        QNetworkReply *reply = chat(chatBody(false));
        QTRY_VERIFY(reply->isFinished());
        QCOMPARE(status(reply), 200);
    }
};

QTEST_GUILESS_MAIN(SessionTest)
#include "tst_session.moc"
