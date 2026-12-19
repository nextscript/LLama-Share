#include "transferprotocol.h"

#include <QRegularExpression>
#include <QtEndian>

using namespace Qt::StringLiterals;

QByteArray transfer::encodeChunk(const QUuid &id, qint64 offset, const QByteArray &data)
{
    QByteArray frame;
    frame.reserve(DataHeader + data.size());
    frame.append(char(Version)).append(char(1)).append(id.toRfc4122());
    char position[8];
    qToBigEndian(quint64(offset), position);
    frame.append(position, 8).append(data);
    return frame;
}

std::optional<transfer::Chunk> transfer::decodeChunk(const QByteArray &frame)
{
    if (frame.size() <= DataHeader || frame.size() > DataHeader + ChunkSize || frame[0] != char(Version) || frame[1] != 1)
        return std::nullopt;
    const quint64 offset = qFromBigEndian<quint64>(frame.constData() + 18);
    if (offset > quint64(MaxSize))
        return std::nullopt;
    return Chunk{QUuid::fromRfc4122(QByteArrayView(frame).sliced(2, 16)), qint64(offset), frame.sliced(DataHeader)};
}

std::optional<qint64> transfer::parseSize(const QJsonValue &value)
{
    static const QRegularExpression digits(u"\\A[0-9]{1,19}\\z"_s);
    const QString text = value.toString();
    if (!digits.match(text).hasMatch())
        return std::nullopt;
    bool ok = false;
    const quint64 number = text.toULongLong(&ok);
    return ok && number <= quint64(MaxSize) ? std::optional(qint64(number)) : std::nullopt;
}

QString transfer::safeFileName(const QString &name)
{
    QString out;
    const qsizetype start = qMax(name.lastIndexOf(u'/'), name.lastIndexOf(u'\\')) + 1;
    for (const QChar c : name.sliced(start)) {
        // Control and formatting characters could disguise the real extension.
        if (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format)
            continue;
        out += u"<>:\"|?*"_s.contains(c) ? QChar(u'_') : c;
    }
    out = out.trimmed();
    if (out.size() > 150) {
        const qsizetype dot = out.lastIndexOf(u'.');
        const QString suffix = dot > 0 && out.size() - dot <= 16 ? out.sliced(dot) : QString();
        out = out.left(150 - suffix.size()) + suffix;
    }
    while (out.endsWith(u'.') || out.endsWith(u' '))
        out.chop(1);
    static const QRegularExpression device(
        u"^(con|prn|aux|nul|conin\\$|conout\\$|(com|lpt)[0-9\\x{b9}\\x{b2}\\x{b3}])\\s*(\\..*)?$"_s,
        QRegularExpression::CaseInsensitiveOption);
    if (device.match(out).hasMatch())
        out.prepend(u'_');
    return out.isEmpty() ? u"file"_s : out;
}
