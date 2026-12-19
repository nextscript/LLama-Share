#pragma once

// Only for the .cpp files in this folder. QJson would sort the keys of tool schemas and arguments,
// but their order shapes how the model writes arguments.
#include "requestfilter.h"

#include <QByteArray>
#include <QString>

#include <nlohmann/json.hpp>

namespace mcpjson {

using json = nlohmann::ordered_json;

// Discarded (is_discarded()) if it is not valid JSON or nested too deeply.
inline json parse(const QByteArray &data)
{
    if (!jsonDepthOk(data, 200))
        return json(json::value_t::discarded);
    return json::parse(data.cbegin(), data.cend(), nullptr, false);
}

inline QByteArray dump(const json &value, int indent = -1)
{
    return QByteArray::fromStdString(value.dump(indent, ' ', false, json::error_handler_t::replace));
}

inline QString text(const json &object, const char *key)
{
    if (!object.is_object())
        return {};
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? QString::fromStdString(it->get_ref<const std::string &>())
                                                 : QString();
}

inline json string(const QString &value)
{
    return json(value.toStdString());
}

inline const json &member(const json &object, const char *key)
{
    static const json none;
    if (!object.is_object())
        return none;
    const auto it = object.find(key);
    return it == object.end() ? none : *it;
}

} // namespace mcpjson
