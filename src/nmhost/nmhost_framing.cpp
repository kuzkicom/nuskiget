// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nmhost_framing.h"

#include <nuski/core/json.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <utility>

namespace fractureget::nmhost {
namespace {

using nuski::core::JsonValue;

void setError(std::string* error, std::string message) {
    if (error) *error = std::move(message);
}

std::uint32_t decodeLength(const unsigned char header[4]) noexcept {
    std::uint32_t length = 0;
    static_assert(sizeof(length) == 4);
    std::memcpy(&length, header, sizeof(length));
    return length;
}

void encodeLength(std::uint32_t length, unsigned char header[4]) noexcept {
    static_assert(sizeof(length) == 4);
    std::memcpy(header, &length, sizeof(length));
}

bool validLength(std::uint32_t length) noexcept {
    return length > 0 && length <= maxMessageBytes;
}

bool continuation(unsigned char byte) noexcept {
    return (byte & 0xC0u) == 0x80u;
}

bool continuationAt(std::string_view text, std::size_t index, unsigned char lo,
                    unsigned char hi) noexcept {
    if (index >= text.size()) return false;
    const auto byte = static_cast<unsigned char>(text[index]);
    return byte >= lo && byte <= hi;
}

bool validSequence(std::string_view text, std::size_t i, std::size_t length) noexcept {
    if (i + length > text.size()) return false;
    if (length == 1) return true;
    const auto first = static_cast<unsigned char>(text[i]);
    const auto second = static_cast<unsigned char>(text[i + 1]);
    if (length == 2) return continuation(second);
    if (length == 3) {
        if (first == 0xE0u && !(second >= 0xA0u && second <= 0xBFu)) return false;
        if (first == 0xEDu && !(second >= 0x80u && second <= 0x9Fu)) return false;
        if (first != 0xE0u && first != 0xEDu && !continuation(second)) return false;
        return continuationAt(text, i + 2, 0x80u, 0xBFu);
    }
    if (first == 0xF0u && !(second >= 0x90u && second <= 0xBFu)) return false;
    if (first == 0xF4u && !(second >= 0x80u && second <= 0x8Fu)) return false;
    if (first != 0xF0u && first != 0xF4u && !continuation(second)) return false;
    return continuationAt(text, i + 2, 0x80u, 0xBFu)
        && continuationAt(text, i + 3, 0x80u, 0xBFu);
}

std::size_t utf8SequenceLength(unsigned char first) noexcept {
    if (first < 0x80u) return 1;
    if (first >= 0xC2u && first <= 0xDFu) return 2;
    if (first >= 0xE0u && first <= 0xEFu) return 3;
    if (first >= 0xF0u && first <= 0xF4u) return 4;
    return 0;
}

bool headerSafe(std::string_view value) noexcept {
    return std::ranges::none_of(value, [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte < 0x20u || byte == 0x7Fu;
    });
}

bool safeRequestId(std::string_view value) noexcept {
    return !value.empty() && value.size() <= maxRequestIdBytes
        && std::ranges::all_of(value, [](char c) {
               const auto byte = static_cast<unsigned char>(c);
               return byte >= 0x21u && byte <= 0x7Eu;
           });
}

const JsonValue* member(const JsonValue::Object& object, std::string_view key) {
    const auto it = object.find(std::string(key));
    return it == object.end() ? nullptr : &it->second;
}

bool stringMember(const JsonValue::Object& object, std::string_view key, std::string& output,
                  std::string& error) {
    const auto* value = member(object, key);
    if (!value) return true;
    const auto* text = value->getIf<std::string>();
    if (!text) {
        error = "Field '" + std::string(key) + "' must be a string";
        return false;
    }
    output = *text;
    return true;
}

bool allowedTopLevelKey(std::string_view key) noexcept {
    constexpr std::array keys{"version", "requestId", "action", "url", "referer", "userAgent",
                              "filename", "includeCookies", "cookies", "links"};
    return std::ranges::find(keys, key) != keys.end();
}

bool forbiddenInjectionKey(std::string_view key) noexcept {
    return key == "saveDir" || key == "scanner" || key == "command";
}

ValidationResult reject(std::string error, std::string requestId = {}) {
    ValidationResult result;
    result.error = std::move(error);
    result.requestId = std::move(requestId);
    return result;
}

bool validateOptionalUrl(const JsonValue::Object& object, std::string_view key,
                         std::string& output, std::string& error) {
    if (!stringMember(object, key, output, error)) return false;
    if (!output.empty() && !validTransportUrl(output)) {
        error = "Field '" + std::string(key) + "' is not a permitted URL";
        return false;
    }
    return true;
}

bool validateHeaderField(const JsonValue::Object& object, std::string_view key,
                         std::size_t maxBytes, std::string& output, std::string& error) {
    if (!stringMember(object, key, output, error)) return false;
    if (output.size() > maxBytes || !headerSafe(output)) {
        error = "Field '" + std::string(key) + "' contains prohibited header characters";
        return false;
    }
    return true;
}

bool validateFilename(const JsonValue::Object& object, std::string& output, std::string& error) {
    std::string hint;
    if (!stringMember(object, "filename", hint, error)) return false;
    output = sanitizeFilenameHint(hint);
    return true;
}

bool validateCookies(const JsonValue::Object& object, ValidatedRequest& output,
                     std::string& error) {
    if (const auto* enabled = member(object, "includeCookies")) {
        const auto* boolean = enabled->getIf<bool>();
        if (!boolean) {
            error = "Field 'includeCookies' must be a boolean";
            return false;
        }
        output.includeCookies = *boolean;
    }
    if (!stringMember(object, "cookies", output.cookies, error)) return false;
    if (!output.cookies.empty() && !output.includeCookies) {
        error = "Cookies require explicit opt-in";
        return false;
    }
    if (output.cookies.size() > maxCookieBytes || !headerSafe(output.cookies)) {
        error = "Cookies are invalid for transport";
        return false;
    }
    return true;
}

bool validateLinkObject(const JsonValue& value, LinkRequest& output, std::string& error) {
    const auto* object = value.getIf<JsonValue::Object>();
    if (!object) {
        error = "Every link must be an object";
        return false;
    }
    for (const auto& [key, ignored] : *object) {
        (void)ignored;
        if (key != "url" && key != "title" && key != "filename") {
            error = "Link object contains an unsupported field";
            return false;
        }
    }
    if (!stringMember(*object, "url", output.url, error) || output.url.empty()
        || !validTransportUrl(output.url)) {
        error = "Every link requires a permitted URL";
        return false;
    }
    if (!stringMember(*object, "title", output.title, error)) return false;
    std::string hint;
    if (!stringMember(*object, "filename", hint, error)) return false;
    output.filename = sanitizeFilenameHint(hint);
    return true;
}

bool validateLinks(const JsonValue::Object& object, ValidatedRequest& output,
                   std::string& error) {
    const auto* linksValue = member(object, "links");
    if (!linksValue) {
        error = "enqueue_links requires a links array";
        return false;
    }
    const auto* links = linksValue->getIf<JsonValue::Array>();
    if (!links || links->empty() || links->size() > maxLinksPerMessage) {
        error = "links must contain between 1 and 512 entries";
        return false;
    }
    output.links.reserve(links->size());
    for (const auto& value : *links) {
        LinkRequest link;
        if (!validateLinkObject(value, link, error)) return false;
        output.links.push_back(std::move(link));
    }
    return true;
}

std::string actionName(RequestAction action) {
    switch (action) {
    case RequestAction::Ping: return "ping";
    case RequestAction::Enqueue: return "enqueue";
    case RequestAction::EnqueueLinks: return "enqueue_links";
    }
    return "ping";
}

bool parseAction(const std::string& action, RequestAction& output) noexcept {
    if (action == "ping") output = RequestAction::Ping;
    else if (action == "enqueue") output = RequestAction::Enqueue;
    else if (action == "enqueue_links") output = RequestAction::EnqueueLinks;
    else return false;
    return true;
}

void truncateUtf8(std::string& value, std::size_t limit) {
    if (value.size() <= limit) return;
    std::size_t end = limit;
    while (end > 0 && continuation(static_cast<unsigned char>(value[end]))) --end;
    value.resize(end);
}

std::string lowerAscii(std::string_view text) {
    std::string output(text);
    std::ranges::transform(output, output.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return output;
}

bool windowsDeviceName(std::string_view leaf) {
    constexpr std::array names{"con",  "prn",  "aux",  "nul",  "com1", "com2", "com3",
                               "com4", "com5", "com6", "com7", "com8", "com9", "lpt1",
                               "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
    const auto stem = lowerAscii(leaf.substr(0, leaf.find('.')));
    return std::ranges::find(names, stem) != names.end();
}

} // namespace

void FrameDecoder::append(std::string_view bytes) {
    if (!failed_) buffer_.append(bytes);
}

FrameReadResult FrameDecoder::next() {
    if (failed_) return {FrameReadStatus::Error, {}, "Frame decoder is in a failed state"};
    if (buffer_.size() < 4) return {FrameReadStatus::NeedMoreData, {}, {}};
    unsigned char header[4]{};
    std::memcpy(header, buffer_.data(), sizeof(header));
    const auto length = decodeLength(header);
    if (!validLength(length)) {
        failed_ = true;
        const auto reason = length == 0 ? "Frame length must not be zero"
                                        : "Frame length exceeds the 1 MiB limit";
        buffer_.clear();
        return {FrameReadStatus::Error, {}, reason};
    }
    if (buffer_.size() < sizeof(header) + length) return {FrameReadStatus::NeedMoreData, {}, {}};
    FrameReadResult result;
    result.status = FrameReadStatus::Message;
    result.payload = buffer_.substr(sizeof(header), length);
    buffer_.erase(0, sizeof(header) + length);
    return result;
}

bool encodeFrame(std::string_view message, std::string& frame, std::string* error) {
    if (message.empty() || message.size() > static_cast<std::size_t>(maxMessageBytes)) {
        setError(error, "Outbound message must contain 1 to 1048576 bytes");
        return false;
    }
    unsigned char header[4]{};
    encodeLength(static_cast<std::uint32_t>(message.size()), header);
    frame.assign(reinterpret_cast<const char*>(header), sizeof(header));
    frame.append(message);
    return true;
}

FrameReadStatus readFrame(std::FILE* input, std::string& message, std::string* error) {
    if (!input) {
        setError(error, "Input stream is not open");
        return FrameReadStatus::Error;
    }
    unsigned char header[4]{};
    std::size_t used = 0;
    while (used < sizeof(header)) {
        const auto count = std::fread(header + used, 1, sizeof(header) - used, input);
        if (count > 0) {
            used += count;
            continue;
        }
        if (std::feof(input) && used == 0) return FrameReadStatus::EndOfStream;
        setError(error, std::feof(input) ? "Truncated frame length" : "Failed to read frame length");
        return FrameReadStatus::Error;
    }
    const auto length = decodeLength(header);
    if (!validLength(length)) {
        setError(error, length == 0 ? "Frame length must not be zero"
                                    : "Frame length exceeds the 1 MiB limit");
        return FrameReadStatus::Error;
    }
    message.assign(length, '\0');
    std::size_t received = 0;
    while (received < length) {
        const auto count = std::fread(message.data() + received, 1, length - received, input);
        if (count > 0) {
            received += count;
            continue;
        }
        setError(error, std::feof(input) ? "Truncated frame payload" : "Failed to read frame payload");
        message.clear();
        return FrameReadStatus::Error;
    }
    return FrameReadStatus::Message;
}

bool writeFrame(std::FILE* output, std::string_view message, std::string* error) {
    if (!output) {
        setError(error, "Output stream is not open");
        return false;
    }
    std::string frame;
    if (!encodeFrame(message, frame, error)) return false;
    std::size_t written = 0;
    while (written < frame.size()) {
        const auto count = std::fwrite(frame.data() + written, 1, frame.size() - written, output);
        if (count == 0) {
            setError(error, "Failed to write protocol frame");
            return false;
        }
        written += count;
    }
    if (std::fflush(output) != 0) {
        setError(error, "Failed to flush protocol output");
        return false;
    }
    return true;
}

bool isValidUtf8(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i]);
        const auto length = utf8SequenceLength(first);
        if (length == 0 || !validSequence(text, i, length)) return false;
        i += length;
    }
    return true;
}

