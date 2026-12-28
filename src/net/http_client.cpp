// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "http_auth.h"
#include "http_response.h"
#include "tls_stream.h"
#include <chrono>
#include <ctime>
#include <iomanip>
#include <nuski/core/url.h>
#include <sstream>

namespace fractureget::net {
namespace {
using http::Fields;
using nuski::core::Url;
uint16_t port(const Url &url) {
    uint16_t value{};
    if (url.port)
        return number(*url.port, value) ? value : 0;
    return lower(url.scheme) == "https" ? 443 : 80;
}
bool valid(const Url &u) {
    auto scheme = lower(u.scheme);
    return (scheme == "http" || scheme == "https") && !u.host.empty() && !u.userinfo && port(u);
}
bool sameOrigin(const Url &a, const Url &b) {
    return lower(a.scheme) == lower(b.scheme) && lower(a.host) == lower(b.host) && port(a) == port(b);
}
std::string filename(std::string_view header) {
    auto i = header.find(';');
    if (i == header.npos)
        return {};
    auto fields = http::parameters(header.substr(i + 1), ';');
    auto name = fields["filename"];
    std::string_view ext = fields["filename*"];
    auto lang = ext.find('\''), start = lang == ext.npos ? ext.npos : ext.find('\'', lang + 1);
    if (start != ext.npos && lower(ext.substr(0, lang)) == "utf-8") {
        if (auto decoded = Url::percentDecode(ext.substr(start + 1)))
            name = *decoded;
    }
    name.erase(0, name.find_last_of("/\\") + 1);
    if (!clean(name) || name == "." || name == "..")
        return {};
    return name;
}
std::optional<int> retry(const std::string &text) {
    uint64_t seconds{};
    if (number(text, seconds))
        return static_cast<int>(std::min<uint64_t>(seconds, 60));
    std::tm date{};
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    if (!(in >> std::get_time(&date, "%a, %d %b %Y %H:%M:%S GMT")))
        return {};
#ifdef _WIN32
    auto when = _mkgmtime(&date);
#else
    auto when = timegm(&date);
#endif
    if (when == static_cast<std::time_t>(-1))
        return {};
    return static_cast<int>(std::clamp(std::difftime(when, std::time(nullptr)), 0., 60.));
}
struct Headers {
    size_t remaining = 65536, count = 0;
    Fields fields;
    std::vector<std::string> challenges;
    Result<std::string> line(Reader &reader) {
        auto l = reader.line(remaining);
        if (l)
            remaining -= l.value().size() + 2;
        return l;
    }
    Error parse(Reader &reader, bool trailers = false) {
        for (;;) {
            auto l = line(reader);
            if (!l)
                return l.error();
            std::string_view raw = l.value();
            if (raw.empty())
                return {};
            auto colon = raw.find(':');
            if (++count > 100 || !colon || colon == raw.npos ||
                raw.substr(0, colon).find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTU"
                                                       "VWXYZ0123456789!#$%&'*+-.^_\x60|~") != raw.npos)
                return protocol("Invalid or excessive headers");
            auto key = lower(raw.substr(0, colon));
            auto value = trim(raw.substr(colon + 1));
            for (unsigned char c : raw)
                if ((c < 32 && c != '\t') || c == 127)
                    return protocol("Malformed header");
            if (trailers) {
                if (key == "content-length" || key == "transfer-encoding")
                    return protocol("Invalid trailer");
                continue;
            }
            if (fields.contains(key) &&
                (key == "content-length" || key == "transfer-encoding" || key == "content-range" ||
                 key == "location" || key == "content-encoding"))
                return protocol("Ambiguous response");
            if (key == "www-authenticate")
                challenges.emplace_back(value);
            else
                fields.try_emplace(key, value);
        }
    }
    Result<int> read(Reader &reader) {
        for (int interim = 0; interim <= 8; ++interim) {
            auto lineResult = line(reader);
            if (!lineResult)
                return lineResult.error();
            std::string_view status = lineResult.value();
            int code{};
            if (!(status.starts_with("HTTP/1.1 ") || status.starts_with("HTTP/1.0 ")) ||
                status.size() < 12 || (status.size() > 12 && status[12] != ' ') ||
                status.find_first_of("\r\n\0", 0, 3) != status.npos ||
                !number(status.substr(9, 3), code) || code < 100 || code > 599 || code == 101)
                return protocol("Invalid status");
            fields.clear();
            challenges.clear();
            if (auto e = parse(reader))
                return e;
            if (code >= 200)
                return code;
        }
        return protocol("Too many interim responses");
    }
};
Error chunks(Reader &reader, Headers &headers, std::optional<uint64_t> expected, const Sink &sink) {
    for (;;) {
        auto l = reader.line(8192);
        if (!l)
            return l.error();
        std::string_view size = l.value();
        uint64_t n{};
        auto extension = size.find(';');
        auto digits = size.substr(0, extension);
        if (extension != size.npos)
            digits = digits.substr(0, digits.find_last_not_of(" \t") + 1);
        if (!number(digits, n, 16))
            return protocol("Bad chunk size");
        if (!n) {
            if (expected && *expected)
                return protocol("Short range");
            return headers.parse(reader, true);
        }
        if (expected) {
            if (n > *expected)
                return protocol("Oversized range");
            *expected -= n;
        }
        if (auto e = reader.pump(n, sink))
            return e;
        auto crlf = reader.line(2);
        if (!crlf)
            return crlf.error();
        if (!crlf.value().empty())
            return protocol("Bad chunk delimiter");
    }
}
Error body(Reader &reader, Headers &headers, const HttpRequest &req, HttpResponse &res,
           const Sink &sink, bool probe) {
    auto &fields = headers.fields;
    res.etag = fields["etag"];
    res.lastModified = fields["last-modified"];
    res.filename = filename(fields["content-disposition"]);
    if (res.status == 429 || res.status == 503)
        res.retryAfter = retry(fields["retry-after"]);
    if (res.status == 416) {
        std::string_view range = fields["content-range"];
        if (!range.empty() && (!range.starts_with("bytes */") || !number(range.substr(8), res.size)))
            return protocol("Invalid unsatisfied range");
        return {};
    }
    if (res.status < 200 || res.status >= 300 || res.status == 204 || res.status == 205)
        return {};
    if (res.status == 200 && req.begin.value_or(0))
        return fail(ErrorCode::NotResumable, "Server ignored range");
    if (fields.contains("content-encoding") && lower(fields["content-encoding"]) != "identity")
        return protocol("Encoded representation refused");
    bool chunked = fields.contains("transfer-encoding");
    if (chunked &&
        (lower(fields["transfer-encoding"]) != "chunked" || fields.contains("content-length")))
        return protocol("Ambiguous transfer framing");
    std::optional<uint64_t> length;
    if (fields.contains("content-length")) {
        if (!number(fields["content-length"], length.emplace()))
            return protocol("Invalid length");
        res.size = *length;
    }
    std::optional<uint64_t> expected;
    if (res.status == 206) {
        std::string_view range = fields["content-range"];
        if (!req.begin || !range.starts_with("bytes "))
            return protocol("Unexpected partial response");
        range.remove_prefix(6);
        auto dash = range.find('-'), slash = range.find('/');
        uint64_t start{}, last{}, total{};
        if (dash >= slash || slash == range.npos || !number(range.substr(0, dash), start) ||
            !number(range.substr(dash + 1, slash - dash - 1), last) ||
            !number(range.substr(slash + 1), total) || start != *req.begin || last < start ||
            last >= total || last + 1 != std::min(req.end.value_or(total), total))
            return protocol("Content-Range mismatch");
        expected = last - start + 1;
        if (length && length != expected)
            return protocol("Range length mismatch");
        res.size = total;
        res.resume = ResumeSupport::Supported;
    } else if (req.begin) {
        res.resume = ResumeSupport::Unsupported;
        if (!probe && (*req.begin > 0 || req.end || res.status != 200))
            return fail(ErrorCode::NotResumable, "Server ignored range");
    }
    if (req.head || probe)
        return {};
    if (chunked)
        return chunks(reader, headers, expected, sink);
    if (!expected || length)
        return reader.pump(length, sink);
    if (auto e = reader.pump(expected, sink))
        return e;
    return reader.pump(std::nullopt, [](Bytes) { return protocol("Excess range bytes"); });
}
Result<HttpResponse> run(HttpRequest req, const Sink &sink, Operation op, bool probe) {
    auto url = Url::parse(req.url);
    if (!url || !valid(*url) || req.proxy.ftp() || (req.end && (!req.begin || *req.begin >= *req.end)))
        return fail(ErrorCode::InvalidArgument, "Invalid HTTP request");
    for (const auto *s : {&req.cookie, &req.authorization, &req.referer, &req.userAgent, &req.ifRange,
                          &req.ifModifiedSince, &req.ifNoneMatch, &req.username})
        if (!clean(*s))
            return fail(ErrorCode::InvalidArgument, "Unsafe request header");
    int redirects = 0;
    bool challenged = false;
    std::string auth = req.authorization;
    for (;;) {
        url->fragment.reset();
        std::string target = url->path.empty() ? "/" : url->path;
        if (url->query)
            target += "?" + *url->query;
        if (!clean(target) || target.find(' ') != target.npos)
            return fail(ErrorCode::InvalidArgument, "Invalid HTTP request target");
        auto host = url->host;
        if (host.starts_with('['))
            host = host.substr(1, host.size() - 2);
        auto cfg = req.tls;
        if (!cfg.serverName.empty() && lower(cfg.serverName) != lower(host))
            cfg.pinnedSpkiSha256Hex.clear();
        cfg.serverName = host;
        bool secure = lower(url->scheme) == "https";
        auto stream = ProxyTunnel::open(host, port(*url), req.proxy, op, secure ? &cfg : nullptr);
        if (!stream)
            return stream.error();
        if (secure) {
            stream = TlsByteStream::upgrade(std::move(stream.value()), cfg, op);
            if (!stream)
                return stream.error();
        }
        std::string request =
            (req.head ? "HEAD " : "GET ") + target + " HTTP/1.1\r\nHost: " + url->host;
        if (url->port)
            request += ":" + *url->port;
        request += "\r\nAccept-Encoding: identity\r\nConnection: close\r\n";
        auto header = [&](std::string_view name, const std::string &val) {
            if (!val.empty())
                request += std::string(name) + ": " + val + "\r\n";
        };
        header("User-Agent", req.userAgent);
        header("Referer", req.referer);
        header("Authorization", auth);
        header("Cookie", req.cookie);
        header("If-None-Match", req.ifNoneMatch);
        header("If-Modified-Since", req.ifModifiedSince);
        if (req.begin) {
            header("Range", "bytes=" + std::to_string(*req.begin) + "-" +
                                (req.end ? std::to_string(*req.end - 1) : ""));
            header("If-Range", req.ifRange);
        }
        if (req.log)
            req.log(LogCategory::Command, req.head ? "HEAD [redacted]" : "GET [redacted]");
        if (auto e = sendAll(*stream.value(), request + "\r\n", op))
            return e;
        auto reply = http::readResponse(*stream.value(), req, sink, op, probe);
        if (!reply)
            return reply.error();
        auto &response = reply.value().response;
        int status = response.status;
        if (status == 401 && !challenged && !req.username.empty()) {
            challenged = true;
            auth = http::authenticate(req, reply.value().challenge, target);
            if (!auth.empty())
                continue;
        }
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            auto location = Url::parse(reply.value().location);
            if (++redirects > 10 || !location || reply.value().location.empty())
                return protocol("Invalid or excessive redirect");
            auto next = url->resolve(*location);
            if (!valid(next) || (lower(url->scheme) == "https" && lower(next.scheme) != "https"))
                return protocol("Unsafe redirect");
            if (!sameOrigin(*url, next)) {
                req.authorization.clear();
                req.cookie.clear();
                req.username.clear();
                req.password.clear();
                req.tls.pinnedSpkiSha256Hex.clear();
            }
            auth = req.authorization;
            challenged = false;
            url = std::move(next);
            continue;
        }
        response.url = url->toString();
        return std::move(response);
    }
}
} // namespace
Result<http::Reply> http::readResponse(Transport &stream, const HttpRequest &req, const Sink &sink,
                                       Operation op, bool probe) {
    Reader reader(stream, op);
    Headers headers;
    auto code = headers.read(reader);
    if (!code)
        return code.error();
    Reply reply;
    reply.response.status = code.value();
    reply.response.contentType = headers.fields["content-type"];
    if (req.log)
        req.log(LogCategory::Server, "HTTP " + std::to_string(code.value()));
    Sink measured;
    if (sink && req.latency) {
        measured = [&, next = std::chrono::steady_clock::time_point{}](Bytes bytes) mutable {
            const auto now = std::chrono::steady_clock::now();
            if (now >= next) {
                if (auto us = stream.rttUs(); us && *us) req.latency(std::max(1u, *us / 1000));
                next = now + std::chrono::milliseconds(250);
            }
            return sink(bytes);
        };
    }
    if (auto e = body(reader, headers, req, reply.response, measured ? measured : sink, probe))
        return e;
    reply.challenge = http::strongest(headers.challenges);
    reply.location = std::move(headers.fields["location"]);
    return reply;
}
Result<HttpResponse> HttpClient::fetch(HttpRequest r, const Sink &sink, Operation op) {
    return run(std::move(r), sink, op, false);
}
Result<HttpResponse> HttpClient::probe(HttpRequest r, Operation op) {
    r.begin = 0;
    r.end = 1;
    r.head = false;
    return run(std::move(r), {}, op, true);
}
Result<HttpResponse> HttpClient::head(HttpRequest r, Operation op) {
    r.head = true;
    r.begin.reset();
    r.end.reset();
    return run(std::move(r), {}, op, false);
}
} // namespace fractureget::net
