// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "tls_stream.h"
#include "internal.h"
#include <thread>
namespace fractureget::net {
Result<Stream> TlsByteStream::upgrade(Stream s, const TlsConfig &cfg, Operation op, Bytes resume) {
    if (!s || cfg.serverName.empty() || !clean(cfg.serverName))
        return fail(ErrorCode::InvalidArgument, "Missing TLS peer");
    std::unique_ptr<TlsByteStream> tls(new TlsByteStream(std::move(s)));
    if (!tls->engine_)
        return fail(ErrorCode::TlsUnavailable, "TLS requires a native transport");
    if (auto e = tls->engine_->initClient(cfg))
        return e;
    if (!resume.empty() && !tls->engine_->importSessionTicket(resume))
        return fail(ErrorCode::TlsHandshakeFailed, "Invalid session");
    for (;;) {
        if (auto e = op.check())
            return e;
        auto r = tls->drive(Action::Handshake);
        if (r.error)
            return r.error;
        if (r.eof)
            return fail(ErrorCode::TlsHandshakeFailed, "EOF during handshake");
        if (r.wait == WaitInterest::None && tls->engine_->handshakeComplete())
            return Stream(std::move(tls));
        if (auto e = tls->wait(r.wait, op))
            return e;
    }
}
Error TlsByteStream::wait(WaitInterest w, Operation op) {
    if (w == WaitInterest::AsyncPending) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return op.check();
    }
    return socket_->wait(w, op);
}
std::vector<uint8_t> TlsByteStream::sessionTicket() const {
#ifdef __linux__
    // A NewSessionTicket can arrive after the last control reply. Feed
    // available records into OpenSSL's memory BIO before SSL_peek. Bound
    // read-ahead even if a peer continuously sends application data.
    if (unfed_.empty() && engine_->negotiatedSummary() == "TLSv1.3") {
        std::array<uint8_t, 16384> buffer;
        for (int i = 0; i < 4; ++i) {
            auto r = socket_->read(buffer);
            if (!r.bytes)
                break;
            auto fed = engine_->feedCiphertext(Bytes(buffer).first(r.bytes));
            if (fed.error || fed.bytes != r.bytes)
                return {};
        }
    }
#endif
    return engine_->exportSessionTicket();
}
IoStep TlsByteStream::flush(bool &progress) {
    for (;;) {
        if (pending_.empty()) {
            auto r = engine_->takeCiphertext(outgoing_);
            if (r.error || !r.bytes)
                return r;
            pending_ = Bytes(outgoing_).first(r.bytes);
        }
        auto r = socket_->write(pending_);
        if (!r.bytes)
            return r;
        progress = true;
        pending_ = pending_.subspan(r.bytes);
    }
}
IoStep TlsByteStream::fill() {
    if (unfed_.empty()) {
        auto r = socket_->read(incoming_);
        if (r.eof)
            return failed(fail(engine_->handshakeComplete() ? ErrorCode::ProtocolError
                                                            : ErrorCode::TlsHandshakeFailed,
                               "Truncated TLS stream"));
        if (!r.bytes)
            return r;
        unfed_ = Bytes(incoming_).first(r.bytes);
    }
    auto r = engine_->feedCiphertext(unfed_);
    unfed_ = unfed_.subspan(r.bytes);
    return r;
}
IoStep TlsByteStream::drive(Action action, Buffer dst, Bytes src) {
    // Do not acknowledge a write until all its records have reached the socket.
    for (unsigned turn = 0; turn < 32; ++turn) {
        bool progress = false;
        auto f = flush(progress);
        if (f.error || f.eof || f.wait != WaitInterest::None)
            return f;
        if (accepted_) {
            if (action != Action::Write || accepted_ > src.size())
                return failed(protocol("Pending TLS write must be retried"));
            return done(std::exchange(accepted_, 0));
        }
        IoStep r;
        switch (action) {
        case Action::Handshake:
            if (engine_->handshakeComplete())
                return done();
            r = engine_->handshakeStep();
            break;
        case Action::Read:
            r = engine_->takePlaintext(dst);
            break;
        case Action::Write:
            r = engine_->feedPlaintext(src);
            break;
        case Action::Shutdown:
            r = engine_->shutdown();
            break;
        }
        if (r.error || r.eof)
            return r;
        if (r.bytes) {
            if (action != Action::Write)
                return r;
            accepted_ = r.bytes;
            continue;
        }
        progress = false;
        f = flush(progress);
        if (f.error || f.eof || f.wait != WaitInterest::None)
            return f;
        if (action == Action::Shutdown && r.wait == WaitInterest::None)
            return socket_->shutdownWrite();
        if (r.wait == WaitInterest::AsyncPending || (r.wait == WaitInterest::Write && !progress))
            return r;
        if (hasWait(r.wait, WaitInterest::Read)) {
            auto in = fill();
            if (!in.bytes)
                return in;
        }
    }
    return blocked(WaitInterest::AsyncPending);
}
IoStep TlsByteStream::read(Buffer b) { return b.empty() ? done() : drive(Action::Read, b); }
IoStep TlsByteStream::write(Bytes b) { return b.empty() ? done() : drive(Action::Write, {}, b); }
IoStep TlsByteStream::shutdownWrite() { return drive(Action::Shutdown); }
} // namespace fractureget::net
