#pragma once

#include <QList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>

// Stand-in for llama-server with the model "test-model".
// Answers chat requests immediately or holds them open until the test calls finishHeld().
class FakeLlama : public QObject
{
public:
    FakeLlama()
    {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = server.nextPendingConnection()) {
                auto *buffer = new QByteArray;
                connect(socket, &QObject::destroyed, this, [buffer] { delete buffer; });
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    handle(socket, *buffer);
                });
                connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                    if (held.removeAll(socket))
                        ++aborted;
                    socket->deleteLater();
                });
            }
        });
    }

    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); }

    void finishHeld()
    {
        for (QTcpSocket *socket : std::exchange(held, {})) {
            socket->write("data: [DONE]\n\n");
            socket->disconnectFromHost();
        }
    }

    QList<QTcpSocket *> held;
    QList<QByteArray> chats;
    bool hold = false;
    int aborted = 0;
    QByteArray payload = R"({"choices":[{"message":{"content":"ok"}}]})";
    // Last, so that it is destroyed first: its sockets still report their disconnect to held.
    QTcpServer server;

private:
    void handle(QTcpSocket *socket, QByteArray &buffer)
    {
        const qsizetype end = buffer.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        qsizetype length = 0;
        for (const QByteArray &line : buffer.left(end).split('\n')) {
            if (line.toLower().startsWith("content-length:"))
                length = line.mid(15).trimmed().toLongLong();
        }
        if (buffer.size() < end + 4 + length)
            return;
        const QByteArray path = buffer.split(' ').value(1);
        const QByteArray body = buffer.mid(end + 4, length);
        buffer.clear();
        const auto reply = [socket](const QByteArray &type, const QByteArray &data) {
            socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: " + type
                          + "\r\nContent-Length: " + QByteArray::number(data.size()) + "\r\n\r\n" + data);
            socket->disconnectFromHost();
        };
        if (path == "/v1/models") {
            reply("application/json", R"({"data":[{"id":"test-model","meta":{"n_ctx":4096}}]})");
        } else if (path.startsWith("/slots")) {
            reply("application/json", "[{\"is_processing\":false}]");
        } else if (path == "/v1/chat/completions") {
            chats.append(body);
            if (hold) {
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: text/event-stream\r\n\r\n"
                              "data: {\"choices\":[{\"delta\":{\"content\":\"a\"}}]}\n\n");
                held.append(socket);
            } else {
                reply("application/json", payload);
            }
        } else {
            socket->disconnectFromHost();
        }
    }
};
