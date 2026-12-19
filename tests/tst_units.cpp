#include "agentconfig.h"
#include "iceconfig.h"
#include "invitation.h"
#include "llamaserver.h"
#include "inferencescheduler.h"
#include "localhttpserver.h"
#include "mcpconfig.h"
#include "mcppolicy.h"
#include "protocol.h"
#include "reconnectpolicy.h"
#include "requestfilter.h"
#include "transferprotocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpSocket>
#include <QTest>

// The test cases are outside the class because moc chokes on raw strings in the class body.
class UnitTest : public QObject
{
    Q_OBJECT

    static FilterResult filter(const QByteArray &body)
    {
        return filterChatRequest(body, QStringLiteral("m"), 100);
    }

    // Sends raw data to the local server and returns the whole response.
    static QByteArray exchange(LocalHttpServer &server, const QByteArray &request)
    {
        QTcpSocket socket;
        socket.connectToHost(QStringLiteral("127.0.0.1"), server.port());
        socket.write(request);
        [[maybe_unused]] const bool closed = QTest::qWaitFor(
            [&] { return socket.state() == QAbstractSocket::UnconnectedState; }, 5000);
        return socket.readAll();
    }

private Q_SLOTS:
    void protocolRoundTrip();
    void protocolRejectsGarbage();
    void invitationRoundTrip();
    void invitationRejects();
    void serverUrlIsLoopbackOnly();
    void iceUrls();
    void filterDropsExtensions();
    void filterKeepsSchemaOrder();
    void filterOutputLimit();
    void filterRejects_data();
    void filterRejects();
    void agentEntries();
    void httpGuards();
    void reconnectCredential();
    void schedulerLimits();
    void mcpConfigKeepsSecretsApart();
    void mcpImport();
    void mcpNames();
    void mcpArguments();
    void fileNames_data();
    void fileNames();
    void fileFrames();
};

void UnitTest::protocolRoundTrip()
{
    const auto frame = protocol::decode(protocol::encode(protocol::Type::RequestBody, 0x01020304, "abc"));
    QVERIFY(frame);
    QCOMPARE(frame->type, protocol::Type::RequestBody);
    QCOMPARE(frame->id, 0x01020304u);
    QCOMPARE(frame->payload, "abc");
}

void UnitTest::protocolRejectsGarbage()
{
    QVERIFY(!protocol::decode(""));
    QVERIFY(!protocol::decode("\x02\x01\0\0\0\0")); // truncated
    QByteArray wrongVersion = protocol::encode(protocol::Type::Cancel, 1);
    wrongVersion[0] = 2;
    QVERIFY(!protocol::decode(wrongVersion));
    QByteArray wrongType = protocol::encode(protocol::Type::Cancel, 1);
    wrongType[1] = 99;
    QVERIFY(!protocol::decode(wrongType));
    QVERIFY(!protocol::decode(protocol::encode(protocol::Type::RequestBody, 1,
                                               QByteArray(protocol::MaxFrameSize, 'x'))));
}

