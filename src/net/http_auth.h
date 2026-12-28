// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "http_client.h"
#include "internal.h"
#include <bit>
#include <map>

namespace fractureget::net::http {
using Fields = std::map<std::string, std::string>;
inline Fields parameters(std::string_view in, char separator) {
    Fields fields;
    while (!in.empty()) {
        auto eq = in.find('=');
        if (eq == in.npos)
            break;
        auto key = lower(trim(in.substr(0, eq)));
        in = trim(in.substr(eq + 1));
        std::string value;
        if (in.starts_with('"')) {
            in.remove_prefix(1);
            bool closed = false;
            while (!in.empty()) {
                char c = in.front();
                in.remove_prefix(1);
                if (c == '"') {
                    closed = true;
                    break;
                }
                if (c == '\\' && !in.empty()) {
                    c = in.front();
                    in.remove_prefix(1);
                }
                value += c;
            }
            if (!closed)
                break;
        } else
            value = trim(in.substr(0, in.find(separator)));
        fields.emplace(key, value);
        auto next = in.find(separator);
        if (next == in.npos)
            break;
        in.remove_prefix(next + 1);
    }
    return fields;
}
// RFC 1321 for legacy HTTP Digest challenges only.
inline std::string md5(std::string input) {
    static constexpr uint32_t constants[] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static constexpr int shifts[] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    uint64_t bits = input.size() * uint64_t{8};
    input += static_cast<char>(0x80);
    while (input.size() % 64 != 56)
        input += '\0';
    for (int i = 0; i < 8; ++i)
        input += static_cast<char>(bits >> (i * 8));
    uint32_t state[] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    for (size_t pos = 0; pos < input.size(); pos += 64) {
        uint32_t words[16]{};
        for (int i = 0; i < 64; ++i)
            words[i / 4] |= uint32_t(static_cast<uint8_t>(input[pos + i])) << (8 * (i % 4));
        auto [a, b, c, d] = state;
        for (int i = 0; i < 64; ++i) {
            int index = i;
            uint32_t f = (b & c) | (~b & d);
            if (i >= 48) {
                f = c ^ (b | ~d);
                index = (7 * i) % 16;
            } else if (i >= 32) {
                f = b ^ c ^ d;
                index = (3 * i + 5) % 16;
            } else if (i >= 16) {
                f = (b & d) | (c & ~d);
                index = (5 * i + 1) % 16;
            }
            uint32_t next =
                b + std::rotl(a + f + constants[i] + words[index], shifts[(i / 16) * 4 + i % 4]);
            a = d;
            d = c;
            c = b;
            b = next;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
    }
    constexpr std::string_view hex = "0123456789abcdef";
    std::string out;
    for (auto x : state)
        for (int i = 0; i < 4; ++i, x >>= 8) {
            out += hex[(x >> 4) & 15];
            out += hex[x & 15];
        }
    return out;
}
inline std::string quote(std::string_view s) {
    std::string escaped = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\')
            escaped += '\\';
        escaped += c;
    }
    return escaped + '"';
}
// Rank only challenges for which we can actually construct a response.
inline int preference(std::string_view challenge) {
    if (lower(challenge.substr(0, 6)) == "basic ")
        return 1;
    if (lower(challenge.substr(0, 7)) != "digest ")
        return 0;
    auto p = parameters(challenge.substr(7), ',');
    auto algorithm = lower(p["algorithm"]);
    if (!algorithm.empty() && algorithm != "md5" && algorithm != "sha-256")
        return 0;
    if (!p.contains("realm") || p["nonce"].empty())
        return 0;
    bool qop = p.contains("qop");
    if (qop) {
        std::string_view options = p["qop"];
        while (lower(trim(options.substr(0, options.find(',')))) != "auth") {
            auto comma = options.find(',');
            if (comma == options.npos)
                return 0;
            options.remove_prefix(comma + 1);
        }
    }
    return algorithm == "sha-256" ? 3 : 2;
}
inline std::string strongest(const std::vector<std::string> &headers) {
    std::string_view best;
    int rank = 0;
    auto consider = [&](std::string_view value) {
        value = trim(value);
        int score = preference(value);
        if (score > rank) {
            rank = score;
            best = value;
        }
    };
    // A comma can also separate Digest parameters or occur in a quoted realm.
    for (std::string_view line : headers) {
        bool quoted = false;
        size_t start = 0;
        for (size_t i = 0; i < line.size(); ++i) {
            if (quoted && line[i] == '\\') {
                ++i;
            } else if (line[i] == '"') {
                quoted = !quoted;
            } else if (!quoted && line[i] == ',') {
                auto tail = trim(line.substr(i + 1));
                auto sep = tail.find_first_of("= \t,");
                if (sep != tail.npos && trim(tail.substr(sep)).starts_with('='))
                    continue;
                consider(line.substr(start, i - start));
                start = i + 1;
            }
        }
        consider(line.substr(start));
    }
    return std::string(best);
}
inline std::string authenticate(const HttpRequest &req, std::string_view challenge,
                                const std::string &target) {
    int score = preference(challenge);
    if (!score)
        return {};
    if (score == 1)
        return basic(req.username, req.password);
    auto p = parameters(challenge.substr(7), ',');
    auto algorithm = lower(p["algorithm"]);
    bool qop = p.contains("qop");
    auto hash = [&](const std::string &text) {
        return algorithm == "sha-256" ? nuski::core::sha256Hex(text) : md5(text);
    };
    auto ha1 = hash(req.username + ":" + p["realm"] + ":" + req.password);
    auto ha2 = hash(std::string(req.head ? "HEAD:" : "GET:") + target);
    auto cnonce = nuski::core::uuidV4();
    auto digest =
        hash(ha1 + ":" + p["nonce"] + ":" + (qop ? "00000001:" + cnonce + ":auth:" : "") + ha2);
    std::string result = "Digest username=" + quote(req.username) + ", realm=" + quote(p["realm"]) +
                         ", nonce=" + quote(p["nonce"]) + ", uri=" + quote(target) +
                         ", response=" + quote(digest) +
                         ", algorithm=" + (algorithm == "sha-256" ? "SHA-256" : "MD5");
    if (qop)
        result += ", qop=auth, nc=00000001, cnonce=" + quote(cnonce);
    if (p.contains("opaque"))
        result += ", opaque=" + quote(p["opaque"]);
    return result;
}
} // namespace fractureget::net::http
