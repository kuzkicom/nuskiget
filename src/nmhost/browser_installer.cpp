// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "browser_installer.h"

#include <nuski/core/fs.h>
#include <nuski/core/json.h>

#include <fstream>
#include <sstream>
#include <system_error>

#ifndef _WIN32
#include <sys/stat.h>
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fractureget::nmhost {
namespace {

using nuski::core::JsonValue;
using Path = std::filesystem::path;

constexpr std::string_view chromiumExtensionId = "cgcifcjchkfpdbihgakblfeddfmekned";
constexpr std::string_view firefoxExtensionId = "fractureget@cyberfracture.com";

void fail(std::string* error, std::string message) {
    if (error) *error = std::move(message);
}

JsonValue::Array stringArray(const std::vector<std::string>& values) {
    JsonValue::Array result;
    result.reserve(values.size());
    for (const auto& value : values) result.emplace_back(value);
    return result;
}

std::string utf8Path(const Path& path) {
    const auto utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

std::string manifestJson(const Path& executable, const std::vector<std::string>& values,
                         bool firefox) {
    JsonValue::Object root;
    root["name"] = BrowserInstaller::hostName();
    root["description"] = "FractureGet native messaging host";
    root["path"] = utf8Path(executable);
    root["type"] = "stdio";
    root[firefox ? "allowed_extensions" : "allowed_origins"] = stringArray(values);
    return JsonValue(std::move(root)).serialize(2) + '\n';
}

Path homeRoot(const Path& rootOverride) {
    return rootOverride.empty() ? nuski::core::StandardPaths::homeDir() : rootOverride;
}

Path linuxConfigRoot(const Path& rootOverride) {
    if (!rootOverride.empty()) return rootOverride / ".config";
    return nuski::core::StandardPaths::configDir();
}

Path chromiumRelativeDirectory(Browser browser) {
    switch (browser) {
#ifdef _WIN32
    case Browser::Chrome:
    case Browser::Chromium:
    case Browser::Edge:
    case Browser::Brave:
        return {};
#elif defined(__APPLE__)
    case Browser::Chrome: return Path("Google") / "Chrome" / "NativeMessagingHosts";
    case Browser::Chromium: return Path("Chromium") / "NativeMessagingHosts";
    case Browser::Edge: return Path("Microsoft Edge") / "NativeMessagingHosts";
    case Browser::Brave: return Path("BraveSoftware") / "Brave-Browser" / "NativeMessagingHosts";
#else
    case Browser::Chrome: return Path("google-chrome") / "NativeMessagingHosts";
    case Browser::Chromium: return Path("chromium") / "NativeMessagingHosts";
    case Browser::Edge: return Path("microsoft-edge") / "NativeMessagingHosts";
    case Browser::Brave: return Path("BraveSoftware") / "Brave-Browser" / "NativeMessagingHosts";
#endif
    case Browser::Firefox: return {};
    }
    return {};
}

Path firefoxDirectory(const Path& rootOverride) {
#ifdef _WIN32
    const Path base = rootOverride.empty() ? nuski::core::StandardPaths::cacheDir()
                                           : rootOverride / "AppData" / "Local";
    return base / "FractureGet";
#elif defined(__APPLE__)
    return homeRoot(rootOverride) / "Library" / "Application Support" / "Mozilla" / "NativeMessagingHosts";
#else
    return homeRoot(rootOverride) / ".mozilla" / "native-messaging-hosts";
#endif
}

Path chromiumDirectory(const Path& rootOverride) {
#ifdef _WIN32
    const Path base = rootOverride.empty() ? nuski::core::StandardPaths::cacheDir()
                                           : rootOverride / "AppData" / "Local";
    return base / "FractureGet";
#elif defined(__APPLE__)
    return homeRoot(rootOverride) / "Library" / "Application Support";
#else
    return linuxConfigRoot(rootOverride);
#endif
}

std::string manifestFileName(Browser browser) {
#ifdef _WIN32
    switch (browser) {
    case Browser::Chrome: return "com.fractureget.host.chrome.json";
    case Browser::Chromium: return "com.fractureget.host.chromium.json";
    case Browser::Edge: return "com.fractureget.host.edge.json";
    case Browser::Brave: return "com.fractureget.host.brave.json";
    case Browser::Firefox: return "com.fractureget.host.firefox.json";
    }
    return "com.fractureget.host.json";
#else
    (void)browser;
    return "com.fractureget.host.json";
#endif
}

#ifdef _WIN32
std::wstring registrySubKey(Browser browser) {
    switch (browser) {
    case Browser::Chrome:
        return L"Software\\Google\\Chrome\\NativeMessagingHosts\\com.fractureget.host";
    case Browser::Chromium:
        return L"Software\\Chromium\\NativeMessagingHosts\\com.fractureget.host";
    case Browser::Edge:
        return L"Software\\Microsoft\\Edge\\NativeMessagingHosts\\com.fractureget.host";
    case Browser::Brave:
        return L"Software\\BraveSoftware\\Brave-Browser\\NativeMessagingHosts\\com.fractureget.host";
    case Browser::Firefox:
        return L"Software\\Mozilla\\NativeMessagingHosts\\com.fractureget.host";
    }
    return {};
}

bool writeRegistryManifest(Browser browser, const Path& manifest, std::string* error) {
    const auto subKey = registrySubKey(browser);
    HKEY key = nullptr;
    DWORD disposition = 0;
    auto status = RegCreateKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, nullptr, 0, KEY_SET_VALUE,
                                  nullptr, &key, &disposition);
    if (status != ERROR_SUCCESS) {
        fail(error, "Could not create native messaging registry key");
        return false;
    }
    const auto value = manifest.wstring();
    const auto bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    status = RegSetValueExW(key, nullptr, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        fail(error, "Could not write native messaging registry value");
        return false;
    }
    return true;
}

bool deleteRegistryManifest(Browser browser, std::string* error) {
    const auto subKey = registrySubKey(browser);
    const auto status = RegDeleteKeyW(HKEY_CURRENT_USER, subKey.c_str());
    if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND) return true;
    fail(error, "Could not delete native messaging registry key");
    return false;
}

bool verifyRegistryManifest(Browser browser, const Path& manifest, std::string* error) {
    const auto subKey = registrySubKey(browser);
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        fail(error, "Native messaging registry key is missing");
        return false;
    }
    std::wstring value(32768, L'\0');
    DWORD bytes = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    DWORD type = 0;
    const auto status = RegQueryValueExW(key, nullptr, nullptr, &type,
                                         reinterpret_cast<BYTE*>(value.data()), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_SZ || bytes < sizeof(wchar_t)) {
        fail(error, "Native messaging registry value is missing or invalid");
        return false;
    }
    value.resize(bytes / sizeof(wchar_t));
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    if (value == manifest.wstring()) return true;
    fail(error, "Native messaging registry value does not match the manifest path");
    return false;
}
#endif