void UnitTest::invitationRoundTrip()
{
    const struct { const char *signaling; const char *prefix; } cases[] = {
        {"ws://192.168.0.200:8790", "llamashare://192.168.0.200/"},
        {"ws://192.168.0.200:9000", "llamashare://192.168.0.200:9000/"},
        {"ws://127.0.0.1:8790", "llamashare://127.0.0.1/"},
        {"ws://[fd00::1]:8790", "llamashare://[fd00::1]/"},
        {"wss://a-b.trycloudflare.com", "llamashare://a-b/"},
        {"wss://ab.trycloudflare.com", "llamashare://ab.trycloudflare.com/"},
        {"wss://x.a-b.trycloudflare.com", "llamashare://x.a-b.trycloudflare.com/"},
        {"wss://signal.example:8443", "llamashare://signal.example:8443/"},
        {"wss://192.168.0.200:443", "llamashare://join/"},
        {"wss://signal.example/path?a=b&c=d", "llamashare://join/"},
    };
    for (const auto &c : cases) {
        const Invitation created = Invitation::create(QUrl(QString::fromLatin1(c.signaling)));
        QVERIFY2(created.toLink().startsWith(QLatin1String(c.prefix)), qPrintable(created.toLink()));
        QVERIFY(created.token != created.key);
        const auto parsed = Invitation::parse(QStringLiteral("  %1\n").arg(created.toLink()));
        QVERIFY2(parsed, qPrintable(created.toLink()));
        QCOMPARE(parsed->token, created.token);
        QCOMPARE(parsed->key, created.key);
        QCOMPARE(parsed->signalingUrl, created.signalingUrl);
    }
    // Typed in: no scheme, upper case, no hyphens, with confused characters.
    const auto typed = Invitation::parse(QStringLiteral("192.168.0.200/K7MQ2XWN9FHR4TOL"));
    const auto exact = Invitation::parse(QStringLiteral("llamashare://192.168.0.200/k7mq-2xwn-9fhr-4t01"));
    QVERIFY(typed && exact);
    QCOMPARE(typed->key, exact->key);
    QVERIFY(!Invitation::parse(QStringLiteral("192.168.0.200/k7mq-2xwn-9fhr-4t0")));
    QVERIFY(!Invitation::parse(QStringLiteral("192.168.0.200/k7mq-2xwn-9fhr-4t0u")));
}

void UnitTest::invitationRejects()
{
    const QString token = QString::fromLatin1(randomToken());
    const QString base = QStringLiteral("llamashare://join/%1.%1?s=").arg(token);
    QVERIFY(Invitation::parse(base + QStringLiteral("wss://x")));
    QVERIFY(Invitation::parse(base + QStringLiteral("ws://127.0.0.1:1")));
    QVERIFY(Invitation::parse(base + QStringLiteral("ws://192.168.0.200:8790")));
    QVERIFY(!Invitation::parse(base + QStringLiteral("ws://8.8.8.8:8790")));
    QVERIFY(!Invitation::parse(base + QStringLiteral("ws://192.168.0.200.example.com")));
    QCOMPARE(completeSignalingUrl(QStringLiteral(" 192.168.0.200 ")), QStringLiteral("ws://192.168.0.200:8790"));
    QCOMPARE(completeSignalingUrl(QStringLiteral("192.168.0.200:9000")), QStringLiteral("ws://192.168.0.200:9000"));
    QCOMPARE(completeSignalingUrl(QStringLiteral("wss://x.example")), QStringLiteral("wss://x.example"));
    QCOMPARE(completeSignalingUrl(QStringLiteral("8.8.8.8")), QStringLiteral("8.8.8.8"));
    QVERIFY(!Invitation::parse(base + QStringLiteral("ws://example.com")));
    QVERIFY(!Invitation::parse(base + QStringLiteral("https://example.com")));
    QVERIFY(!Invitation::parse(base));
    QVERIFY(!Invitation::parse(QStringLiteral("llamashare://join/short.short?s=wss://x")));
    QVERIFY(!Invitation::parse(QStringLiteral("https://join/%1.%1?s=wss://x").arg(token)));
    QVERIFY(!Invitation::parse(QString()));
    QVERIFY(isValidGuestKey("my-key_1"));
    QVERIFY(isValidGuestKey(randomToken(24)));
    QVERIFY(isValidGuestKey("1"));
    QVERIFY(isValidGuestKey(QByteArray(4096, 'a')));
    QVERIFY(!isValidGuestKey(""));
    QVERIFY(!isValidGuestKey(QByteArray(4097, 'a')));
    QVERIFY(!isValidGuestKey("evil'; whoami; '"));
}

