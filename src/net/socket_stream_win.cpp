// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "dns_resolver.h"
#include "internal.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <climits>
namespace fractureget::net {
bool initSockets() {
    static const bool ready = []() {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ready;
}
namespace {
WSAEVENT eventHandle(intptr_t h) { return reinterpret_cast<WSAEVENT>(h); }
IoStep progress(int n, WaitInterest w) {
    if (n >= 0)
        return done(static_cast<size_t>(n), n == 0);
    int code = WSAGetLastError();
    return code == WSAEWOULDBLOCK ? blocked(w)
                                  : failed(fail(ErrorCode::IoError, "TCP I/O failed", code));
}
} // namespace
Result<std::unique_ptr<SocketStream>> SocketStream::start(const sockaddr *a, int length) {
    if (!a || length < static_cast<int>(sizeof(sockaddr)) ||
        !((a->sa_family == AF_INET && length == static_cast<int>(sizeof(sockaddr_in))) ||
          (a->sa_family == AF_INET6 && length == static_cast<int>(sizeof(sockaddr_in6)))))
        return fail(ErrorCode::InvalidArgument, "Invalid TCP address");
    if (!initSockets())
        return fail(ErrorCode::ConnectFailed, "Socket initialization failed");
    auto s = std::unique_ptr<SocketStream>(new SocketStream);
    s->fd_ = static_cast<intptr_t>(socket(a->sa_family, SOCK_STREAM, IPPROTO_TCP));
    s->wake_ = reinterpret_cast<intptr_t>(WSACreateEvent());
    s->signal_ = reinterpret_cast<intptr_t>(WSACreateEvent());
    if (s->fd_ == -1 || !s->wake_ || !s->signal_ ||
        WSAEventSelect(s->fd_, eventHandle(s->signal_), FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE) ||
        (::connect(s->fd_, a, length) && WSAGetLastError() != WSAEWOULDBLOCK))
        return fail(ErrorCode::ConnectFailed, "Cannot connect", WSAGetLastError());
    return s;
}
IoStep SocketStream::read(Buffer b) {
    if (cancelled_.isCancelled())
        return failed(fail(ErrorCode::Cancelled, "Cancelled"));
    return b.empty() ? done()
                     : progress(recv(fd_, reinterpret_cast<char *>(b.data()),
                                     static_cast<int>(std::min<size_t>(b.size(), INT_MAX)), 0),
                                WaitInterest::Read);
}
IoStep SocketStream::write(Bytes b) {
    if (cancelled_.isCancelled())
        return failed(fail(ErrorCode::Cancelled, "Cancelled"));
    return b.empty() ? done()
                     : progress(send(fd_, reinterpret_cast<const char *>(b.data()),
                                     static_cast<int>(std::min<size_t>(b.size(), INT_MAX)), 0),
                                WaitInterest::Write);
}
IoStep SocketStream::shutdownWrite() {
    return shutdown(fd_, SD_SEND) == 0
               ? done()
               : failed(fail(ErrorCode::IoError, "Shutdown failed", WSAGetLastError()));
}
void SocketStream::cancel() noexcept {
    std::lock_guard lock(lifetime_);
    cancelled_.cancel();
    if (fd_ != -1) {
        WSASetEvent(eventHandle(wake_));
        shutdown(fd_, SD_BOTH);
    }
}
void SocketStream::close() noexcept {
    std::lock_guard lock(lifetime_);
    if (fd_ != -1)
        closesocket(fd_);
    for (auto h : {wake_, signal_})
        if (h != -1 && h)
            WSACloseEvent(eventHandle(h));
    fd_ = wake_ = signal_ = -1;
}
std::string SocketStream::peerIp() const {
    sockaddr_storage a{};
    int len = sizeof(a);
    char ip[NI_MAXHOST]{};
    auto sa = reinterpret_cast<sockaddr *>(&a);
    if (getpeername(fd_, sa, &len) || getnameinfo(sa, len, ip, sizeof(ip), nullptr, 0, NI_NUMERICHOST))
        return {};
    return ip;
}
std::optional<uint32_t> SocketStream::rttUs() const {
    DWORD version = 0, n = 0;
    TCP_INFO_v0 t{};
    if (!WSAIoctl(fd_, SIO_TCP_INFO, &version, sizeof(version), &t, sizeof(t), &n, nullptr, nullptr))
        return t.RttUs;
    return {};
}
Result<size_t> SocketWaiter::waitAny(std::span<SocketStream *> ss, WaitInterest w, Operation op,
                                     bool connecting) {
    if (ss.empty() || ss.size() > WSA_MAXIMUM_WAIT_EVENTS / 2)
        return fail(ErrorCode::InvalidArgument, "Invalid socket count");
    std::vector<WSAEVENT> events;
    for (auto s : ss) {
        if (!s || s->fd_ == -1)
            return fail(ErrorCode::IoError, "Closed socket");
        events.push_back(eventHandle(s->wake_));
        events.push_back(eventHandle(s->signal_));
    }
    long mask = FD_CLOSE;
    if (connecting)
        mask |= FD_CONNECT;
    if (hasWait(w, WaitInterest::Read))
        mask |= FD_READ;
    if (hasWait(w, WaitInterest::Write))
        mask |= FD_WRITE;
    for (;;) {
        if (auto e = op.check())
            return e;
        DWORD ms = static_cast<DWORD>(op.deadline.remainingMs());
        if (op.cancel)
            ms = std::min<DWORD>(15, ms);
        DWORD r = WSAWaitForMultipleEvents(static_cast<DWORD>(events.size()), events.data(), FALSE, ms,
                                           FALSE);
        if (r == WSA_WAIT_TIMEOUT)
            continue;
        if (r == WSA_WAIT_FAILED)
            return fail(ErrorCode::IoError, "Socket wait failed", WSAGetLastError());
        size_t i = (r - WSA_WAIT_EVENT_0) / 2;
        if ((r - WSA_WAIT_EVENT_0) % 2 == 0 || ss[i]->cancelled_.isCancelled())
            return fail(ErrorCode::Cancelled, "Cancelled");
        WSANETWORKEVENTS net{};
        if (WSAEnumNetworkEvents(ss[i]->fd_, events[2 * i + 1], &net))
            return fail(ErrorCode::IoError, "Event read failed", WSAGetLastError());
        if (net.lNetworkEvents & mask)
            return i;
    }
}
} // namespace fractureget::net
