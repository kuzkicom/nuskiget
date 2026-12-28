// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "disk_executor.h"
#include <nuski/core/crypto.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <list>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace fractureget {
class DiskExecutor::File {
    friend class DiskExecutor;
    struct Lease {
        std::uint64_t written;
        bool revoked = false;
    };
    std::map<std::uint64_t, Lease> leases;
    // Protected by Pool::mutex. The front remains in place during execution.
    std::deque<std::packaged_task<void()>> tasks;
    std::unique_ptr<FileSink> sink;
    std::weak_ptr<int> owner;
};

struct DiskExecutor::Pool {
    using Task = std::packaged_task<void()>;
    std::shared_ptr<int> identity = std::make_shared<int>(0);
    std::mutex mutex;
    std::condition_variable wake;
    std::list<Handle> ready;
    bool stopping = false;
    std::array<std::thread, 4> threads;

    Pool() {
        try {
            for (auto& thread : threads)
                thread = std::thread([this] { run(); });
        } catch (...) {
            stop();
            throw;
        }
    }
    ~Pool() { stop(); }
    void stop() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_all();
        for (auto& t : threads)
            if (t.joinable()) t.join();
    }
    template <class Fn> auto enqueue(Handle file, Fn fn) {
        if (!file || file->owner.lock() != identity)
            throw std::invalid_argument("Foreign disk handle");
        std::packaged_task<std::invoke_result_t<Fn, File&>(File&)> job(std::move(fn));
        auto result = job.get_future();
        Task task([job = std::move(job), ptr = file.get()]() mutable { job(*ptr); });
        {
            std::lock_guard lock(mutex);
            if (stopping) throw std::logic_error("Disk executor stopped");
            file->tasks.push_back(std::move(task));
            if (file->tasks.size() > 1) return result;
            try {
                ready.push_back(file);
            } catch (...) {
                file->tasks.pop_back();
                throw;
            }
        }
        wake.notify_one();
        return result;
    }
    void run() {
        std::list<Handle> running;
        for (;;) {
            std::unique_lock lock(mutex);
            wake.wait(lock, [this] { return stopping || !ready.empty(); });
            if (ready.empty()) return;
            running.splice(running.end(), ready, ready.begin());
            auto& tasks = running.front()->tasks;
            auto task = std::move(tasks.front());
            lock.unlock();
            task();
            lock.lock();
            tasks.pop_front();
            // One ticket per turn, without allocating on the worker.
            if (!tasks.empty()) ready.splice(ready.end(), running);
            lock.unlock();
            running.clear();
        }
    }
};
DiskExecutor::DiskExecutor() : pool_(std::make_unique<Pool>()) {}
DiskExecutor::~DiskExecutor() = default;
DiskExecutor::Handle DiskExecutor::attach(std::unique_ptr<FileSink> sink) {
    if (!sink) throw std::invalid_argument("Missing file");
    auto file = std::make_shared<File>();
    file->sink = std::move(sink);
    file->owner = pool_->identity;
    return file;
}
std::future<std::uint64_t> DiskExecutor::submit(Handle f, WriteTicket t) {
    return pool_->enqueue(f, [t = std::move(t)](File& file) {
        auto& lease = file.leases.try_emplace(t.epoch, File::Lease{t.offset}).first->second;
        if (lease.revoked || lease.written != t.offset)
            throw std::logic_error("Revoked or noncontiguous write");
        std::string_view bytes = t.bytes;
        while (!bytes.empty()) {
            auto n = file.sink->writeSome(lease.written, bytes);
            lease.written += n;
            bytes.remove_prefix(n);
        }
        return lease.written;
    });
}
std::future<Revoked> DiskExecutor::submit(Handle f, RevokeBarrier b) {
    return pool_->enqueue(f, [b](File& file) {
        auto& lease = file.leases.try_emplace(b.epoch, File::Lease{b.begin}).first->second;
        lease.revoked = true;
        return Revoked{b.epoch, lease.written};
    });
}
std::future<std::uint64_t> DiskExecutor::submit(Handle f, CheckpointSync c) {
    return pool_->enqueue(f,
                          [c = std::move(c)](File& file) { return c.meta.checkpoint(*file.sink); });
}
std::future<bool> DiskExecutor::submit(Handle f, RollbackRead r) {
    return pool_->enqueue(f, [r = std::move(r)](File& file) {
        std::string buf(r.expected.size(), '\0');
        return file.sink->read(r.offset, buf) == buf.size() &&
               std::memcmp(buf.data(), r.expected.data(), buf.size()) == 0;
    });
}
std::future<std::string> DiskExecutor::sha256(Handle f, std::string expected) {
    return pool_->enqueue(f, [expected = std::move(expected)](File& file) mutable {
        nuski::core::Sha256 hash;
        std::array<char, 65536> buf;
        auto length = file.sink->size();
        for (std::uint64_t pos = 0; pos < length;) {
            auto n = static_cast<size_t>(std::min<std::uint64_t>(buf.size(), length - pos));
            if (file.sink->read(pos, std::span(buf).first(n)) != n)
                throw std::runtime_error("Short hash read");
            hash.update(std::string_view(buf.data(), n));
            pos += n;
        }
        auto hex = hash.finalHex();
        for (auto& c : expected)
            if (c >= 'A' && c <= 'F') c = static_cast<char>(c + 32);
        if (!expected.empty() && hex != expected) throw std::runtime_error("SHA-256 mismatch");
        return hex;
    });
}
} // namespace fractureget