void UnitTest::serverUrlIsLoopbackOnly()
{
    QCOMPARE(LlamaServer::normalizeUrl(QStringLiteral("127.0.0.1:8080/v1/"))->toString(),
             QStringLiteral("http://127.0.0.1:8080"));
    QVERIFY(LlamaServer::normalizeUrl(QStringLiteral("http://localhost:1")));
    QVERIFY(LlamaServer::normalizeUrl(QStringLiteral("http://[::1]:1")));
    QVERIFY(!LlamaServer::normalizeUrl(QStringLiteral("http://192.168.0.2:8080")));
    QVERIFY(!LlamaServer::normalizeUrl(QStringLiteral("http://127.0.0.1.example.com")));
    QVERIFY(!LlamaServer::normalizeUrl(QStringLiteral("http://a@127.0.0.1")));
    QVERIFY(!LlamaServer::normalizeUrl(QStringLiteral("file:///c:/")));
}

void UnitTest::iceUrls()
{
    IceConfig ice;
    QVERIFY(ice.addUrl(QString::fromLatin1(DefaultStunUrl)));
    QVERIFY(ice.addUrl(QStringLiteral("turn:t.example"), QStringLiteral("u"), QStringLiteral("p")));
    QCOMPARE(ice.servers[1].port, quint16(3478));
    QVERIFY(!ice.addUrl(QStringLiteral("turn:t.example")));
    QVERIFY(!ice.addUrl(QStringLiteral("turn:t.example?transport=tcp"), QStringLiteral("u"), QStringLiteral("p")));
    QVERIFY(!ice.addUrl(QStringLiteral("turns:t.example"), QStringLiteral("u"), QStringLiteral("p")));
    QVERIFY(!ice.addUrl(QStringLiteral("stun:x:99999")));
    QCOMPARE(ice.servers.size(), size_t(2));
}

void UnitTest::filterDropsExtensions()
{
    const auto result = filter(R"({"model":"m","stream":true,"n_predict":-1,"grammar":"x","id_slot":3,
        "lora":[],"max_tokens":-1,"temperature":0.5,"stream_options":{"include_usage":true,"x":1},
        "messages":[{"role":"user","content":"hi","x":1}]})");
    QVERIFY(result.ok());
    QVERIFY(result.stream);
    const QJsonObject out = QJsonDocument::fromJson(result.body).object();
    const QStringList expected{QStringLiteral("max_tokens"), QStringLiteral("messages"),
                               QStringLiteral("model"), QStringLiteral("stream"),
                               QStringLiteral("stream_options"), QStringLiteral("temperature")};
    QCOMPARE(out.keys(), expected);
    QCOMPARE(out[QLatin1String("max_tokens")].toInt(), 100);
    QCOMPARE(out[QLatin1String("stream_options")].toObject().size(), 1);
    QCOMPARE(out[QLatin1String("messages")].toArray()[0].toObject().size(), 2);
}

void UnitTest::filterKeepsSchemaOrder()
{
    const QByteArray parameters = R"({"type":"object","properties":{"path":{"type":"string"},"content":{"type":"string"}}})";
    const auto result = filter(R"({"model":"m","messages":[{"role":"user","content":"hi"}],
        "tools":[{"type":"function","function":{"name":"write","parameters":)" + parameters + "}}]}");
    QVERIFY(result.ok());
    QVERIFY(result.body.contains(parameters)); // the order shapes how the model writes arguments
}

void UnitTest::filterOutputLimit()
{
    const auto tokens = [](const QByteArray &field) {
        const auto result = filter(R"({"model":"m","messages":[{"role":"user","content":"hi"}])" + field + "}");
        return QJsonDocument::fromJson(result.body).object()[QLatin1String("max_tokens")].toInt();
    };
    QCOMPARE(tokens(""), 100);
    QCOMPARE(tokens(",\"max_tokens\":7"), 7);
    QCOMPARE(tokens(",\"max_completion_tokens\":7"), 7);
    QCOMPARE(tokens(",\"max_tokens\":999999"), 100);
}