bool digitsOnly(std::string_view value) noexcept {
    return !value.empty()
        && std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; });
}

bool validAuthority(std::string_view authority) noexcept {
    if (authority.empty()) return false;
    const auto userinfoEnd = authority.rfind('@');
    const auto hostPort = userinfoEnd == std::string_view::npos ? authority
                                                                 : authority.substr(userinfoEnd + 1);
    if (hostPort.empty()) return false;
    if (hostPort.front() == '[') {
        const auto closing = hostPort.find(']');
        if (closing == std::string_view::npos || closing == 1) return false;
        const auto port = hostPort.substr(closing + 1);
        return port.empty() || (port.front() == ':' && digitsOnly(port.substr(1)));
    }
    const auto colon = hostPort.rfind(':');
    const auto host = colon == std::string_view::npos ? hostPort : hostPort.substr(0, colon);
    if (host.empty() || host.find(':') != std::string_view::npos) return false;
    return colon == std::string_view::npos || digitsOnly(hostPort.substr(colon + 1));
}

bool validTransportUrl(std::string_view url) noexcept {
    if (url.empty() || url.size() > maxUrlBytes || !headerSafe(url)) return false;
    const auto schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos || schemeEnd + 3 >= url.size()) return false;
    const auto scheme = url.substr(0, schemeEnd);
    if (scheme != "http" && scheme != "https" && scheme != "ftp" && scheme != "ftps")
        return false;
    const auto remainder = url.substr(schemeEnd + 3);
    const auto authorityEnd = remainder.find_first_of("/?#");
    return validAuthority(remainder.substr(0, authorityEnd));
}

