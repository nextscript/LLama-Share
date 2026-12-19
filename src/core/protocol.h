#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <optional>

// Message format on the DataChannel (binary, big-endian):
//   u8 protocol version | u8 type | u32 request ID | payload
// The request ID is 0 for messages that concern the whole session.
namespace protocol {

inline constexpr quint8 Version = 1;
inline constexpr qsizetype HeaderSize = 6;
inline constexpr qsizetype ChunkSize = 16 * 1024;      // safely below any SCTP message limit
inline constexpr qsizetype MaxFrameSize = 64 * 1024;
inline constexpr qint64 HighWaterMark = 1024 * 1024;   // no more refilling from here on
inline constexpr qint64 LowWaterMark = 256 * 1024;

// Additional channels next to the inference channel. The host opens them, and only after both sides
// have announced the matching feature in their Hello. 0.1.0 announces nothing and never sees them.
inline constexpr char ControlChannel[] = "llamashare.control.v1";          // JSON objects
inline constexpr char McpChannel[] = "llamashare.mcp.v1";                  // see mcp/mcppeerbridge.h
inline constexpr char FileControlChannel[] = "llamashare.file.control.v1"; // see transfer/transferprotocol.h
inline constexpr char FileDataChannel[] = "llamashare.file.data.v1";
inline constexpr qint64 FileHighWaterMark = 512 * 1024;  // keeps the shared path free for inference
inline constexpr qint64 FileLowWaterMark = 128 * 1024;

enum class Type : quint8 {
    Hello = 1,         // JSON: session data
    Request = 2,       // JSON: method, path, length
    RequestBody = 3,   // raw data
    RequestEnd = 4,
    ResponseHead = 5,  // JSON: status, contentType
    ResponseBody = 6,  // raw data
    ResponseEnd = 7,
    Error = 8,         // JSON: status, code, message
    Cancel = 9,
    Path = 10,         // JSON: relay (locally selected ICE path)
    Bye = 11,          // JSON: message
};

struct Frame {
    Type type = Type::Hello;
    quint32 id = 0;
    QByteArray payload;

    QJsonObject json() const;
};

QByteArray encode(Type type, quint32 id, const QByteArray &payload = {});
QByteArray encode(Type type, quint32 id, const QJsonObject &payload);
QByteArray encodeError(quint32 id, int status, const QString &code, const QString &message);

// Empty on wrong version, unknown type or invalid size.
std::optional<Frame> decode(const QByteArray &data);

// Error body in OpenAI format.
QByteArray openAiError(int status, const QString &code, const QString &message);

} // namespace protocol
