// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <fg/byte_stream.h>
#include <memory>
#include <mutex>

struct sockaddr;
namespace fractureget::net {
using Bytes = std::span<const std::uint8_t>;
using Buffer = std::span<std::uint8_t>;
using Sink = std::function<Error(Bytes)>;
struct Operation {
    const CancelToken *cancel{};
    Deadline deadline{};
    Error check() const;
};
class Transport : public ByteStream {
  public:
    virtual std::optional<std::uint32_t> rttUs() const { return {}; }
    virtual Error wait(WaitInterest, Operation) = 0;
    virtual std::vector<std::uint8_t> sessionTicket() const { return {}; }
};
using Stream = std::unique_ptr<Transport>;

// A single I/O owner drives the stream. cancel() can also run on another thread.
class SocketStream final : public Transport {
  public:
    ~SocketStream() override;
    static Result<std::unique_ptr<SocketStream>> start(const sockaddr *, int length);
    IoStep read(Buffer) override;
    IoStep write(Bytes) override;
    IoStep shutdownWrite() override;
    void close() noexcept override;
    void cancel() noexcept override;
    std::intptr_t nativeHandle() const noexcept override { return fd_; }
    std::string peerIp() const override;
    Error wait(WaitInterest, Operation) override;
    std::optional<std::uint32_t> rttUs() const override;

  private:
    friend struct SocketWaiter;
    SocketStream() = default;
    std::intptr_t fd_{-1}, wake_{-1}, signal_{-1};
    std::mutex lifetime_;
    CancelToken cancelled_;
};
struct SocketWaiter {
    // Index of a ready stream. A timeout leaves the connecting sockets intact.
    static Result<size_t> waitAny(std::span<SocketStream *>, WaitInterest, Operation,
                                  bool connecting = false);
};
Result<size_t> receive(Transport &, Buffer, Operation);
Error sendAll(Transport &, Bytes, Operation);
Error sendAll(Transport &, std::string_view, Operation);
} // namespace fractureget::net