std::string sanitizeFilenameHint(std::string_view hint) {
    const auto leafStart = hint.find_last_of("/\\");
    std::string leaf(leafStart == std::string_view::npos ? hint : hint.substr(leafStart + 1));
    std::string clean;
    clean.reserve(leaf.size());
    for (const char c : leaf) {
        const auto byte = static_cast<unsigned char>(c);
        const bool prohibited = byte < 0x20u || byte == 0x7Fu || c == ':' || c == '<' || c == '>'
            || c == '"' || c == '|' || c == '?' || c == '*';
        if (!prohibited) clean += c;
    }
    while (!clean.empty() && (clean.back() == '.' || clean.back() == ' ')) clean.pop_back();
    truncateUtf8(clean, 255);
    while (!clean.empty() && (clean.back() == '.' || clean.back() == ' ')) clean.pop_back();
    if (clean.empty() || clean == "." || clean == ".." || windowsDeviceName(clean)) return {};
    return clean;
}

ValidationResult validateRequestJson(std::string_view jsonText) {
    if (jsonText.size() > maxMessageBytes) return reject("JSON message exceeds the 1 MiB limit");
    if (!isValidUtf8(jsonText)) return reject("JSON message is not valid UTF-8");
    nuski::core::ParseError parseError;
    const nuski::core::JsonParseOptions options{.rejectDuplicateKeys = true, .maxDepth = 16};
    const auto parsed = JsonValue::parse(jsonText, options, &parseError);
    if (!parsed) return reject("Invalid JSON: " + parseError.message);
    const auto* object = parsed->getIf<JsonValue::Object>();
    if (!object) return reject("Request must be a JSON object");

    for (const auto& [key, ignored] : *object) {
        (void)ignored;
        if (forbiddenInjectionKey(key)) return reject("Browser-controlled path, scanner, and command fields are forbidden");
        if (!allowedTopLevelKey(key)) return reject("Request contains an unsupported field");
    }

    std::string requestId;
    std::string error;
    if (!stringMember(*object, "requestId", requestId, error) || !safeRequestId(requestId))
        return reject(error.empty() ? "requestId is invalid" : error);
    const auto* versionValue = member(*object, "version");
    const auto* version = versionValue ? versionValue->getIf<std::int64_t>() : nullptr;
    if (!version || *version != 1) return reject("Only schema version 1 is supported", requestId);
    std::string actionText;
    if (!stringMember(*object, "action", actionText, error)) return reject(error, requestId);

    ValidatedRequest output;
    output.requestId = requestId;
    if (!parseAction(actionText, output.action)) return reject("Unsupported action", requestId);
    if (!validateOptionalUrl(*object, "url", output.url, error)
        || !validateOptionalUrl(*object, "referer", output.referer, error)
        || !validateHeaderField(*object, "userAgent", 1024, output.userAgent, error)
        || !validateFilename(*object, output.filename, error)
        || !validateCookies(*object, output, error)) {
        return reject(error, requestId);
    }
    if (output.action == RequestAction::Enqueue && output.url.empty())
        return reject("enqueue requires a URL", requestId);
    if (output.action == RequestAction::EnqueueLinks
        && !validateLinks(*object, output, error)) {
        return reject(error, requestId);
    }

    ValidationResult result;
    result.ok = true;
    result.requestId = requestId;
    result.request = std::move(output);
    return result;
}

