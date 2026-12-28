// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nmhost_framing.h"

#include <nuski/core/fs.h>
#include <nuski/core/ipc.h>
#include <nuski/core/json.h>
#include <nuski/core/process.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

namespace {

using nuski::core::JsonValue;
using fractureget::nmhost::FrameReadStatus;
using fractureget::nmhost::ValidatedRequest;
using Clock = std::chrono::steady_clock;
using Path = std::filesystem::path;

constexpr int connectRetryMs = 5000;
constexpr int connectAttemptMs = 250;
constexpr int responseTimeoutMs = 95000;
constexpr std::string_view firefoxExtensionId = "fractureget@cyberfracture.com";

struct Options {
    Path endpoint;
    bool noSpawn{false};
    bool help{false};
};

bool keyAt(std::string_view text, std::size_t position, std::string_view key) {
    if (position + key.size() > text.size()) return false;
    for (std::size_t i = 0; i < key.size(); ++i) {
        const auto a = static_cast<unsigned char>(text[position + i]);
        const auto b = static_cast<unsigned char>(key[i]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

bool keyContinuation(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return std::isalnum(byte) != 0 || c == '_';
}

std::string redactSecrets(std::string_view text) {
    constexpr std::array keys{"authorization", "cookies", "cookie", "password", "token"};
    std::string output;
    output.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        bool redacted = false;
        if (i == 0 || !keyContinuation(text[i - 1])) {
            for (const auto* key : keys) {
                if (!keyAt(text, i, key)) continue;
                std::size_t cursor = i + std::strlen(key);
                while (cursor < text.size() && (text[cursor] == ' ' || text[cursor] == '\t'))
                    ++cursor;
                if (cursor < text.size() && (text[cursor] == '"' || text[cursor] == '\'')) {
                    ++cursor;
                    while (cursor < text.size() && (text[cursor] == ' ' || text[cursor] == '\t'))
                        ++cursor;
                }
                if (cursor >= text.size() || (text[cursor] != '=' && text[cursor] != ':'))
                    continue;
                ++cursor;
                while (cursor < text.size() && (text[cursor] == ' ' || text[cursor] == '\t'))
                    ++cursor;

                char quote = '\0';
                if (cursor < text.size() && (text[cursor] == '"' || text[cursor] == '\''))
                    quote = text[cursor++];
                std::size_t valueEnd = cursor;
                if (quote != '\0') {
                    while (valueEnd < text.size()) {
                        if (text[valueEnd] == '\\' && valueEnd + 1 < text.size()) {
                            valueEnd += 2;
                            continue;
                        }
                        if (text[valueEnd] == quote || text[valueEnd] == '\r'
                            || text[valueEnd] == '\n') {
                            break;
                        }
                        ++valueEnd;
                    }
                } else {
                    while (valueEnd < text.size() && text[valueEnd] != '\r'
                           && text[valueEnd] != '\n') {
                        ++valueEnd;
                    }
                }

                output.append(text.substr(i, cursor - i));
                output.append("<redacted>");
                if (quote != '\0' && valueEnd < text.size() && text[valueEnd] == quote) {
                    output.push_back(quote);
                    i = valueEnd + 1;
                } else {
                    i = valueEnd;
                }
                redacted = true;
                break;
            }
        }
        if (!redacted) {
            output += text[i];
            ++i;
        }
    }
    return output;
}

void diagnostic(std::string_view message) {
    std::cerr << "fractureget-nmhost: " << redactSecrets(message) << '\n';
}

Path defaultEndpoint() {
    return nuski::core::StandardPaths::runtimeDir() / "fractureget" / "ipc.sock";
}

Path currentExecutable() {
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const auto count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (count == 0 || count >= buffer.size()) return {};
    buffer.resize(count);
    return Path(buffer);
#elif defined(__APPLE__)
    std::string buffer(4096, '\0');
    std::uint32_t size = static_cast<std::uint32_t>(buffer.size());
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
    buffer.resize(std::strlen(buffer.c_str()));
    return Path(buffer);
#else
    std::string buffer(4096, '\0');
    const auto count = ::readlink("/proc/self/exe", buffer.data(), buffer.size() - 1);
    if (count <= 0) return {};
    buffer.resize(static_cast<std::size_t>(count));
    return Path(buffer);
#endif
}

Path siblingFractureGet() {
#ifdef _WIN32
    constexpr std::string_view executableName = "fractureget.exe";
#else
    constexpr std::string_view executableName = "fractureget";
#endif
    const auto current = currentExecutable();
    if (current.empty() || !current.has_parent_path()) return {};
    return current.parent_path() / executableName;
}

bool spawnFractureGet() {
    const auto executable = siblingFractureGet();
    if (executable.empty()) return false;
    std::string error;
    if (!nuski::core::Process::spawnDetached(executable, {}, {}, &error)) {
        diagnostic("FractureGet launch unavailable");
        return false;
    }
    return true;
}

bool visibleAscii(std::string_view value) {
    return std::ranges::all_of(value, [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte >= 0x21u && byte <= 0x7Eu;
    });
}

bool chromiumOriginArgument(std::string_view argument) {
    constexpr std::string_view prefix = "chrome-extension://";
    if (!argument.starts_with(prefix) || !argument.ends_with('/')) return false;
    const auto id = argument.substr(prefix.size(), argument.size() - prefix.size() - 1);
    return !id.empty() && id.size() <= 128 && visibleAscii(id);
}

bool noControlCharacters(std::string_view value) {
    return std::ranges::all_of(value, [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte >= 0x20u && byte != 0x7Fu;
    });
}

bool manifestPathArgument(std::string_view argument) {
    if (argument.size() < 5 || !noControlCharacters(argument)) return false;
    const auto suffix = argument.substr(argument.size() - 5);
    std::string lower;
    lower.reserve(suffix.size());
    for (const char c : suffix)
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return lower == ".json";
}

bool validBrowserPositionals(const std::vector<std::string>& positional) {
    if (positional.empty()) return true;
    if (positional.size() == 1) return chromiumOriginArgument(positional.front());
    if (positional.size() == 2) {
        return manifestPathArgument(positional.front()) && positional.back() == firefoxExtensionId;
    }
    return false;
}

bool parseOptions(int argc, char** argv, Options& options) {
    constexpr std::string_view parentWindowPrefix = "--parent-window=";
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        if (argument == "--help") {
            options.help = true;
        } else if (argument == "--no-spawn") {
            options.noSpawn = true;
        } else if (argument == "--endpoint") {
            if (i + 1 >= argc || std::string_view(argv[i + 1]).starts_with("--")) {
                diagnostic("Missing path after --endpoint");
                return false;
            }
            options.endpoint = argv[++i];
        } else if (argument.starts_with(parentWindowPrefix)) {
            if (argument.size() == parentWindowPrefix.size()) {
                diagnostic("The --parent-window value is empty");
                return false;
            }
        } else if (argument.starts_with("--")) {
            diagnostic("Unknown command-line option");
            return false;
        } else {
            positional.emplace_back(argument);
        }
    }
    if (!validBrowserPositionals(positional)) {
        diagnostic("Unexpected native-messaging caller arguments");
        return false;
    }
    if (options.endpoint.empty()) options.endpoint = defaultEndpoint();
    return true;
}

void printUsage() {
    std::cerr << "usage: fractureget-nmhost [--endpoint PATH] [--no-spawn]\n";
}

enum class AckStatus { Accepted, Rejected, Failed };

AckStatus receiveAck(nuski::core::LocalSocket& socket, std::string_view expectedRequestId,
                     std::string& error) {
    std::string ioError;
    const auto payload = socket.receive(responseTimeoutMs, &ioError);
    if (!payload) {
        error = "FractureGet did not acknowledge the request";
        return AckStatus::Failed;
    }
    nuski::core::ParseError parseError;
    const auto parsed = JsonValue::parse(*payload, &parseError);
    const auto* object = parsed ? parsed->getIf<JsonValue::Object>() : nullptr;
    if (!object) {
        error = "FractureGet returned malformed acknowledgement JSON";
        return AckStatus::Failed;
    }
    const auto okIt = object->find("ok");
    const auto idIt = object->find("requestId");
    const auto* ok = okIt == object->end() ? nullptr : okIt->second.getIf<bool>();
    const auto* requestId = idIt == object->end() ? nullptr : idIt->second.getIf<std::string>();
    if (!ok || !requestId || *requestId != expectedRequestId) {
        error = "FractureGet acknowledgement did not match the request";
        return AckStatus::Failed;
    }
    if (*ok) return AckStatus::Accepted;

    bool hasErrorText = false;
    const auto errorIt = object->find("error");
    if (errorIt != object->end()) {
        if (const auto* text = errorIt->second.getIf<std::string>()) {
            error = *text;
            hasErrorText = true;
        }
    }
    if (!hasErrorText) error = "FractureGet rejected the enqueue request";
    return AckStatus::Rejected;
}

enum class ForwardStatus { Accepted, ConnectFailed, TransportFailed, Rejected };

ForwardStatus forwardOnce(const Path& endpoint, const ValidatedRequest& request,
                          std::string& error) {
    nuski::core::LocalSocket socket;
    std::string ioError;
    if (!socket.connect(endpoint, nuski::core::Framing::LengthPrefixed, connectAttemptMs, &ioError)) {
        error = "connect: " + ioError;
        return ForwardStatus::ConnectFailed;
    }
    if (!socket.send(request.toJson(), responseTimeoutMs, &ioError)) {
        error = "send: " + ioError;
        return ForwardStatus::TransportFailed;
    }
    switch (receiveAck(socket, request.requestId, error)) {
    case AckStatus::Accepted: return ForwardStatus::Accepted;
    case AckStatus::Rejected: return ForwardStatus::Rejected;
    case AckStatus::Failed: return ForwardStatus::TransportFailed;
    }
    return ForwardStatus::TransportFailed;
}

bool forwardWithRetry(const Options& options, const ValidatedRequest& request, std::string& error) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(connectRetryMs);
    bool spawned = false;
    for (;;) {
        const auto status = forwardOnce(options.endpoint, request, error);
        if (status == ForwardStatus::Accepted) return true;
        if (status == ForwardStatus::Rejected || status == ForwardStatus::TransportFailed)
            return false;
        if (Clock::now() >= deadline) break;
        if (!options.noSpawn && !spawned) {
            spawned = true;
            spawnFractureGet();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    error = "FractureGet is unavailable or did not confirm receipt";
    return false;
}

bool respondError(std::string_view requestId, std::string_view message) {
    std::string error;
    const auto response = fractureget::nmhost::makeErrorResponse(requestId, message);
    if (fractureget::nmhost::writeFrame(stdout, response, &error)) return true;
    diagnostic(error);
    return false;
}

bool respondOk(std::string_view requestId) {
    std::string error;
    const auto response = fractureget::nmhost::makeOkResponse(requestId);
    if (fractureget::nmhost::writeFrame(stdout, response, &error)) return true;
    diagnostic(error);
    return false;
}

int processMessages(const Options& options) {
    for (;;) {
        std::string payload;
        std::string error;
        const auto status = fractureget::nmhost::readFrame(stdin, payload, &error);
        if (status == FrameReadStatus::EndOfStream) return 0;
        if (status != FrameReadStatus::Message) {
            diagnostic(error);
            return 1;
        }
        auto validation = fractureget::nmhost::validateRequestJson(payload);
        if (!validation.ok) {
            if (!respondError(validation.requestId, validation.error)) return 1;
            continue;
        }
        std::string forwardError;
        if (!forwardWithRetry(options, validation.request, forwardError)) {
            if (!respondError(validation.request.requestId, forwardError)) return 1;
            continue;
        }
        if (!respondOk(validation.request.requestId)) return 1;
    }
}

void configureBinaryStdio() {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
}

} // namespace

int main(int argc, char** argv) {
    configureBinaryStdio();
    Options options;
    if (!parseOptions(argc, argv, options)) {
        printUsage();
        return 2;
    }
    if (options.help) {
        printUsage();
        return 0;
    }
    return processMessages(options);
}
