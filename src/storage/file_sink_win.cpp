// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "file_sink.h"

#include <windows.h>
#include <winioctl.h>
#include <algorithm>

namespace fractureget {
namespace fs = std::filesystem;
namespace {
[[noreturn]] void fail(const char* what, DWORD code = GetLastError()) {
    throw std::system_error(static_cast<int>(code), std::system_category(), what);
}
fs::path resolveParent(const fs::path& path) {
    if (path.native().find(L'\0') != std::wstring::npos ||
        path.relative_path().native().find(L':') != std::wstring::npos || path.filename().empty() ||
        path.filename() == L"." || path.filename() == L"..")
        fail("unsafe path", ERROR_INVALID_NAME);
    // Resolve junctions in the chosen directory without following the leaf.
    auto resolved = fs::canonical(fs::absolute(path).parent_path()) / path.filename();
    auto attrs = GetFileAttributesW(resolved.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        fail("unsafe file", ERROR_INVALID_NAME);
    return resolved;
}
void range(std::uint64_t offset, size_t count = 0) {
    if (offset > INT64_MAX || count > INT64_MAX - offset)
        fail("file range", ERROR_ARITHMETIC_OVERFLOW);
}
struct Request {
    OVERLAPPED ov{};
    explicit Request(std::uint64_t offset = 0) {
        ov.Offset = static_cast<DWORD>(offset);
        ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ov.hEvent) fail("CreateEvent");
    }
    ~Request() { CloseHandle(ov.hEvent); }
    DWORD complete(HANDLE h, BOOL ok, DWORD& count) {
        if (!ok) {
            auto err = GetLastError();
            if (err != ERROR_IO_PENDING) return err;
        }
        return GetOverlappedResult(h, &ov, &count, TRUE) ? ERROR_SUCCESS : GetLastError();
    }
};
DWORD chunk(size_t size) { return static_cast<DWORD>(std::min<size_t>(size, 1 << 30)); }
} // namespace
FileSink::FileSink(fs::path path, Open mode) : path_(resolveParent(path)) {
    auto disposition = mode == Open::Create   ? CREATE_NEW
                       : mode == Open::Resume ? OPEN_EXISTING
                                              : OPEN_ALWAYS;
    handle_ = CreateFileW(path_.c_str(), GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, disposition,
                          FILE_FLAG_OVERLAPPED | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle_ == INVALID_HANDLE_VALUE) fail("open file");
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle_, &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        GetFileType(handle_) != FILE_TYPE_DISK) {
        CloseHandle(handle_);
        fail("unsafe file", ERROR_INVALID_NAME);
    }
}
FileSink::~FileSink() { CloseHandle(handle_); }
std::uint64_t FileSink::size() const {
    LARGE_INTEGER n{};
    if (!GetFileSizeEx(handle_, &n)) fail("GetFileSizeEx");
    return static_cast<std::uint64_t>(n.QuadPart);
}
void FileSink::resize(std::uint64_t length, bool preallocate) {
    range(length);
    LARGE_INTEGER end{};
    end.QuadPart = static_cast<LONGLONG>(length);
    if (preallocate) {
        FILE_ALLOCATION_INFO alloc{end};
        if (!SetFileInformationByHandle(handle_, FileAllocationInfo, &alloc, sizeof alloc))
            fail("allocate");
    } else {
        Request r;
        DWORD n = 0;
        auto err = r.complete(
            handle_,
            DeviceIoControl(handle_, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, nullptr, &r.ov), n);
        if (err && err != ERROR_INVALID_FUNCTION && err != ERROR_NOT_SUPPORTED)
            fail("set sparse", err);
    }
    if (!SetFilePointerEx(handle_, end, nullptr, FILE_BEGIN) || !SetEndOfFile(handle_))
        fail("resize");
}
size_t FileSink::writeSome(std::uint64_t offset, std::string_view bytes) {
    if (bytes.empty()) return 0;
    range(offset, bytes.size());
    Request r(offset);
    DWORD n = 0;
    auto err = r.complete(handle_,
                          WriteFile(handle_, bytes.data(), chunk(bytes.size()), nullptr, &r.ov), n);
    if (err || !n) fail("WriteFile", err ? err : ERROR_WRITE_FAULT);
    return n;
}
size_t FileSink::read(std::uint64_t offset, std::span<char> bytes) const {
    range(offset, bytes.size());
    size_t done = 0;
    while (done < bytes.size()) {
        Request r(offset + done);
        DWORD n = 0;
        auto err = r.complete(
            handle_,
            ReadFile(handle_, bytes.data() + done, chunk(bytes.size() - done), nullptr, &r.ov), n);
        if (err == ERROR_HANDLE_EOF) break;
        if (err) fail("ReadFile", err);
        if (!n) break;
        done += n;
    }
    return done;
}
void FileSink::sync() const {
    if (!FlushFileBuffers(handle_)) fail("FlushFileBuffers");
}
void FileSink::setServerMtime(std::int64_t seconds) {
    constexpr std::int64_t epoch = 11644473600LL;
    if (seconds < -epoch || seconds > INT64_MAX / 10000000 - epoch)
        fail("timestamp", ERROR_ARITHMETIC_OVERFLOW);
    auto ticks = static_cast<std::uint64_t>(seconds + epoch) * 10000000;
    FILETIME time{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    if (!SetFileTime(handle_, nullptr, nullptr, &time)) fail("SetFileTime");
}
void FileSink::renameTo(const fs::path& destination, bool replace) {
    auto next = resolveParent(destination);
    sync();
    if (!MoveFileExW(path_.c_str(), next.c_str(),
                     MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)))
        fail("rename");
    path_.swap(next);
}
} // namespace fractureget
