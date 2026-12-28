// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "safe_open_and_scanner.h"
#include <algorithm>
#include <fstream>
#include <memory>
#include <nuski/desktop/open_external.h>
#include <sstream>
#ifdef __linux__
#include <fcntl.h>
#include <unistd.h>
#endif
#ifdef _WIN32
#include <windows.h>
#endif
namespace fractureget {
namespace fs = std::filesystem;
namespace {
std::string utf8(const fs::path &path) {
    auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}
std::string leaf(const fs::path &path) {
    auto name = utf8(path.filename());
    if (name.empty() || name.ends_with('.') || name.ends_with(' ') ||
        name.find_first_of(":\\/\"") != name.npos)
        return {};
    for (auto &c : name) {
        if (static_cast<unsigned char>(c) < 32)
            return {};
        if (c >= 'A' && c <= 'Z')
            c += 32;
    }
    return name;
}
bool nativeBinary(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    unsigned char signature[4]{};
    if (!in.read(reinterpret_cast<char *>(signature), 4))
        return false;
#ifdef _WIN32
    return signature[0] == 'M' && signature[1] == 'Z';
#elif defined(__APPLE__)
    return (signature[0] == 0xcf && signature[1] == 0xfa && signature[2] == 0xed &&
            signature[3] == 0xfe) ||
           (signature[0] == 0xca && signature[1] == 0xfe && signature[2] == 0xba &&
            (signature[3] == 0xbe || signature[3] == 0xbf));
#else
    return signature[0] == 0x7f && signature[1] == 'E' && signature[2] == 'L' &&
           signature[3] == 'F';
#endif
}
bool unsafeExtension(std::string_view name) {
    for (auto suffix :
         {".exe", ".bat",  ".cmd", ".msi",  ".lnk",      ".desktop", ".app", ".command",
          ".sh",  ".vbs",  ".js",  ".jse",  ".ps1",      ".psm1",    ".hta", ".scr",
          ".com", ".url",  ".wsf", ".reg",  ".jar",      ".pif",     ".cpl", ".appimage",
          ".scf", ".vbe",  ".wsh", ".msc",  ".msp",      ".dmg",     ".pkg", ".py",
          ".pl",  ".bash", ".zsh", ".fish", ".workflow", ".webloc"})
        if (name.ends_with(suffix))
            return true;
    return false;
}
} // namespace
bool SafeOpen::allowsAutoOpen(const fs::path &path) {
    auto name = leaf(path);
    return name.find('.') != name.npos && !unsafeExtension(name);
}
bool SafeOpen::open(const fs::path &file, bool automatic, nuski::desktop::DbusSession *bus) {
    std::error_code ec;
    if (!file.is_absolute() || utf8(file).find('\0') != std::string::npos ||
        !fs::is_regular_file(fs::symlink_status(file, ec)))
        return false;
    if (automatic) {
        if (!allowsAutoOpen(file))
            return false;
#ifndef _WIN32
        using P = fs::perms;
        if ((fs::status(file, ec).permissions() &
             (P::owner_exec | P::group_exec | P::others_exec)) != P::none ||
            ec)
            return false;
#endif
    }
#ifdef __linux__
    if (bus) {
        int fd = ::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            return false;
        // A portal failure may be delivered before the call returns. Recheck
        // the path and executable bits on fallback, and launch only once.
        auto result = std::make_shared<std::optional<bool>>();
        bool sent =
            nuski::desktop::openFileViaPortal(*bus, fd, "", [file, automatic, result](bool ok) {
                *result = ok || SafeOpen::open(file, automatic, nullptr);
            });
        ::close(fd);
        if (result->has_value())
            return **result;
        if (sent)
            return true;
    }
#else
    (void)bus;
#endif
    return nuski::desktop::openExternal(utf8(file));
}
bool VirusScanner::allowedProgram(const fs::path &path) {
    auto name = leaf(path);
    if (name.empty() || name.find('~') != name.npos || !path.is_absolute() ||
        utf8(path).find('\0') != std::string::npos)
        return false;
#ifdef _WIN32
    if (!name.ends_with(".exe"))
        return false;
#endif
    if (name.ends_with(".exe"))
        name.resize(name.size() - 4);
    if (name.empty() || unsafeExtension(name))
        return false;
    for (std::string_view stem :
         {"cmd",      "command", "powershell", "pwsh",   "wscript", "cscript", "mshta", "rundll32",
          "regsvr32", "msiexec", "wsl",        "bash",   "dash",    "zsh",     "ksh",   "fish",
          "sh",       "tcsh",    "csh",        "python", "pythonw", "py",      "pyw",   "nodejs",
          "perl",     "ruby",    "node",       "php",    "java",    "lua",     "tclsh", "osascript",
          "env",      "busybox", "xargs",      "sudo",   "doas"})
        if (name.starts_with(stem)) {
            auto suffix = std::string_view(name).substr(stem.size());
            if (suffix.empty() || suffix.find_first_not_of("0123456789.") == suffix.npos)
                return false;
        }
    return true;
}
std::optional<nuski::core::Arguments> VirusScanner::arguments(std::string_view pattern,
                                                              const fs::path &file) {
    if (!file.is_absolute() || utf8(file).find('\0') != std::string::npos ||
        pattern.find('\0') != pattern.npos)
        return {};
    nuski::core::Arguments out;
    std::istringstream words{std::string(pattern)};
    bool found = false;
    for (std::string word; words >> word;) {
        if (word == "{file}" || word == "\"{file}\"") {
            if (found)
                return {};
            out.push_back(utf8(file));
            found = true;
        } else {
            if (word.find("{file}") != word.npos)
                return {};
            out.push_back(word);
        }
    }
    if (!found)
        return {};
    return out;
}
bool VirusScanner::scan(const fs::path &program, std::string_view pattern, const fs::path &file) {
    auto argv = arguments(pattern, file);
    if (!argv || !allowedProgram(program))
        return false;
    std::error_code ec;
    auto resolved = fs::canonical(program, ec);
    if (ec || !allowedProgram(resolved) || !fs::is_regular_file(resolved, ec) ||
        !nativeBinary(resolved))
        return false;
    nuski::core::ProcessSpec spec;
    spec.executable = resolved;
    spec.arguments = std::move(*argv);
    spec.timeoutMs = 120000;
    spec.maxOutputBytes = 65536;
    auto result = nuski::core::Process::exec(spec);
    return result && !result->timedOut && result->exitCode == 0;
}
bool requestShutdown() {
#ifdef _WIN32
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
        return false;
    TOKEN_PRIVILEGES requested{}, previous{};
    requested.PrivilegeCount = 1;
    requested.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    DWORD size{};
    // Wide spelling of SE_SHUTDOWN_NAME also works in non-UNICODE builds.
    bool enabled =
        LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege", &requested.Privileges[0].Luid) &&
        AdjustTokenPrivileges(token, FALSE, &requested, static_cast<DWORD>(sizeof(previous)),
                              &previous, &size) &&
        GetLastError() == ERROR_SUCCESS;
    bool ok = enabled && ExitWindowsEx(EWX_POWEROFF,
                                       SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_FLAG_PLANNED);
    if (enabled && previous.PrivilegeCount)
        AdjustTokenPrivileges(token, FALSE, &previous, 0, nullptr, nullptr);
    CloseHandle(token);
    return ok;
#elif defined(__APPLE__)
    return nuski::core::Process::spawnDetached(
        "osascript", {"-e", "tell application \"System Events\" to shut down"});
#else
    return nuski::core::Process::spawnDetached("systemctl", {"poweroff"});
#endif
}
} // namespace fractureget
