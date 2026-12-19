#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QUuid>

#include <optional>

// File transfer between the two ends of a connection.
//
// Control channel, JSON objects {t, id, ...}. Sizes and offsets are decimal strings.
//   offer    {v, name, size, again}   again = continuation of an interrupted transfer
//   accept   {offset, sha256}         offset > 0: the receiver already has this part, with this hash
//   reject   {code}
//   ack      {offset}                 written up to here without gaps
//   pause / resume
//   finish   {size, sha256}           of the whole file
//   complete                          checked and stored under its final name
//   cancel
//   error    {code}
//
// Data channel, binary, big-endian:
//   u8 version = 1 | u8 type = 1 | 16 bytes transfer UUID (RFC 4122) | u64 offset | 1..16384 bytes
namespace transfer {

inline constexpr int Version = 1;
inline constexpr qsizetype DataHeader = 26;
inline constexpr qsizetype ChunkSize = 16 * 1024;
inline constexpr qsizetype MaxControlSize = 16 * 1024;
inline constexpr qint64 Window = 4 * 1024 * 1024;       // unconfirmed bytes per transfer
inline constexpr qint64 AckInterval = 256 * 1024;
inline constexpr qint64 MaxSize = Q_INT64_C(1) << 60;
inline constexpr int StallSeconds = 120;                // no confirmation for this long = failed

struct Chunk {
    QUuid id;
    qint64 offset = 0;
    QByteArray data;
};

QByteArray encodeChunk(const QUuid &id, qint64 offset, const QByteArray &data);
std::optional<Chunk> decodeChunk(const QByteArray &frame);

// Decimal string without sign, at most MaxSize.
std::optional<qint64> parseSize(const QJsonValue &value);

// Turns a name from the other side into a harmless file name without a path.
QString safeFileName(const QString &name);

} // namespace transfer
