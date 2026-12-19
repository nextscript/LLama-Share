#include "requestfilter.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>
#include <string_view>

using json = nlohmann::ordered_json;

// Deeply nested JSON would blow the stack during recursive serialization.
bool jsonDepthOk(const QByteArray &body, int limit)
{
    int depth = 0;
    bool inString = false;
    for (qsizetype i = 0; i < body.size(); ++i) {
        const char c = body[i];
        if (inString) {
            if (c == '\\')
                ++i;
            else if (c == '"')
                inString = false;
        } else if (c == '"') {
            inString = true;
        } else if (c == '{' || c == '[') {
            if (++depth > limit)
                return false;
        } else if (c == '}' || c == ']') {
            --depth;
        }
    }
    return true;
}

namespace {

struct Reject {
    int status;
    QString code;
    QString message;
};

[[noreturn]] void reject(const QString &message, const QString &code = QStringLiteral("invalid_request"),
                         int status = 400)
{
    throw Reject{status, code, message};
}

void copyIf(const json &from, json &to, const char *key, bool (json::*check)() const noexcept)
{
    const auto it = from.find(key);
    if (it != from.end() && ((*it).*check)())
        to[key] = *it;
}

json filterContent(const json &content)
{
    if (content.is_string() || content.is_null())
        return content;
    if (!content.is_array())
        reject(QStringLiteral("content must be text or a list of text parts."));
    json parts = json::array();
    for (const json &part : content) {
        if (!part.is_object() || part.value("type", json()) != "text" || !part.contains("text")
            || !part["text"].is_string())
            reject(QStringLiteral("Only text content is allowed. Images, audio and files "
                                  "are not supported."),
                   QStringLiteral("unsupported_content"));
        parts.push_back({{"type", "text"}, {"text", part["text"]}});
    }
    return parts;
}

json filterToolCalls(const json &calls)
{
    if (!calls.is_array())
        reject(QStringLiteral("tool_calls must be a list."));
    json out = json::array();
    for (const json &call : calls) {
        if (!call.is_object() || !call.contains("function") || !call["function"].is_object())
            reject(QStringLiteral("Invalid entry in tool_calls."));
        const json &function = call["function"];
        json entry;
        copyIf(call, entry, "id", &json::is_string);
        entry["type"] = "function";
        json &target = entry["function"] = json::object();
        copyIf(function, target, "name", &json::is_string);
        copyIf(function, target, "arguments", &json::is_string);
        if (!target.contains("name"))
            reject(QStringLiteral("Tool call without a function name."));
        out.push_back(std::move(entry));
    }
    return out;
}

json filterMessages(const json &messages)
{
    static constexpr std::string_view roles[] = {"system", "developer", "user", "assistant", "tool"};
    json out = json::array();
    for (const json &message : messages) {
        if (!message.is_object() || !message.contains("role") || !message["role"].is_string())
            reject(QStringLiteral("Message without a valid role."));
        const std::string &role = message["role"].get_ref<const json::string_t &>();
        if (std::find(std::begin(roles), std::end(roles), role) == std::end(roles))
            reject(QStringLiteral("Unknown message role."));
        json entry{{"role", role}};
        if (message.contains("content"))
            entry["content"] = filterContent(message["content"]);
        copyIf(message, entry, "name", &json::is_string);
        copyIf(message, entry, "reasoning_content", &json::is_string);
        copyIf(message, entry, "tool_call_id", &json::is_string);
        if (message.contains("tool_calls") && !message["tool_calls"].is_null())
            entry["tool_calls"] = filterToolCalls(message["tool_calls"]);
        out.push_back(std::move(entry));
    }
    return out;
}

json filterTools(const json &tools)
{
    if (!tools.is_array())
        reject(QStringLiteral("tools must be a list."));
    json out = json::array();
    for (const json &tool : tools) {
        if (!tool.is_object() || tool.value("type", json()) != "function"
            || !tool.contains("function") || !tool["function"].is_object())
            reject(QStringLiteral("Only tools of type function are allowed."));
        const json &function = tool["function"];
        json target = json::object();
        copyIf(function, target, "name", &json::is_string);
        copyIf(function, target, "description", &json::is_string);
        copyIf(function, target, "parameters", &json::is_object);
        copyIf(function, target, "strict", &json::is_boolean);
        out.push_back({{"type", "function"}, {"function", std::move(target)}});
    }
    return out;
}

FilterResult filter(const QByteArray &body, const QString &sharedModel, int maxOutputTokens)
{
    if (!jsonDepthOk(body, 200))
        reject(QStringLiteral("JSON is nested too deeply."));
    const json in = json::parse(body.cbegin(), body.cend(), nullptr, false);
    if (!in.is_object())
        reject(QStringLiteral("The request is not a valid JSON object."));

    if (!in.contains("model") || !in["model"].is_string())
        reject(QStringLiteral("The field model is missing."));
    if (in["model"].get_ref<const json::string_t &>() != sharedModel.toStdString())
        reject(QStringLiteral("This model is not shared."),
               QStringLiteral("model_not_found"), 404);
    if (!in.contains("messages") || !in["messages"].is_array() || in["messages"].empty())
        reject(QStringLiteral("The field messages is missing or empty."));
    if (in.contains("n") && !in["n"].is_null() && in["n"] != 1)
        reject(QStringLiteral("Only n = 1 is allowed."));

    FilterResult result;
    json out;
    out["model"] = in["model"];
    out["messages"] = filterMessages(in["messages"]);
    if (in.contains("tools") && !in["tools"].is_null())
        out["tools"] = filterTools(in["tools"]);
    if (in.contains("tool_choice") && (in["tool_choice"].is_string() || in["tool_choice"].is_object()))
        out["tool_choice"] = in["tool_choice"];
    copyIf(in, out, "parallel_tool_calls", &json::is_boolean);

    result.stream = in.contains("stream") && in["stream"].is_boolean() && in["stream"].get<bool>();
    out["stream"] = result.stream;
    if (result.stream && in.contains("stream_options") && in["stream_options"].is_object()) {
        json options = json::object();
        copyIf(in["stream_options"], options, "include_usage", &json::is_boolean);
        out["stream_options"] = std::move(options);
    }

    for (const char *key : {"temperature", "top_p", "frequency_penalty", "presence_penalty"})
        copyIf(in, out, key, &json::is_number);
    copyIf(in, out, "seed", &json::is_number_integer);
    copyIf(in, out, "reasoning_effort", &json::is_string);
    copyIf(in, out, "response_format", &json::is_object);
    if (in.contains("stop") && (in["stop"].is_string() || in["stop"].is_array()))
        out["stop"] = in["stop"];

    // The host's output limit always applies, even if the agent sends none or -1.
    std::int64_t limit = maxOutputTokens;
    for (const char *key : {"max_completion_tokens", "max_tokens"}) {
        if (in.contains(key) && in[key].is_number_integer()) {
            const auto wanted = in[key].get<std::int64_t>();
            if (wanted > 0)
                limit = std::min(limit, wanted);
            break;
        }
    }
    out["max_tokens"] = limit;

    const std::string text = out.dump(-1, ' ', false, json::error_handler_t::replace);
    result.body = QByteArray(text.data(), qsizetype(text.size()));
    return result;
}

} // namespace

FilterResult filterChatRequest(const QByteArray &body, const QString &sharedModel,
                               int maxOutputTokens)
{
    FilterResult failed;
    try {
        return filter(body, sharedModel, maxOutputTokens);
    } catch (const Reject &r) {
        failed.status = r.status;
        failed.code = r.code;
        failed.message = r.message;
    } catch (const std::exception &) {
        failed.status = 400;
        failed.code = QStringLiteral("invalid_request");
        failed.message = QStringLiteral("The request could not be processed.");
    }
    return failed;
}
