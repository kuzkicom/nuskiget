// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "proxy_tunnel.h"
#include "tls_stream.h"
#include "dns_resolver.h"
#include "internal.h"
namespace fractureget::net {
namespace {
Error refused() { return fail(ErrorCode::ProxyFailed, "Invalid proxy reply or tunnel refused"); }
std::string authority(std::string_view host, uint16_t port) {
    std::string h(host);
    if (host.find(':') != host.npos)
        h = "[" + h + "]";
    return h + ":" + std::to_string(port);
}
// Never consume bytes past the last reply, even when the server pipelines its greeting.
Error exact(Transport &s, Buffer b, Operation op) {
    while (!b.empty()) {
        auto n = receive(s, b, op);
        if (!n)
            return n.error();
        if (!n.value())
            return refused();
        b = b.subspan(n.value());
    }
    return {};
}
Error http(Transport &s, std::string target, const Proxy &p, Operation op) {
    std::string req = "CONNECT " + target + " HTTP/1.1\r\nHost: " + target + "\r\n";
    if (p.profile.noCache)
        req += "Pragma: no-cache\r\n";
    if (p.profile.authenticate)
        req += "Proxy-Authorization: " + basic(p.profile.username, p.password) + "\r\n";
    if (auto e = sendAll(s, req + "\r\n", op))
        return e;
    Reader reader(s, op);
    size_t left = 65536;
    for (int i = 0; i <= 101; ++i) {
        auto line = reader.line(left, true);
        if (!line)
            return line.error();
        auto &l = line.value();
        left -= l.size() + 2;
        if (!i) {
            if (!(l.starts_with("HTTP/1.1 200") || l.starts_with("HTTP/1.0 200")) ||
                (l.size() > 12 && l[12] != ' '))
                return refused();
        } else if (l.empty())
            return {};
    }
    return refused();
}
Error socks(Transport &s, const std::string &host, uint16_t port, const Proxy &p, Operation op) {
    const auto &user = p.profile.username;
    auto auth = p.profile.authenticate;
    if (host.size() > 255 || user.size() > 255 || user.find('\0') != user.npos)
        return refused();
    std::array<uint8_t, 258> reply{};
    auto get = [&](size_t n) { return exact(s, Buffer(reply).first(n), op); };
    auto hi = static_cast<uint8_t>(port >> 8), lo = static_cast<uint8_t>(port);
    if (p.profile.type == ProxyType::Socks4a) {
        std::vector<uint8_t> req{4, 1, hi, lo, 0, 0, 0, 1};
        if (auth)
            req.insert(req.end(), user.begin(), user.end());
        req.push_back(0);
        req.insert(req.end(), host.begin(), host.end());
        req.push_back(0);
        if (auto e = sendAll(s, req, op))
            return e;
        if (auto e = get(8))
            return e;
        return reply[0] == 0 && reply[1] == 90 ? Error{} : refused();
    }
    uint8_t method = auth ? 2 : 0;
    if (auto e = sendAll(s, std::array<uint8_t, 3>{5, 1, method}, op))
        return e;
    if (auto e = get(2))
        return e;
    if (reply[0] != 5 || reply[1] != method)
        return refused();
    if (auth) {
        if (user.empty() || p.password.empty() || p.password.size() > 255)
            return refused();
        std::string data(1, '\1');
        data += static_cast<char>(user.size());
        data += user;
        data += static_cast<char>(p.password.size());
        data += p.password;
        if (auto e = sendAll(s, data, op))
            return e;
        if (auto e = get(2))
            return e;
        if (reply[0] != 1 || reply[1])
            return refused();
    }
    std::string req("\5\1\0\3", 4);
    req += static_cast<char>(host.size());
    req += host;
    req += static_cast<char>(hi);
    req += static_cast<char>(lo);
    if (auto e = sendAll(s, req, op))
        return e;
    if (auto e = get(4))
        return e;
    if (reply[0] != 5 || reply[1] || reply[2])
        return refused();
    switch (reply[3]) {
    case 1:
        return get(6);
    case 4:
        return get(18);
    case 3:
        if (auto e = get(1))
            return e;
        return reply[0] ? get(reply[0] + 2) : refused();
    default:
        return refused();
    }
}
} // namespace
Result<Stream> ProxyTunnel::open(std::string host, uint16_t port, const Proxy &p, Operation op,
                                 const TlsConfig *plannedTls) {
    if (!port || host.empty() || !clean(host) || host.find_first_of(" /@?#") != host.npos)
        return fail(ErrorCode::InvalidArgument, "Invalid target");
    auto type = p.profile.type;
    const bool direct = type == ProxyType::Direct;
    const auto &endpoint = direct ? host : p.profile.host;
    const auto service = direct ? port : p.profile.port;
#ifdef __APPLE__
    auto s = plannedTls ? openNetworkStream(endpoint, service, *plannedTls, op)
                        : DnsResolver::connect(endpoint, service, op);
#else
    (void)plannedTls;
    auto s = DnsResolver::connect(endpoint, service, op);
#endif
    if (!s || direct || p.ftp())
        return s;
    auto e = type == ProxyType::Http ? http(*s.value(), authority(host, port), p, op)
                                     : socks(*s.value(), host, port, p, op);
    if (e)
        return e;
    return s;
}
std::string ProxyTunnel::ftpCommand(ProxyType t, std::string_view host, uint16_t port,
                                    std::string_view user) {
    std::string h = port == 21 ? std::string(host) : authority(host, port);
    if (t == ProxyType::FtpOpenHost)
        return "OPEN " + h;
    if (t == ProxyType::FtpSiteHost)
        return "SITE " + h;
    return "USER " + std::string(user) + (t == ProxyType::FtpUserAtHost ? "@" + h : "");
}
} // namespace fractureget::net
