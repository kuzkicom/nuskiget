// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "dns_resolver.h"
#include "internal.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/eventfd.h>
#endif
namespace fractureget::net {
bool initSockets() { return true; }
namespace {
bool configure(int fd) {
    return fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
}
IoStep progress(ssize_t n, WaitInterest w) {
    if (n >= 0)
        return done(static_cast<size_t>(n), n == 0);
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return blocked(w);
    return failed(fail(ErrorCode::IoError, "TCP I/O failed", errno));
}
} // namespace
Result<std::unique_ptr<SocketStream>> SocketStream::start(const sockaddr *a, int len) {
    if (!a || len < static_cast<int>(sizeof(sockaddr)) ||
        !((a->sa_family == AF_INET && len == static_cast<int>(sizeof(sockaddr_in))) ||
          (a->sa_family == AF_INET6 && len == static_cast<int>(sizeof(sockaddr_in6)))))
        return fail(ErrorCode::InvalidArgument, "Invalid TCP address");
    auto s = std::unique_ptr<SocketStream>(new SocketStream);
    auto error = []() { return fail(ErrorCode::ConnectFailed, "Cannot open TCP connection", errno); };
    int fd = socket(a->sa_family, SOCK_STREAM, 0);
    s->fd_ = fd;
    if (fd < 0 || !configure(fd))
        return error();
#ifdef __linux__
    s->wake_ = s->signal_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (s->wake_ < 0)
        return error();
#else
    int yes = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes)) < 0)
        return error();
    int p[2];
    if (pipe(p))
        return error();
    s->wake_ = p[0];
    s->signal_ = p[1];
    if (!configure(p[0]) || !configure(p[1]))
        return error();
#endif
    if (::connect(fd, a, len) < 0 && errno != EINPROGRESS && errno != EINTR)
        return error();
    return s;
}
IoStep SocketStream::read(Buffer b) {
    if (cancelled_.isCancelled())
        return failed(fail(ErrorCode::Cancelled, "Cancelled"));
    return b.empty() ? done() : progress(recv(fd_, b.data(), b.size(), 0), WaitInterest::Read);
}
IoStep SocketStream::write(Bytes b) {
    if (cancelled_.isCancelled())
        return failed(fail(ErrorCode::Cancelled, "Cancelled"));
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    return b.empty() ? done() : progress(send(fd_, b.data(), b.size(), flags), WaitInterest::Write);
}
IoStep SocketStream::shutdownWrite() {
    return shutdown(fd_, SHUT_WR) == 0 ? done()
                                       : failed(fail(ErrorCode::IoError, "Shutdown failed", errno));
}
void SocketStream::cancel() noexcept {
    std::lock_guard lock(lifetime_);
    cancelled_.cancel();
    if (fd_ >= 0) {
        uint64_t one = 1;
        auto n = ::write(signal_, &one, sizeof(one));
        (void)n;
        shutdown(fd_, SHUT_RDWR);
    }
}
void SocketStream::close() noexcept {
    std::lock_guard lock(lifetime_);
    if (fd_ >= 0)
        ::close(fd_);
    if (wake_ >= 0)
        ::close(wake_);
    if (signal_ >= 0 && signal_ != wake_)
        ::close(signal_);
    fd_ = wake_ = signal_ = -1;
}
std::string SocketStream::peerIp() const {
    sockaddr_storage ss{};
    socklen_t len = sizeof(ss);
    if (getpeername(fd_, reinterpret_cast<sockaddr *>(&ss), &len))
        return {};
    char ip[INET6_ADDRSTRLEN]{};
    const void *address = ss.ss_family == AF_INET
                              ? static_cast<void *>(&reinterpret_cast<sockaddr_in *>(&ss)->sin_addr)
                              : static_cast<void *>(&reinterpret_cast<sockaddr_in6 *>(&ss)->sin6_addr);
    return inet_ntop(ss.ss_family, address, ip, sizeof(ip)) ? ip : "";
}
std::optional<uint32_t> SocketStream::rttUs() const {
#ifdef __APPLE__
    tcp_connection_info t{};
    socklen_t n = sizeof(t);
    if (!getsockopt(fd_, IPPROTO_TCP, TCP_CONNECTION_INFO, &t, &n))
        return t.tcpi_srtt * 1000u;
#else
    tcp_info t{};
    socklen_t n = sizeof(t);
    if (!getsockopt(fd_, IPPROTO_TCP, TCP_INFO, &t, &n))
        return t.tcpi_rtt;
#endif
    return {};
}
Result<size_t> SocketWaiter::waitAny(std::span<SocketStream *> ss, WaitInterest w, Operation op, bool) {
    if (ss.empty())
        return fail(ErrorCode::InvalidArgument, "No sockets");
    std::vector<pollfd> set;
    short mask = 0;
    if (hasWait(w, WaitInterest::Read))
        mask |= POLLIN;
    if (hasWait(w, WaitInterest::Write))
        mask |= POLLOUT;
    for (auto s : ss) {
        if (!s || s->fd_ < 0)
            return fail(ErrorCode::IoError, "Closed socket");
        set.push_back({static_cast<int>(s->fd_), mask, 0});
        set.push_back({static_cast<int>(s->wake_), POLLIN, 0});
    }
    for (;;) {
        if (auto e = op.check())
            return e;
        int ms = op.deadline.remainingMs();
        if (op.cancel && (ms < 0 || ms > 15))
            ms = 15;
        int rc = poll(set.data(), set.size(), ms);
        if (rc < 0 && errno != EINTR)
            return fail(ErrorCode::IoError, "poll failed", errno);
        if (rc > 0)
            for (size_t i = 0; i < ss.size(); ++i) {
                if (set[i * 2 + 1].revents || ss[i]->cancelled_.isCancelled())
                    return fail(ErrorCode::Cancelled, "Cancelled");
                if (set[i * 2].revents)
                    return i;
            }
    }
}
} // namespace fractureget::net
