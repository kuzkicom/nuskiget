// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
// Phase 0 Spike S3: Probe cross-OS TCP RTT ioctl (TCP_INFO / TCP_CONNECTION_INFO / SIO_TCP_INFO).

#include <cstdint>
#include <cstring>
#include <iostream>
#include <optional>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

#ifdef _WIN32
using Sock = SOCKET;
constexpr Sock kInvalidSock = INVALID_SOCKET;
void closeSock(Sock s) { closesocket(s); }
#else
using Sock = int;
constexpr Sock kInvalidSock = -1;
void closeSock(Sock s) { ::close(s); }
#endif

std::optional<std::uint32_t> queryRttUs(Sock s) {
#if defined(__linux__)
    tcp_info info{};
    socklen_t len = sizeof(info);
    if (::getsockopt(s, IPPROTO_TCP, TCP_INFO, &info, &len) == 0 && len >= sizeof(info)) {
        return info.tcpi_rtt;
    }
#elif defined(__APPLE__)
    tcp_connection_info info{};
    socklen_t len = sizeof(info);
    if (::getsockopt(s, IPPROTO_TCP, TCP_CONNECTION_INFO, &info, &len) == 0 && len >= sizeof(info)) {
        return info.tcpi_srtt * 1000u; // macOS reports ms
    }
#elif defined(_WIN32)
    DWORD version = 0;
    TCP_INFO_v0 info{};
    DWORD bytes = 0;
    if (WSAIoctl(s, SIO_TCP_INFO, &version, sizeof(version), &info, sizeof(info), &bytes, nullptr,
                 nullptr) == 0) {
        return info.RttUs;
    }
#endif
    return std::nullopt;
}

} // namespace

int main() {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;
#endif
    Sock srv = ::socket(AF_INET, SOCK_STREAM, 0);
    if (srv == kInvalidSock) return 1;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return 1;
    if (::listen(srv, 1) != 0) return 1;
#ifdef _WIN32
    int alen = sizeof(addr);
#else
    socklen_t alen = sizeof(addr);
#endif
    ::getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &alen);

    Sock cli = ::socket(AF_INET, SOCK_STREAM, 0);
    if (cli == kInvalidSock) return 1;
    if (::connect(cli, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return 1;
    Sock acc = ::accept(srv, nullptr, nullptr);
    const char ping[4] = {'p', 'i', 'n', 'g'};
    (void)::send(cli, ping, 4, 0);
    char buf[4]{};
    (void)::recv(acc, buf, 4, 0);
    (void)::send(acc, buf, 4, 0);
    (void)::recv(cli, buf, 4, 0);

    const auto rtt = queryRttUs(cli);
    if (rtt.has_value()) {
        std::cout << "[S3] RTT ioctl available: rtt_us=" << *rtt << "\n";
    } else {
        std::cout << "[S3] RTT ioctl unavailable on this kernel/OS\n";
    }

    closeSock(acc);
    closeSock(cli);
    closeSock(srv);
#ifdef _WIN32
    WSACleanup();
#endif
    return rtt.has_value() ? 0 : 1;
}
