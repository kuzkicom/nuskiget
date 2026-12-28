// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "socket_stream.h"
#include <algorithm>
#include <charconv>
#include <nuski/core/crypto.h>

namespace fractureget::net {
inline Error fail(ErrorCode code, std::string message, int os = 0) {
    return {code, os, std::move(message)};
}
inline IoStep blocked(WaitInterest interest) { return {0, interest, false, {}}; }
inline IoStep failed(Error err) { return {0, WaitInterest::None, false, std::move(err)}; }
inline IoStep done(size_t n = 0, bool eof = false) { return {n, WaitInterest::None, eof, {}}; }
inline Bytes bytes(std::string_view s) {
    return {reinterpret_cast<const uint8_t *>(s.data()), s.size()};
}
inline std::string basic(std::string_view user, std::string_view pass) {
    return "Basic " + nuski::core::base64Encode(bytes(std::string(user) + ":" + std::string(pass)));
}
inline bool clean(std::string_view s) {
    return std::ranges::none_of(s, [](unsigned char c) { return c < 32 || c == 127; });
}
inline std::string lower(std::string_view s) {
    std::string out(s);
    for (auto &c : out)
        if (c >= 'A' && c <= 'Z')
            c += 32;
    return out;
}
inline std::string_view trim(std::string_view s) {
    const auto start = s.find_first_not_of(" \t\r\n");
    if (start == s.npos)
        return {};
    return s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
}
template <class T> bool number(std::string_view s, T &out, int base = 10) {
    if (s.empty())
        return false;
    auto end = s.data() + s.size();
    auto r = std::from_chars(s.data(), end, out, base);
    return r.ptr == end && r.ec == std::errc{};
}
inline Error protocol(std::string s) { return fail(ErrorCode::ProtocolError, std::move(s)); }
class Reader {
    Transport &stream_;
    Operation op_;
    std::array<uint8_t, 16384> buffer_{};
    size_t first_{}, last_{};

  public:
    Reader(Transport &stream, Operation op) : stream_(stream), op_(op) {}
    Result<std::string> line(size_t limit = 65536, bool exact = false);
    Error pump(std::optional<uint64_t> count, const Sink &sink);
};
} // namespace fractureget::net
