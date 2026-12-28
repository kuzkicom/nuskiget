// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "socket_stream.h"
namespace fractureget::net {
// Pass one complete PEM block at a time to the platform decoder. Reject
// malformed bundles instead of silently accepting only their first anchor.
template <class Add> bool loadTestAnchors(std::string_view pem, Add add) {
    constexpr std::string_view begin = "-----BEGIN CERTIFICATE-----";
    constexpr std::string_view end = "-----END CERTIFICATE-----";
    if (pem.size() > 1048576 || pem.find('\0') != pem.npos)
        return false;
    bool any = false;
    for (;;) {
        auto start = pem.find_first_not_of(" \r\n\t");
        if (start == pem.npos)
            return any;
        pem.remove_prefix(start);
        if (!pem.starts_with(begin))
            return false;
        auto stop = pem.find(end, begin.size());
        if (stop == pem.npos || pem.substr(begin.size(), stop - begin.size()).find(begin) != pem.npos)
            return false;
        auto block = pem.substr(0, stop + end.size());
        if (!add(block))
            return false;
        any = true;
        pem.remove_prefix(block.size());
    }
}
#ifdef __APPLE__
Result<Stream> openNetworkStream(const std::string &, uint16_t, const TlsConfig &, Operation);
#endif
std::unique_ptr<TlsEngine> makeTlsEngine(Transport *transport = nullptr);
class TlsByteStream final : public Transport {
  public:
    static Result<Stream> upgrade(Stream, const TlsConfig &, Operation, Bytes resume = {});
    IoStep read(Buffer) override;
    IoStep write(Bytes) override;
    IoStep shutdownWrite() override;
    void close() noexcept override { socket_->close(); }
    void cancel() noexcept override { socket_->cancel(); }
    std::intptr_t nativeHandle() const noexcept override { return socket_->nativeHandle(); }
    std::string peerIp() const override { return socket_->peerIp(); }
    std::optional<std::uint32_t> rttUs() const override { return socket_->rttUs(); }
    Error wait(WaitInterest, Operation) override;
    std::vector<uint8_t> sessionTicket() const override;

  private:
    explicit TlsByteStream(Stream s) : socket_(std::move(s)), engine_(makeTlsEngine(socket_.get())) {}
    Stream socket_;
    std::unique_ptr<TlsEngine> engine_;
    std::array<uint8_t, 16384> outgoing_{}, incoming_{};
    Bytes pending_, unfed_;
    size_t accepted_{};
    IoStep flush(bool &progress);
    IoStep fill();
    enum class Action { Handshake, Read, Write, Shutdown };
    IoStep drive(Action, Buffer = {}, Bytes = {});
};
} // namespace fractureget::net
