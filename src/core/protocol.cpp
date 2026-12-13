#include "protocol.h"

#include <QJsonDocument>
#include <QtEndian>

namespace protocol {

QJsonObject Frame::json() const
{
    return QJsonDocument::fromJson(payload).object();
}

QByteArray encode(Type type, quint32 id, const QByteArray &payload)
{
    QByteArray out(HeaderSize, Qt::Uninitialized);
    out[0] = char(Version);
    out[1] = char(type);
    qToBigEndian(id, out.data() + 2);
    out += payload;
    return out;
}

QByteArray encode(Type type, quint32 id, const QJsonObject &payload)
{
    return encode(type, id, QJsonDocument(payload).toJson(QJsonDocument::Compact));
}

QByteArray encodeError(quint32 id, int status, const QString &code, const QString &message)
{
    return encode(Type::Error, id, QJsonObject{{QStringLiteral("status"), status},
                                               {QStringLiteral("code"), code},
                                               {QStringLiteral("message"), message}});
}

std::optional<Frame> decode(const QByteArray &data)
{
    if (data.size() < HeaderSize || data.size() > MaxFrameSize || quint8(data[0]) != Version)
        return std::nullopt;
    const quint8 type = quint8(data[1]);
    if (type < quint8(Type::Hello) || type > quint8(Type::Bye))
        return std::nullopt;
    return Frame{Type(type), qFromBigEndian<quint32>(data.constData() + 2), data.mid(HeaderSize)};
}

QByteArray openAiError(int status, const QString &code, const QString &message)
{
    const QString type = status >= 500    ? QStringLiteral("server_error")
                         : status == 429 ? QStringLiteral("rate_limit_error")
                         : status == 401 ? QStringLiteral("authentication_error")
                                         : QStringLiteral("invalid_request_error");
    const QJsonObject error{{QStringLiteral("message"), message},
                            {QStringLiteral("type"), type},
                            {QStringLiteral("code"), code}};
    return QJsonDocument(QJsonObject{{QStringLiteral("error"), error}})
        .toJson(QJsonDocument::Compact);
}

} // namespace protocol
