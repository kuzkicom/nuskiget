// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "file_sink.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace fractureget {
namespace fs = std::filesystem;
namespace {
static_assert(sizeof(off_t) >= 8);
[[noreturn]] void fail(const char* operation, int code = errno) {
    throw std::system_error(code, std::generic_category(), operation);
}

off_t position(std::uint64_t offset, size_t count = 0) {
    if (offset > INT64_MAX || count > INT64_MAX - offset) fail("file range", EOVERFLOW);
    return static_cast<off_t>(offset);
}
void syncParent(const fs::path& file) {
    if (!nuski::core::fsyncDir(file.parent_path())) fail("sync directory", EIO);
}
} // namespace

FileSink::FileSink(fs::path path, Open mode) : path_(fs::absolute(path)) {
    if (path_.native().find('\0') != std::string::npos) fail("invalid file path", EINVAL);
    auto leaf = path_.filename();
    path_ = fs::canonical(path_.parent_path()) / leaf;
    int dir = ::open(path_.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) fail("open directory");
    int flags = O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
    if (mode != Open::Resume) flags |= O_CREAT;
    if (mode == Open::Create) flags |= O_EXCL;
    handle_ = ::openat(dir, leaf.c_str(), flags, 0600);
    int error = errno;
    ::close(dir);
    if (handle_ < 0) fail("open file", error);
    struct stat info{};
    if (::fstat(handle_, &info) != 0 || !S_ISREG(info.st_mode) || info.st_nlink != 1) {
        ::close(handle_);
        fail("unsafe file", EINVAL);
    }
}

FileSink::~FileSink() { ::close(handle_); }
std::uint64_t FileSink::size() const {
    struct stat info{};
    if (::fstat(handle_, &info)) fail("fstat");
    return static_cast<std::uint64_t>(info.st_size);
}
void FileSink::resize(std::uint64_t length, bool preallocate) {
    auto target = position(length);
    if (preallocate && target > 0) {
#ifdef __APPLE__
        const auto currentSize = position(size());
        if (target > currentSize) {
            fstore_t store{};
            store.fst_flags = F_ALLOCATEALL;
            store.fst_posmode = F_PEOFPOSMODE;
            store.fst_length = target - currentSize;
            if (::fcntl(handle_, F_PREALLOCATE, &store) < 0 && errno != ENOTSUP && errno != EINVAL)
                fail("preallocate");
        }
#else
        if (::fallocate(handle_, 0, 0, target) < 0 && errno != EOPNOTSUPP && errno != ENOSYS &&
            errno != EINVAL)
            fail("fallocate");
#endif
    }
    if (::ftruncate(handle_, target)) fail("ftruncate");
}

size_t FileSink::writeSome(std::uint64_t offset, std::string_view bytes) {
    if (bytes.empty()) return 0;
    auto pos = position(offset, bytes.size());
    ssize_t n;
    do {
        n = ::pwrite(handle_, bytes.data(), std::min<size_t>(bytes.size(), 1 << 30), pos);
    } while (n < 0 && errno == EINTR);
    if (n <= 0) fail("pwrite", n == 0 ? EIO : errno);
    return static_cast<size_t>(n);
}

size_t FileSink::read(std::uint64_t offset, std::span<char> bytes) const {
    auto pos = position(offset, bytes.size());
    size_t done = 0;
    while (done < bytes.size()) {
        auto n = ::pread(handle_, bytes.data() + done,
                         std::min<size_t>(bytes.size() - done, 1 << 30), pos);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) fail("pread");
        if (!n) break;
        pos += n;
        done += static_cast<size_t>(n);
    }
    return done;
}
void FileSink::sync() const {
#ifdef __APPLE__
    if (::fcntl(handle_, F_BARRIERFSYNC) < 0 && ::fsync(handle_)) fail("sync");
#else
    if (::fdatasync(handle_)) fail("fdatasync");
#endif
}
void FileSink::setServerMtime(std::int64_t seconds) {
    if (!std::in_range<time_t>(seconds)) fail("timestamp", EOVERFLOW);
    timespec times[2] = {{0, UTIME_OMIT}, {static_cast<time_t>(seconds), 0}};
    if (::futimens(handle_, times)) fail("futimens");
}
void FileSink::renameTo(const fs::path& destination, bool replace) {
    auto abs = fs::absolute(destination);
    if (abs.native().find('\0') != std::string::npos || abs.filename().empty())
        fail("invalid file path", EINVAL);
    std::error_code ec;
    auto parent = fs::canonical(abs.parent_path(), ec);
    if (ec) fail("canonical parent", ec.value());
    auto next = parent / abs.filename();
    struct stat current{}, source{};
    if (::fstat(handle_, &current) || ::lstat(path_.c_str(), &source) ||
        current.st_dev != source.st_dev || current.st_ino != source.st_ino)
        fail("source changed", EINVAL);
    sync();
#ifdef __APPLE__
    if (::renamex_np(path_.c_str(), next.c_str(), replace ? 0 : RENAME_EXCL)) fail("rename");
#else
    if (::renameat2(AT_FDCWD, path_.c_str(), AT_FDCWD, next.c_str(),
                    replace ? 0 : RENAME_NOREPLACE))
        fail("rename");
#endif
    path_.swap(next);
    syncParent(path_);
    if (next.parent_path() != path_.parent_path()) syncParent(next);
}
} // namespace fractureget