void UnitTest::filterRejects_data()
{
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<int>("status");
    QTest::newRow("no JSON") << QByteArray("nope") << 400;
    QTest::newRow("list") << QByteArray("[]") << 400;
    QTest::newRow("without model") << QByteArray(R"({"messages":[{"role":"user","content":"x"}]})") << 400;
    QTest::newRow("different model") << QByteArray(R"({"model":"z","messages":[{"role":"user","content":"x"}]})") << 404;
    QTest::newRow("without messages") << QByteArray(R"({"model":"m","messages":[]})") << 400;
    QTest::newRow("image") << QByteArray(R"({"model":"m","messages":[{"role":"user","content":[{"type":"image_url","image_url":{"url":"http://x"}}]}]})") << 400;
    QTest::newRow("audio") << QByteArray(R"({"model":"m","messages":[{"role":"user","content":[{"type":"input_audio"}]}]})") << 400;
    QTest::newRow("n=2") << QByteArray(R"({"model":"m","n":2,"messages":[{"role":"user","content":"x"}]})") << 400;
    QTest::newRow("role") << QByteArray(R"({"model":"m","messages":[{"role":"root","content":"x"}]})") << 400;
    QTest::newRow("too deep") << QByteArray(R"({"model":"m","messages":)" + QByteArray(1000000, '[')) << 400;
}

void UnitTest::filterRejects()
{
    QFETCH(QByteArray, body);
    QFETCH(int, status);
    QCOMPARE(filter(body).status, status);
}

void UnitTest::agentEntries()
{
    const agentconfig::Provider provider{QStringLiteral("http://127.0.0.1:8787/v1"),
                                         QStringLiteral("a \"b\": c"), 4096, 512};
    const QJsonObject pi = QJsonDocument::fromJson(agentconfig::pi(provider).toUtf8())
                               .object()[QLatin1String("providers")].toObject()
                               [QLatin1String("llama-share")].toObject();
    QCOMPARE(pi[QLatin1String("apiKey")].toString(), QStringLiteral("$LLAMA_SHARE_TOKEN"));
    QCOMPARE(pi[QLatin1String("authHeader")].toBool(), true);
    QCOMPARE(pi[QLatin1String("models")].toArray()[0].toObject()[QLatin1String("id")].toString(), provider.model);
    const QString yamlId = QStringLiteral("- id: \"a \\\"b\\\": c\"");
    QVERIFY(agentconfig::ohMyPi(provider).contains(yamlId));
}

void UnitTest::httpGuards()
{
    LocalHttpServer server;
    QVERIFY(server.listen(0));
    server.setToken("tok");
    server.setMaxBodyBytes(10);
    connect(&server, &LocalHttpServer::requestReady, this,
            [](HttpExchange *e) { e->respond(200, "text/plain", e->body()); });
    const QByteArray host = "Host: 127.0.0.1:" + QByteArray::number(server.port()) + "\r\n";
    const QByteArray auth = "Authorization: Bearer tok\r\n";

    QVERIFY(exchange(server, "GET / HTTP/1.1\r\n" + host + auth + "\r\n").startsWith("HTTP/1.1 200"));
    QVERIFY(exchange(server, "GET / HTTP/1.1\r\n" + host + "\r\n").startsWith("HTTP/1.1 401"));
    QVERIFY(exchange(server, "GET / HTTP/1.1\r\n" + host + "Authorization: Bearer no\r\n\r\n").startsWith("HTTP/1.1 401"));
    QVERIFY(exchange(server, "GET / HTTP/1.1\r\nHost: evil.example\r\n" + auth + "\r\n").startsWith("HTTP/1.1 421"));
    QVERIFY(exchange(server, "POST / HTTP/1.1\r\n" + host + auth + "Content-Length: 11\r\n\r\n").startsWith("HTTP/1.1 413"));
    QVERIFY(exchange(server, "POST / HTTP/1.1\r\n" + host + auth
                                 + "Transfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n").endsWith("\r\n\r\nabcde"));
    QVERIFY(exchange(server, "POST / HTTP/1.1\r\n" + host + auth
                                 + "Content-Length: 1\r\nTransfer-Encoding: chunked\r\n\r\n").startsWith("HTTP/1.1 400"));
    QVERIFY(!exchange(server, "OPTIONS / HTTP/1.1\r\n" + host + "Origin: http://x\r\n\r\n").toLower().contains("access-control"));
}

void UnitTest::reconnectCredential()
{
    ReconnectCredential credential;
    credential.share = QStringLiteral("share");
    credential.guest = QStringLiteral("guest");
    credential.signalingUrl = QUrl(QStringLiteral("wss://example.org"));
    credential.secret = randomToken();
    credential.expires = QDateTime::currentDateTimeUtc().addSecs(60);
    QVERIFY(credential.isValid());
    const auto copy = ReconnectCredential::fromJson(credential.toJson());
    QVERIFY(copy.isValid());
    QCOMPARE(copy.token(), credential.token());
    // Every nonce and the generation change the key, and the token says nothing about it.
    const QByteArray key = credential.connectionKey(2, "a", "b");
    QCOMPARE(copy.connectionKey(2, "a", "b"), key);
    QVERIFY(credential.connectionKey(3, "a", "b") != key);
    QVERIFY(credential.connectionKey(2, "x", "b") != key);
    QVERIFY(credential.connectionKey(2, "a", "x") != key);
    QVERIFY(credential.token() != key);
    credential.expires = QDateTime::currentDateTimeUtc().addSecs(-1);
    QVERIFY(!credential.isValid());

    const ReconnectPolicy policy;
    for (int attempt = 1; attempt <= 10; ++attempt)
        QVERIFY(policy.delay(attempt) > 0 && policy.delay(attempt) <= policy.maxDelayMs * 3 / 2);
    QVERIFY(policy.delay(11) > policy.maxDelayMs);
}

void UnitTest::schedulerLimits()
{
    InferenceScheduler scheduler;
    scheduler.setLimits({1, 1, 2, 600});
    QObject a, b, c;
    QStringList started;
    const auto add = [&](QObject *owner, quint32 id, const QString &name) {
        const auto admission = scheduler.admit(owner, id);
        if (admission == InferenceScheduler::Admission::Ok)
            scheduler.enqueue(owner, id, [&started, name] { started.append(name); }, [] {});
        return admission;
    };
    QCOMPARE(add(&a, 1, QStringLiteral("a1")), InferenceScheduler::Admission::Ok);
    QTRY_COMPARE(scheduler.active(), 1);
    QCOMPARE(add(&a, 2, QStringLiteral("a2")), InferenceScheduler::Admission::Ok);
    QVERIFY(add(&a, 3, QStringLiteral("a3")) != InferenceScheduler::Admission::Ok); // limit per guest
    QCOMPARE(add(&b, 1, QStringLiteral("b1")), InferenceScheduler::Admission::Ok);
    QVERIFY(add(&c, 1, QStringLiteral("c1")) == InferenceScheduler::Admission::Full); // limit for all
    scheduler.releaseAll(&a); // its waiting request must not start any more
    QTRY_COMPARE(started, QStringList({QStringLiteral("a1"), QStringLiteral("b1")}));
    scheduler.release(&b, 1);
    QCOMPARE(scheduler.active(), 0);
    QCOMPARE(scheduler.waiting(), 0);
}

void UnitTest::mcpConfigKeepsSecretsApart()
{
    McpServerConfig server;
    server.id = QStringLiteral("files");
    server.command = QStringLiteral("server");
    server.args = {QStringLiteral("--a b")};
    server.env.insert(QStringLiteral("KEY"), QStringLiteral("top-secret"));
    server.enabled = true;
    server.share.insert(QStringLiteral("read"), McpShare::Allow);
    server.share.insert(QStringLiteral("write"), McpShare::Ask);
    QVERIFY(server.validate().isEmpty());
    mcpconfig::Secrets secrets;
    const QByteArray json = mcpconfig::toJson({server}, &secrets);
    QVERIFY(!json.contains("top-secret"));
    QCOMPARE(secrets.size(), 1);
    const auto copy = mcpconfig::fromJson(json, secrets);
    QCOMPARE(copy.size(), 1);
    QCOMPARE(copy[0].args, server.args);
    QCOMPARE(copy[0].env, server.env);
    QCOMPARE(copy[0].share, server.share);
    QVERIFY(copy[0].enabled);
    // Without the secrets it says what is missing.
    QCOMPARE(mcpconfig::fromJson(json, {})[0].missingSecrets(), QStringList({QStringLiteral("KEY")}));

    server.transport = McpServerConfig::Transport::Http;
    for (const char *bad : {"http://example.org/mcp", "ftp://127.0.0.1", "https://user:pw@example.org", ""}) {
        server.url = QString::fromLatin1(bad);
        QVERIFY(!server.validate().isEmpty());
    }
    for (const char *good : {"https://example.org/mcp", "http://127.0.0.1:1234/mcp", "http://192.168.1.5/mcp"}) {
        server.url = QString::fromLatin1(good);
        QVERIFY(server.validate().isEmpty());
    }
}

void UnitTest::mcpImport()
{
    QString error;
    const auto servers = mcpconfig::import(R"({"mcpServers":{
        "my files":{"command":"npx","args":["-y","x"],"env":{"A":"b"}},
        "web":{"type":"http","url":"https://example.org/mcp","headers":{"Authorization":"Bearer x"}},
        "old":{"type":"sse","url":"https://example.org/sse"}}})", &error);
    QCOMPARE(servers.size(), 2);
    QVERIFY(error.contains(QLatin1String("SSE")));
    QCOMPARE(servers[0].id, QStringLiteral("my-files"));
    QVERIFY(!servers[0].enabled && !servers[1].enabled);
    QVERIFY(servers[0].share.isEmpty());
    QCOMPARE(servers[1].transport, McpServerConfig::Transport::Http);
    QVERIFY(mcpconfig::import("[]", &error).isEmpty());
    QVERIFY(!error.isEmpty());
}

