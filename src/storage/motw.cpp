// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "motw.h"
#include "file_sink.h"
#include "core/url_utils.h"
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/xattr.h>
#include <cerrno>
#include <ctime>
#include <locale>
#include <sstream>
#endif

namespace fractureget {
void markDownloaded(FileSink& file, std::string_view origin) {
    auto url = downloadUrl(origin);
    if (!url) throw std::invalid_argument("Invalid download origin");
    url->query.reset();
    url->fragment.reset();
#ifdef _WIN32
    auto stream = file.path();
    stream += L":Zone.Identifier";
    HANDLE h = CreateFileW(stream.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Open origin stream");
    constexpr char zone[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD n = 0;
    bool ok = WriteFile(h, zone, sizeof(zone) - 1, &n, nullptr) && n == sizeof(zone) - 1 &&
              FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) throw std::runtime_error("Cannot mark Internet zone");
#elif defined(__APPLE__)
    std::ostringstream value;
    value.imbue(std::locale::classic());
    value << "0081;" << std::hex << std::time(nullptr) << ";FractureGet;";
    auto text = value.str();
    if (fsetxattr(file.handle_, "com.apple.quarantine", text.data(), text.size(), 0, 0))
        throw std::system_error(errno, std::generic_category(), "quarantine");
#else
    if (fchmod(file.handle_, 0644))
        throw std::system_error(errno, std::generic_category(), "chmod");
    auto text = url->toString();
    if (fsetxattr(file.handle_, "user.xdg.origin.url", text.data(), text.size(), 0))
        throw std::system_error(errno, std::generic_category(), "origin");
#endif
}
} // namespace fractureget
