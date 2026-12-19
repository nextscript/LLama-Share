#include "mcppolicy.h"

#include "mcpjson.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QUuid>

using namespace Qt::StringLiterals;
using namespace mcpjson;

namespace {

bool hasType(const json &value, const std::string &type)
{
    if (type == "object")
        return value.is_object();
    if (type == "array")
        return value.is_array();
    if (type == "string")
        return value.is_string();
    if (type == "boolean")
        return value.is_boolean();
    if (type == "null")
        return value.is_null();
    if (type == "number")
        return value.is_number();
    if (type == "integer")
        return value.is_number_integer() || (value.is_number_float() && value.get<double>() == qRound64(value.get<double>()));
    return true; // unknown: the server decides
}

QString check(const json &schema, const json &value, const QString &path, int depth)
{
    if (!schema.is_object() || depth > 32)
        return {};
    const json &type = member(schema, "type");
    bool typeOk = true;
    if (type.is_string()) {
        typeOk = hasType(value, type.get<std::string>());
    } else if (type.is_array() && !type.empty()) {
        typeOk = false;
        for (const json &option : type)
            typeOk = typeOk || (option.is_string() && hasType(value, option.get<std::string>()));
    }
    if (!typeOk)
        return u"%1 has the wrong type, expected %2."_s.arg(path, QString::fromUtf8(dump(type)));
    if (const json &options = member(schema, "enum"); options.is_array()) {
        bool found = false;
        for (const json &option : options)
            found = found || option == value;
        if (!found)
            return u"%1 must be one of %2."_s.arg(path, QString::fromUtf8(dump(options)).left(200));
    }
    if (value.is_object()) {
        const json &properties = member(schema, "properties");
        if (const json &required = member(schema, "required"); required.is_array()) {
            for (const json &name : required) {
                if (name.is_string() && !value.contains(name.get<std::string>()))
                    return u"%1 lacks \"%2\"."_s.arg(path, QString::fromStdString(name.get<std::string>()));
            }
        }
        for (const auto &[name, entry] : value.items()) {
            const bool known = properties.is_object() && properties.contains(name);
            if (known) {
                const QString error = check(properties[name], entry, path + u'.' + QString::fromStdString(name), depth + 1);
                if (!error.isEmpty())
                    return error;
            } else if (member(schema, "additionalProperties") == false && !schema.contains("patternProperties")) {
                return u"%1 contains the unknown field \"%2\"."_s.arg(path, QString::fromStdString(name));
            }
        }
    } else if (value.is_array()) {
        const json &items = member(schema, "items");
        for (size_t i = 0; i < value.size() && items.is_object(); ++i) {
            const QString error = check(items, value[i], u"%1[%2]"_s.arg(path).arg(i), depth + 1);
            if (!error.isEmpty())
                return error;
        }
    }
    return {};
}

// Returns the text that takes the place of the data.
QString storeBinary(const QByteArray &base64, const QString &mime, const QString &folder)
{
    const QByteArray data = QByteArray::fromBase64(base64);
    const QString what = u"%1, %2 bytes"_s.arg(mime.isEmpty() ? u"binary data"_s : mime.left(60)).arg(data.size());
    if (folder.isEmpty())
        return u"[%1: not transferred, only text results are supported]"_s.arg(what);
    QString suffix = QMimeDatabase().mimeTypeForName(mime).preferredSuffix();
    static const QRegularExpression safe(u"^[a-z0-9]{1,8}$"_s);
    if (!safe.match(suffix).hasMatch())
        suffix = u"bin"_s;
    const QString path = u"%1/%2.%3"_s.arg(folder, QUuid::createUuid().toString(QUuid::WithoutBraces), suffix);
    QFile file(path);
    if (!QDir().mkpath(folder) || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(data) != data.size())
        return u"[%1: could not be saved]"_s.arg(what);
    return u"[%1, saved as %2]"_s.arg(what, QDir::toNativeSeparators(path));
}

} // namespace

QString mcppolicy::checkArguments(const QByteArray &schema, const QByteArray &arguments)
{
    const json value = parse(arguments);
    if (!value.is_object())
        return u"The arguments are not a JSON object."_s;
    return check(parse(schema), value, u"arguments"_s, 0);
}

QString mcppolicy::gatewayName(const QString &device, const QString &server, const QString &tool)
{
    static const QRegularExpression forbidden(u"[^A-Za-z0-9_-]"_s);
    QStringList parts{server, tool};
    if (!device.isEmpty())
        parts.prepend(device);
    const QString original = parts.join(u"__"_s);
    QString name = original;
    name.replace(forbidden, u"_"_s);
    bool unique = name == original && name.size() <= 48;
    for (const QString &part : std::as_const(parts)) // "a__b" + "c" must not equal "a" + "b__c"
        unique = unique && !part.contains("__"_L1) && !part.startsWith(u'_') && !part.endsWith(u'_');
    if (unique)
        return name;
    const QByteArray hash = QCryptographicHash::hash(parts.join(u'\n').toUtf8(), QCryptographicHash::Sha256).toHex();
    return name.left(38) + u"__"_s + QString::fromLatin1(hash.left(8));
}

QByteArray mcppolicy::textOnlyResult(const QByteArray &data, const QString &folder)
{
    json result = parse(data);
    if (!result.is_object())
        return errorResult(u"The server returned an invalid result."_s);
    const auto content = result.find("content");
    if (content == result.end() || !content->is_array())
        return dump(result);
    for (json &part : *content) {
        const QString type = text(part, "type");
        if (type == "image"_L1 || type == "audio"_L1) {
            const QString note = storeBinary(text(part, "data").toLatin1(), text(part, "mimeType"), folder);
            part = json{{"type", "text"}, {"text", note.toStdString()}};
        } else if (type == "resource"_L1 && member(member(part, "resource"), "blob").is_string()) {
            const json &resource = part["resource"];
            const QString note = storeBinary(text(resource, "blob").toLatin1(), text(resource, "mimeType"), folder);
            part = json{{"type", "text"}, {"text", note.toStdString()}};
        }
    }
    return dump(result);
}

QByteArray mcppolicy::errorResult(const QString &message)
{
    return dump(json{{"content", json::array({json{{"type", "text"}, {"text", message.toStdString()}}})},
                     {"isError", true}});
}