void UnitTest::mcpNames()
{
    using mcppolicy::gatewayName;
    const auto name = [](const char *device, const char *server, const char *tool) {
        return gatewayName(QString::fromUtf8(device), QString::fromUtf8(server), QString::fromUtf8(tool));
    };
    QCOMPARE(name("", "files", "read_file"), QStringLiteral("files__read_file"));
    QSet<QString> names;
    const QList<QString> tricky{name("", "a", "b__c"), name("", "a__b", "c"), name("a", "b", "c"), name("", "a", "b.c"),
                                name("", "a", "b_c"), name("", "a", "b/c"), name("", "a", "\u00e4"),
                                name("", "a", QByteArray(80, 'x').constData()), name("", "a", QByteArray(81, 'x').constData())};
    for (const QString &value : tricky) {
        QVERIFY(value.size() <= 48);
        for (const QChar c : value)
            QVERIFY(c.unicode() < 128 && (c.isLetterOrNumber() || c == u'_' || c == u'-'));
        names.insert(value);
    }
    QCOMPARE(names.size(), tricky.size());
}

void UnitTest::mcpArguments()
{
    const QByteArray schema = R"({"type":"object","required":["path"],"additionalProperties":false,"properties":{
        "path":{"type":"string"},"mode":{"enum":["r","w"]},"lines":{"type":"array","items":{"type":"integer"}}}})";
    const auto ok = [&](const char *json) { return mcppolicy::checkArguments(schema, json).isEmpty(); };
    QVERIFY(ok(R"({"path":"a"})"));
    QVERIFY(ok(R"({"path":"a","mode":"r","lines":[1,2]})"));
    QVERIFY(!ok(R"({})"));
    QVERIFY(!ok(R"({"path":1})"));
    QVERIFY(!ok(R"({"path":"a","mode":"x"})"));
    QVERIFY(!ok(R"({"path":"a","lines":["1"]})"));
    QVERIFY(!ok(R"({"path":"a","other":1})"));
    QVERIFY(!ok("[]"));
    QVERIFY(!ok(QByteArray("{\"path\":" + QByteArray(5000, '[')).constData()));
    QVERIFY(mcppolicy::checkArguments("{}", R"({"x":1})").isEmpty()); // nothing known, nothing to object to
}

