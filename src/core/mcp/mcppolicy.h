#pragma once

#include <QByteArray>
#include <QString>

// Rules that apply to every tool call, no matter where it comes from.
namespace mcppolicy {

// Checks arguments against the parts of JSON Schema that tools use: type, required, properties,
// additionalProperties, items, enum. Returns an empty string if nothing contradicts the schema.
QString checkArguments(const QByteArray &schema, const QByteArray &arguments);

// Unique tool name for agents: only A-Z a-z 0-9 _ -, at most 48 characters, because agents put their
// own prefix in front of it and models only accept 64. Names that had to be changed get a hash
// of their origin, so that two tools never share a name.
QString gatewayName(const QString &device, const QString &server, const QString &tool);

// Replaces images, audio and embedded binary data in a tool result with a short text. If folder is
// set, the data is stored there and the text names the file.
QByteArray textOnlyResult(const QByteArray &result, const QString &folder);

QByteArray errorResult(const QString &message); // tool result with isError

} // namespace mcppolicy