bool securePermissions(const Path& directory, const Path& manifest, std::string* error) {
#ifndef _WIN32
    if (::chmod(directory.c_str(), 0700) != 0 || ::chmod(manifest.c_str(), 0600) != 0) {
        fail(error, "Could not apply private manifest permissions");
        return false;
    }
#else
    (void)directory;
    (void)manifest;
    (void)error;
#endif
    return true;
}

bool readWholeFile(const Path& path, std::string& output) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::ostringstream bytes;
    bytes << input.rdbuf();
    output = bytes.str();
    return input.good() || input.eof();
}

bool writeManifestFile(const Path& manifest, const std::string& contents, std::string* error) {
    std::error_code status;
    std::filesystem::create_directories(manifest.parent_path(), status);
    if (status) {
        fail(error, "Could not create native messaging manifest directory");
        return false;
    }
    if (!nuski::core::AtomicFile::write(manifest, contents, error, true)) return false;
    return securePermissions(manifest.parent_path(), manifest, error);
}

} // namespace

std::string BrowserInstaller::hostName() { return "com.fractureget.host"; }

std::vector<std::string> BrowserInstaller::pinnedChromiumOrigins() {
    return {"chrome-extension://" + std::string(chromiumExtensionId) + "/"};
}

std::vector<std::string> BrowserInstaller::pinnedFirefoxExtensions() {
    return {std::string(firefoxExtensionId)};
}

std::string BrowserInstaller::chromiumManifest(const Path& hostExecutable,
                                               const std::vector<std::string>& allowedOrigins) {
    const auto origins = allowedOrigins.empty() ? pinnedChromiumOrigins() : allowedOrigins;
    return manifestJson(hostExecutable, origins, false);
}

std::string BrowserInstaller::firefoxManifest(const Path& hostExecutable,
                                              const std::vector<std::string>& allowedExtensions) {
    const auto extensions = allowedExtensions.empty() ? pinnedFirefoxExtensions() : allowedExtensions;
    return manifestJson(hostExecutable, extensions, true);
}

Path BrowserInstaller::manifestDirectory(Browser browser, const Path& rootOverride) {
    if (browser == Browser::Firefox) return firefoxDirectory(rootOverride);
    const auto base = chromiumDirectory(rootOverride);
#ifdef _WIN32
    return base;
#else
    return base / chromiumRelativeDirectory(browser);
#endif
}

Path BrowserInstaller::manifestPath(Browser browser, const Path& rootOverride) {
    return manifestDirectory(browser, rootOverride) / manifestFileName(browser);
}

bool BrowserInstaller::install(Browser browser, const Path& hostExecutable, std::string* error,
                               const Path& rootOverride) {
    if (hostExecutable.empty() || !hostExecutable.is_absolute()) {
        fail(error, "The native messaging host executable path must be absolute");
        return false;
    }
    const auto manifest = manifestPath(browser, rootOverride);
    const auto contents = browser == Browser::Firefox ? firefoxManifest(hostExecutable)
                                                      : chromiumManifest(hostExecutable);
    if (!writeManifestFile(manifest, contents, error)) return false;
#ifdef _WIN32
    if (rootOverride.empty() && !writeRegistryManifest(browser, manifest, error)) return false;
#endif
    return true;
}

bool BrowserInstaller::uninstall(Browser browser, std::string* error, const Path& rootOverride) {
    std::error_code status;
    const auto manifest = manifestPath(browser, rootOverride);
    std::filesystem::remove(manifest, status);
    if (status) {
        fail(error, "Could not remove native messaging manifest");
        return false;
    }
#ifdef _WIN32
    if (rootOverride.empty() && !deleteRegistryManifest(browser, error)) return false;
#endif
    return true;
}

bool BrowserInstaller::verify(Browser browser, const Path& hostExecutable, std::string* error,
                              const Path& rootOverride) {
    const auto manifest = manifestPath(browser, rootOverride);
    const auto expected = browser == Browser::Firefox ? firefoxManifest(hostExecutable)
                                                      : chromiumManifest(hostExecutable);
    std::string actual;
    if (!readWholeFile(manifest, actual)) {
        fail(error, "Native messaging manifest is missing or unreadable");
        return false;
    }
    if (actual != expected) {
        fail(error, "Native messaging manifest contents do not match");
        return false;
    }
#ifdef _WIN32
    if (rootOverride.empty() && !verifyRegistryManifest(browser, manifest, error)) return false;
#endif
    return true;
}

} // namespace fractureget::nmhost
