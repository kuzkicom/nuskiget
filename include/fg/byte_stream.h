// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <fg/result.h>
#include <fg/types.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fractureget::net {

enum class WaitInterest : std::uint8_t {
    None = 0,
    Read = 1u << 0,
    Write = 1u << 1,
    AsyncPending = 1u << 2,
};

constexpr WaitInterest operator|(WaitInterest a, WaitInterest b) noexcept {
    return static_cast<WaitInterest>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}
constexpr bool hasWait(WaitInterest mask, WaitInterest flag) noexcept {
    return (static_cast<std::uint8_t>(mask) & static_cast<std::uint8_t>(flag)) != 0;
}

struct IoStep {
    std::size_t bytes{0};
    WaitInterest wait{WaitInterest::None};
    bool eof{false};
    Error error;
};

using LogFn = std::function<void(LogCategory, std::string_view)>;

class ByteStream {
public:
    virtual ~ByteStream() = default;

    // Non-blocking progress step. Returning bytes == 0 with wait != None means would-block.
    virtual IoStep read(std::span<std::uint8_t> dst) = 0;
    virtual IoStep write(std::span<const std::uint8_t> src) = 0;
    virtual IoStep shutdownWrite() = 0;
    virtual void close() noexcept = 0;
    virtual void cancel() noexcept = 0;

    [[nodiscard]] virtual std::intptr_t nativeHandle() const noexcept = 0;
    [[nodiscard]] virtual std::string peerIp() const = 0;
};

struct TlsConfig {
    std::string serverName;                  // origin SNI & cert identity
    std::string pinnedSpkiSha256Hex;         // optional per-host pin exception
    std::string extraTestCaPem;              // test-only anchor injection (never user-exposed)
    std::string sessionResumeId;             // for FTPS data-channel reuse
    bool alpnHttp11{true};
    int verifyTimeoutMs{4000};
};

// Sans-IO TLS engine wrapping record crypto cleanly above any ByteStream.
class TlsEngine {
public:
    virtual ~TlsEngine() = default;

    virtual Error initClient(const TlsConfig& config) = 0;
    // Feed ciphertext received from network into TLS engine.
    virtual IoStep feedCiphertext(std::span<const std::uint8_t> in) = 0;
    // Drain ciphertext produced by TLS engine to send to network.
    virtual IoStep takeCiphertext(std::span<std::uint8_t> out) = 0;
    // Encrypt application plaintext into TLS engine.
    virtual IoStep feedPlaintext(std::span<const std::uint8_t> in) = 0;
    // Read decrypted application plaintext from TLS engine.
    virtual IoStep takePlaintext(std::span<std::uint8_t> out) = 0;
    virtual IoStep handshakeStep() = 0;
    virtual IoStep shutdown() = 0;
    [[nodiscard]] virtual bool handshakeComplete() const noexcept = 0;
    [[nodiscard]] virtual std::string negotiatedSummary() const = 0;
    [[nodiscard]] virtual std::vector<std::uint8_t> exportSessionTicket() const { return {}; }
    virtual bool importSessionTicket(std::span<const std::uint8_t>) { return false; }
};

} // namespace fractureget::net
