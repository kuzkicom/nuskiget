// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "dns_resolver.h"
#include "internal.h"
#include <condition_variable>
#include <cstring>
#include <deque>
#include <future>
#include <thread>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#endif

namespace fractureget::net {
using namespace std::chrono_literals;
namespace {
// Jobs own their inputs and results. A blocked OS lookup can outlive the request.
struct Queue {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::function<void()>> jobs;
    bool stopping{};
    size_t finished{};
    void work() {
        for (;;) {
            std::unique_lock guard(mutex);
            cv.wait(guard, [&] { return stopping || !jobs.empty(); });
            if (stopping)
                return;
            auto job = std::move(jobs.front());
            jobs.pop_front();
            guard.unlock();
            job();
        }
    }
};
struct Pool {
    std::shared_ptr<Queue> q = std::make_shared<Queue>();
    std::vector<std::thread> workers;

    Pool() {
        workers.reserve(4);
        for (int i = 0; i < 4; ++i) {
            try {
                workers.emplace_back([queue = q] {
                    queue->work();
                    std::lock_guard guard(queue->mutex);
                    ++queue->finished;
                    queue->cv.notify_all();
                });
            } catch (const std::system_error &) {
                // Retain any live workers if the OS refuses further threads.
                break;
            }
        }
    }
    ~Pool() {
        std::unique_lock guard(q->mutex);
        q->stopping = true;
        q->cv.notify_all();
        // Join on normal shutdown. A stuck system resolver must not hold up exit.
        bool drained = q->cv.wait_for(guard, 50ms, [&] { return q->finished == workers.size(); });
        guard.unlock();
        for (auto &worker : workers) {
            if (drained)
                worker.join();
            else
                worker.detach();
        }
    }
};
struct Address {
    sockaddr_storage addr{};
    int len{};
};
using Addresses = std::deque<Address>;
Addresses lookup(const std::string &host, uint16_t port) {
    addrinfo hints{}, *list = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_NUMERICSERV;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list))
        return {};
    Addresses v4, v6, ordered;
    for (auto p = list; p; p = p->ai_next) {
        if ((p->ai_family != AF_INET && p->ai_family != AF_INET6) || !p->ai_addr ||
            p->ai_addrlen > sizeof(sockaddr_storage))
            continue;
        auto &family = p->ai_family == AF_INET6 ? v6 : v4;
        if (family.size() >= 16)
            continue;
        auto &a = family.emplace_back();
        a.len = static_cast<int>(p->ai_addrlen);
        std::memcpy(&a.addr, p->ai_addr, p->ai_addrlen);
    }
    if (list)
        freeaddrinfo(list);
    while (!v6.empty() || !v4.empty()) {
        for (auto *family : {&v6, &v4})
            if (!family->empty()) {
                ordered.push_back(family->front());
                family->pop_front();
            }
    }
    return ordered;
}
} // namespace
bool submitBackground(std::function<void()> task) {
    static Pool pool;
    auto q = pool.q;
    std::lock_guard lock(q->mutex);
    if (!task || pool.workers.empty() || q->stopping || q->jobs.size() >= 256)
        return false;
    q->jobs.push_back(std::move(task));
    q->cv.notify_one();
    return true;
}
Result<Stream> DnsResolver::connect(std::string host, uint16_t port, Operation op) {
    if (auto e = op.check())
        return e;
    if (host.empty() || !clean(host) || !port)
        return fail(ErrorCode::InvalidArgument, "Invalid endpoint");
    if (!initSockets())
        return fail(ErrorCode::ConnectFailed, "Socket initialization failed");
    auto task =
        std::make_shared<std::packaged_task<Addresses()>>([host, port] { return lookup(host, port); });
    auto future = task->get_future();
    std::weak_ptr weak = task;
    if (!submitBackground([weak] {
            if (auto t = weak.lock())
                (*t)();
        }))
        return fail(ErrorCode::DnsFailed, "Resolver queue full");
    while (future.wait_for(5ms) != std::future_status::ready)
        if (auto e = op.check())
            return e;
    auto pending = future.get();
    if (pending.empty())
        return fail(ErrorCode::DnsFailed, "No TCP addresses");
    Error last = fail(ErrorCode::ConnectFailed, "Connection failed");
    std::vector<std::unique_ptr<SocketStream>> active;
    Deadline next{};
    while (!active.empty() || !pending.empty()) {
        if (auto e = op.check())
            return e;
        if (!pending.empty() && (active.empty() || next.expired())) {
            auto a = pending.front();
            pending.pop_front();
            auto s = SocketStream::start(reinterpret_cast<sockaddr *>(&a.addr), a.len);
            if (!s) {
                last = s.error();
                next = Deadline::afterMs(0);
                continue;
            }
            active.push_back(std::move(s.value()));
            next = Deadline::afterMs(250);
        }
        Operation until = op;
        if (!pending.empty())
            until.deadline.expiresAt = std::min(next.expiresAt, op.deadline.expiresAt);
        std::vector<SocketStream *> sockets;
        for (auto &s : active)
            sockets.push_back(s.get());
        auto ready = SocketWaiter::waitAny(sockets, WaitInterest::Write, until, true);
        if (!ready) {
            if (ready.error().code == ErrorCode::TimedOut)
                continue;
            return ready.error();
        }
        auto i = ready.value();
        int error = 0;
#ifdef _WIN32
        int len = sizeof(error);
        bool connected = getsockopt(active[i]->nativeHandle(), SOL_SOCKET, SO_ERROR,
                                    reinterpret_cast<char *>(&error), &len) == 0;
#else
        socklen_t len = sizeof(error);
        bool connected = getsockopt(static_cast<int>(active[i]->nativeHandle()), SOL_SOCKET, SO_ERROR,
                                    &error, &len) == 0;
#endif
        if (connected && !error && !active[i]->peerIp().empty())
            return Stream(std::move(active[i]));
        last = fail(ErrorCode::ConnectFailed, "TCP connection failed", error);
        active.erase(active.begin() + i);
        next = Deadline::afterMs(0);
    }
    return last;
}
} // namespace fractureget::net
