// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "sidecar_meta.h"
#include <future>
#include <memory>

namespace fractureget {
struct WriteTicket {
    std::uint64_t epoch, offset;
    std::string bytes;
};
struct RevokeBarrier {
    std::uint64_t epoch, begin;
};
struct Revoked {
    std::uint64_t epoch, written;
};
struct CheckpointSync {
    SidecarMeta meta;
};
struct RollbackRead {
    std::uint64_t offset;
    std::string expected;
};

// Use one handle per staging file. Epochs identify individual leases and
// must never be reused on a handle. All completions (including errors) are
// delivered through futures. Destruction drains outstanding work.
class DiskExecutor {
  public:
    class File;
    using Handle = std::shared_ptr<File>;
    DiskExecutor();
    ~DiskExecutor();
    Handle attach(std::unique_ptr<FileSink> sink);
    std::future<std::uint64_t> submit(Handle file, WriteTicket ticket);
    std::future<Revoked> submit(Handle file, RevokeBarrier barrier);
    std::future<std::uint64_t> submit(Handle file, CheckpointSync sync);
    std::future<bool> submit(Handle file, RollbackRead read);
    std::future<std::string> sha256(Handle file, std::string expectedHex = {});

  private:
    struct Pool;
    std::unique_ptr<Pool> pool_;
};
} // namespace fractureget
