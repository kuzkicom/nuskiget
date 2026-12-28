// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace fractureget {

enum class ErrorCode : std::uint16_t {
    Ok = 0,
    InvalidArgument,
    Cancelled,
    TimedOut,
    DnsFailed,
    ConnectFailed,
    ProxyFailed,
    TlsUnavailable,
    TlsHandshakeFailed,
    TlsCertInvalid,
    ProtocolError,
    HttpError,
    FtpError,
    NotResumable,
    RemoteChanged,
    IoError,
    DiskFull,
    PathUnsafe,
    FileExists,
    HashMismatch,
    VaultUnavailable,
    DatabaseCorrupt,
    InternalError,
};

struct Error {
    ErrorCode code{ErrorCode::Ok};
    int osError{0};
    std::string message;

    [[nodiscard]] bool ok() const noexcept { return code == ErrorCode::Ok; }
    [[nodiscard]] explicit operator bool() const noexcept { return !ok(); }
};

template <class T>
class Result {
public:
    Result(T value) : data_(std::move(value)) {}
    Result(Error error) : data_(std::move(error)) {}

    [[nodiscard]] bool ok() const noexcept { return std::holds_alternative<T>(data_); }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }
    [[nodiscard]] T& value() & { return std::get<T>(data_); }
    [[nodiscard]] const T& value() const& { return std::get<T>(data_); }
    [[nodiscard]] T&& value() && { return std::get<T>(std::move(data_)); }
    [[nodiscard]] const Error& error() const& { return std::get<Error>(data_); }

private:
    std::variant<T, Error> data_;
};

class CancelToken {
public:
    CancelToken() = default;
    CancelToken(const CancelToken&) = delete;
    CancelToken& operator=(const CancelToken&) = delete;

    void cancel() noexcept { cancelled_.store(true, std::memory_order_release); }
    void reset() noexcept { cancelled_.store(false, std::memory_order_release); }
    [[nodiscard]] bool isCancelled() const noexcept {
        return cancelled_.load(std::memory_order_acquire);
    }

private:
    std::atomic<bool> cancelled_{false};
};

struct Deadline {
    using Clock = std::chrono::steady_clock;
    Clock::time_point expiresAt{Clock::time_point::max()};

    [[nodiscard]] static Deadline afterMs(int ms) noexcept {
        if (ms < 0) return {};
        return {Clock::now() + std::chrono::milliseconds(ms)};
    }

    [[nodiscard]] bool expired() const noexcept {
        return expiresAt != Clock::time_point::max() && Clock::now() >= expiresAt;
    }

    [[nodiscard]] int remainingMs() const noexcept {
        if (expiresAt == Clock::time_point::max()) return -1;
        const auto now = Clock::now();
        if (now >= expiresAt) return 0;
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(expiresAt - now).count();
        return static_cast<int>(ms > 0 ? ms : 1);
    }
};

} // namespace fractureget
