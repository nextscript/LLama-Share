// MCP server for the tests (stdio). Its tools show what reaches a server and what does not.
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <iostream>
#include <string>

using namespace Qt::StringLiterals;

namespace {
void send(QJsonObject message)
{
    message.insert(u"jsonrpc"_s, u"2.0"_s);
    std::cout << QJsonDocument(message).toJson(QJsonDocument::Compact).toStdString() << "\n" << std::flush;
}

QJsonObject tool(const QString &name, const QJsonObject &properties = {}, const QJsonArray &required = {})
{
    return {{u"name"_s, name},
            {u"description"_s, u"Test tool "_s + name},
            {u"inputSchema"_s, QJsonObject{{u"type"_s, u"object"_s}, {u"properties"_s, properties}, {u"required"_s, required}}}};
}

QJsonObject textResult(const QString &text)
{
    return {{u"content"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}}};
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QJsonObject text{{u"text"_s, QJsonObject{{u"type"_s, u"string"_s}}}};
    bool extra = false;
    int counter = 0;
    std::cout << "a log line that is not JSON\n" << std::flush;
    for (std::string line; std::getline(std::cin, line);) {
        const QJsonObject message = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        const QString method = message["method"_L1].toString();
        const QJsonObject params = message["params"_L1].toObject();
        const QJsonValue id = message["id"_L1];
        const auto reply = [&](const QJsonObject &result) { send({{u"id"_s, id}, {u"result"_s, result}}); };
        if (method == "initialize"_L1) {
            reply({{u"protocolVersion"_s, u"2025-06-18"_s},
                   {u"capabilities"_s, QJsonObject{{u"tools"_s, QJsonObject{{u"listChanged"_s, true}}},
                                                   {u"prompts"_s, QJsonObject()},
                                                   {u"resources"_s, QJsonObject()}}},
                   {u"serverInfo"_s, QJsonObject{{u"name"_s, u"fake"_s}, {u"version"_s, u"1"_s}}}});
        } else if (method == "notifications/cancelled"_L1) {
            std::cerr << "cancelled\n" << std::flush;
        } else if (method == "tools/list"_L1) {
            // Two pages
            if (params["cursor"_L1].toString().isEmpty()) {
                reply({{u"tools"_s, QJsonArray{tool(u"echo"_s, text, {u"text"_s}), tool(u"hang"_s), tool(u"image"_s)}},
                       {u"nextCursor"_s, u"2"_s}});
            } else {
                QJsonArray tools{tool(u"env"_s), tool(u"count"_s), tool(u"grow"_s), tool(u"progress"_s), tool(u"exit"_s)};
                if (extra)
                    tools.append(tool(u"extra"_s));
                reply({{u"tools"_s, tools}});
            }
        } else if (method == "prompts/list"_L1) {
            reply({{u"prompts"_s, QJsonArray{QJsonObject{{u"name"_s, u"greet"_s}}}}});
        } else if (method == "prompts/get"_L1) {
            reply({{u"description"_s, u"got "_s + params["name"_L1].toString()}, {u"messages"_s, QJsonArray()}});
        } else if (method == "resources/list"_L1) {
            reply({{u"resources"_s, QJsonArray{QJsonObject{{u"uri"_s, u"test://one"_s}, {u"name"_s, u"one"_s}}}}});
        } else if (method == "resources/read"_L1) {
            reply({{u"contents"_s, QJsonArray{QJsonObject{{u"uri"_s, params["uri"_L1]}, {u"text"_s, u"content"_s}}}}});
        } else if (method == "tools/call"_L1) {
            const QString name = params["name"_L1].toString();
            if (name == "echo"_L1) {
                reply(textResult(params["arguments"_L1]["text"_L1].toString()));
            } else if (name == "image"_L1) {
                reply({{u"content"_s, QJsonArray{QJsonObject{{u"type"_s, u"image"_s},
                                                             {u"mimeType"_s, u"image/png"_s},
                                                             {u"data"_s, QString::fromLatin1(QByteArray("PNGDATA").toBase64())}}}}});
            } else if (name == "env"_L1) {
                reply(textResult(qEnvironmentVariable("FAKE_VALUE") + u'|' + qEnvironmentVariable("LLAMASHARE_TEST_LEAK")));
            } else if (name == "count"_L1) {
                reply(textResult(QString::number(++counter))); // per process: shows separate sessions
            } else if (name == "grow"_L1) {
                extra = true;
                reply(textResult(u"ok"_s));
                send({{u"method"_s, u"notifications/tools/list_changed"_s}});
            } else if (name == "progress"_L1) {
                send({{u"method"_s, u"notifications/progress"_s},
                      {u"params"_s, QJsonObject{{u"progressToken"_s, params["_meta"_L1]["progressToken"_L1]},
                                                {u"progress"_s, 1}}}});
                reply(textResult(u"done"_s));
            } else if (name == "exit"_L1) {
                return 3;
            } // "hang" never answers
        }
    }
    return 0;
}