std::string ValidatedRequest::toJson() const {
    JsonValue::Object root;
    root["version"] = static_cast<std::int64_t>(1);
    root["requestId"] = requestId;
    root["action"] = actionName(action);
    if (!url.empty()) root["url"] = url;
    if (!referer.empty()) root["referer"] = referer;
    if (!userAgent.empty()) root["userAgent"] = userAgent;
    if (!filename.empty()) root["filename"] = filename;
    if (includeCookies) {
        root["includeCookies"] = true;
        root["cookies"] = cookies;
    }
    if (!links.empty()) {
        JsonValue::Array array;
        array.reserve(links.size());
        for (const auto& link : links) {
            JsonValue::Object item;
            item["url"] = link.url;
            if (!link.title.empty()) item["title"] = link.title;
            if (!link.filename.empty()) item["filename"] = link.filename;
            array.emplace_back(std::move(item));
        }
        root["links"] = std::move(array);
    }
    return JsonValue(std::move(root)).serialize();
}

std::string makeOkResponse(std::string_view requestId) {
    JsonValue::Object root;
    root["ok"] = true;
    root["requestId"] = std::string(requestId);
    return JsonValue(std::move(root)).serialize();
}

std::string makeErrorResponse(std::string_view requestId, std::string_view error) {
    JsonValue::Object root;
    root["ok"] = false;
    root["requestId"] = std::string(requestId);
    root["error"] = std::string(error);
    return JsonValue(std::move(root)).serialize();
}

} // namespace fractureget::nmhost