void UnitTest::fileNames_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("expected");
    QTest::newRow("plain") << QStringLiteral("report v1.2.pdf") << QStringLiteral("report v1.2.pdf");
    QTest::newRow("traversal") << QStringLiteral("../../etc/passwd") << QStringLiteral("passwd");
    QTest::newRow("windows path") << QStringLiteral("C:\\Windows\\x.dll") << QStringLiteral("x.dll");
    QTest::newRow("drive") << QStringLiteral("C:x.dll") << QStringLiteral("C_x.dll");
    QTest::newRow("stream") << QStringLiteral("a.txt:hidden") << QStringLiteral("a.txt_hidden");
    QTest::newRow("nul") << QString(QStringLiteral("a") + QChar(0) + QStringLiteral(".txt")) << QStringLiteral("a.txt");
    QTest::newRow("device") << QStringLiteral("NUL.txt") << QStringLiteral("_NUL.txt");
    QTest::newRow("device with space") << QStringLiteral("com1 .txt") << QStringLiteral("_com1 .txt");
    QTest::newRow("dots") << QStringLiteral("..") << QStringLiteral("file");
    QTest::newRow("trailing") << QStringLiteral("a.exe. . ") << QStringLiteral("a.exe");
    QTest::newRow("reversed") << QString(QStringLiteral("a") + QChar(0x202e) + QStringLiteral("gpj.exe"))
                              << QStringLiteral("agpj.exe");
    QTest::newRow("long") << QString(QString(300, u'x') + QStringLiteral(".gguf"))
                          << QString(QString(145, u'x') + QStringLiteral(".gguf"));
}

