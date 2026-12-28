// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "batch_generator.h"
#include <algorithm>
#include <charconv>

namespace fractureget {
namespace {
bool parseNumber(std::string_view s, std::uint64_t& n) {
    if (s.empty() || s.size() > 20) return false;
    auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    return ec == std::errc{} && p == s.data() + s.size();
}
bool letterRange(std::string_view a, std::string_view b) {
    if (a.size() != 1 || b.size() != 1) return false;
    return (a[0] >= 'A' && b[0] <= 'Z' && a[0] <= b[0]) ||
           (a[0] >= 'a' && b[0] <= 'z' && a[0] <= b[0]);
}
} // namespace
Result<std::vector<std::string>> BatchGenerator::expand(std::string_view pattern,
                                                        std::string_view first,
                                                        std::string_view last, size_t preview) {
    Error invalid{ErrorCode::InvalidArgument, 0, "Invalid batch pattern or range"};
    if (pattern.find("(*)") == pattern.npos) return invalid;
    std::uint64_t start = 0, end = 0;
    bool letters = letterRange(first, last);
    if (letters) {
        start = first[0];
        end = last[0];
    } else if (!parseNumber(first, start) || !parseNumber(last, end))
        return invalid;
    if (end < start || end - start >= cap) return invalid;
    size_t width =
        (first.starts_with('0') && first.size() > 1) || (last.starts_with('0') && last.size() > 1)
            ? std::max(first.size(), last.size())
            : 0;
    std::vector<std::string> result;
    for (size_t i = 0; i <= end - start && i < preview; ++i) {
        auto token =
            letters ? std::string(1, static_cast<char>(start + i)) : std::to_string(start + i);
        if (token.size() < width) token.insert(0, width - token.size(), '0');
        auto rest = pattern;
        std::string item;
        for (auto pos = rest.find("(*)"); pos != rest.npos; pos = rest.find("(*)")) {
            item += rest.substr(0, pos);
            item += token;
            rest.remove_prefix(pos + 3);
        }
        item += rest;
        result.push_back(std::move(item));
    }
    return result;
}
} // namespace fractureget
