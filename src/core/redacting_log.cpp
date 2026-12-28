// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "redacting_log.h"
#include <utility>

namespace fractureget {
namespace {
// Mask even malformed authorities that a strict URL parser would reject.
std::string stripAuthorities(std::string_view line) {
    std::string out;
    while (true) {
        auto pos = line.find("//");
        if (pos == line.npos) break;
        out += line.substr(0, pos + 2);
        line.remove_prefix(pos + 2);
        auto end = line.find_first_of("/?# \t\"',{}");
        auto at = line.substr(0, end).rfind('@');
        if (at != line.npos) line.remove_prefix(at + 1);
    }
    out += line;
    return out;
}

bool redactLine(std::string& line) {
    std::string lower = line;
    for (char& c : lower)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    // Discard the entire field including spaces, quoted values and cookie lists.
    for (size_t i = 0; i < lower.size(); ++i) {
        std::string_view tail(lower.data() + i, lower.size() - i);
        for (std::string_view key :
             {"authorization", "cookie", "password", "passwd", "pass", "pwd"}) {
            if (!tail.starts_with(key)) continue;
            if (i && lower[i - 1] >= 'a' && lower[i - 1] <= 'z' && key == "pass") continue;
            auto value = tail.find_first_not_of("\"' \t", key.size());
            if (value == tail.npos) continue;
            if (tail[value] == ':' || tail[value] == '=')
                ++value;
            else if (key == "authorization" || key == "cookie" || value == key.size())
                continue;
            line.resize(i + value);
            line += " [redacted]";
            return true;
        }
    }
    return false;
}
} // namespace
std::string redactLog(std::string_view text) {
    std::string out;
    bool folded = false;
    while (!text.empty()) {
        auto end = text.find_first_of("\r\n");
        auto part = text.substr(0, end);
        if (folded && !part.empty() && (part.front() == ' ' || part.front() == '\t'))
            out += "[redacted]";
        else {
            auto line = stripAuthorities(part);
            folded = redactLine(line);
            out += line;
        }
        if (end == text.npos) break;
        size_t n = text.substr(end).starts_with("\r\n") ? 2 : 1;
        out += text.substr(end, n);
        text.remove_prefix(end + n);
    }
    return out;
}
RedactingLog::RedactingLog(std::function<void(LogEntry)> sink) : sink_(std::move(sink)) {}
void RedactingLog::operator()(LogEntry entry) const {
    entry.message = redactLog(entry.message);
    if (sink_) sink_(std::move(entry));
}
} // namespace fractureget