void UnitTest::fileNames()
{
    QFETCH(QString, name);
    QFETCH(QString, expected);
    QCOMPARE(transfer::safeFileName(name), expected);
}

void UnitTest::fileFrames()
{
    const QUuid id = QUuid::createUuid();
    const qint64 offset = 5LL * 1024 * 1024 * 1024;
    const QByteArray frame = transfer::encodeChunk(id, offset, "abc");
    const auto chunk = transfer::decodeChunk(frame);
    QVERIFY(chunk);
    QCOMPARE(chunk->id, id);
    QCOMPARE(chunk->offset, offset);
    QCOMPARE(chunk->data, QByteArray("abc"));
    QVERIFY(!transfer::decodeChunk(frame.left(26)));
    QVERIFY(!transfer::decodeChunk(transfer::encodeChunk(id, 0, QByteArray(transfer::ChunkSize + 1, 'x'))));
    QVERIFY(!transfer::decodeChunk(transfer::encodeChunk(id, -1, "x")));
    QByteArray version = frame;
    version[0] = 2;
    QVERIFY(!transfer::decodeChunk(version));
    QCOMPARE(transfer::parseSize(QStringLiteral("5368709120")), std::optional(offset));
    for (const char *bad : {"", "-1", "1.5", "+1", "99999999999999999999", "9223372036854775807", "1\n"})
        QVERIFY(!transfer::parseSize(QString::fromLatin1(bad)));
    QVERIFY(!transfer::parseSize(5));
}

QTEST_GUILESS_MAIN(UnitTest)
#include "tst_units.moc"
