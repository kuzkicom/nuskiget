// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "internal.h"
namespace fractureget::net {
Error Operation::check() const {
    if (cancel && cancel->isCancelled())
        return fail(ErrorCode::Cancelled, "Cancelled");
    if (deadline.expired())
        return fail(ErrorCode::TimedOut, "Deadline expired");
    return {};
}
SocketStream::~SocketStream() { close(); }
Error SocketStream::wait(WaitInterest w, Operation op) {
    SocketStream *self = this;
    auto r = SocketWaiter::waitAny({&self, 1}, w, op);
    return r ? Error{} : r.error();
}
Result<size_t> receive(Transport &s, Buffer b, Operation op) {
    if (b.empty())
        return size_t{};
    for (;;) {
        if (auto e = op.check())
            return e;
        auto step = s.read(b);
        if (step.error)
            return step.error;
        if (step.bytes || step.eof)
            return step.bytes;
        if (auto e = s.wait(step.wait, op))
            return e;
    }
}
Error sendAll(Transport &s, Bytes b, Operation op) {
    while (!b.empty()) {
        if (auto e = op.check())
            return e;
        auto step = s.write(b);
        if (step.error)
            return step.error;
        if (step.eof)
            return protocol("Unexpected EOF writing");
        if (step.bytes)
            b = b.subspan(step.bytes);
        else if (auto e = s.wait(step.wait, op))
            return e;
    }
    return {};
}
Error sendAll(Transport &s, std::string_view data, Operation op) { return sendAll(s, bytes(data), op); }
Result<std::string> Reader::line(size_t limit, bool exact) {
    std::string out;
    while (out.size() < limit) {
        if (first_ == last_) {
            auto r = receive(stream_, Buffer(buffer_).first(exact ? 1 : buffer_.size()), op_);
            if (!r)
                return r.error();
            if (!r.value())
                return protocol("Truncated line");
            first_ = 0;
            last_ = r.value();
        }
        char c = static_cast<char>(buffer_[first_++]);
        if (c == '\n') {
            if (out.empty() || out.back() != '\r')
                return protocol("Expected CRLF");
            out.pop_back();
            return out;
        }
        out += c;
    }
    return protocol("Line too long");
}
Error Reader::pump(std::optional<uint64_t> count, const Sink &sink) {
    while (!count || *count) {
        if (auto e = op_.check())
            return e;
        if (first_ == last_) {
            auto n = std::min<uint64_t>(buffer_.size(), count.value_or(kUnknownSize));
            auto r = receive(stream_, Buffer(buffer_).first(static_cast<size_t>(n)), op_);
            if (!r)
                return r.error();
            if (!r.value())
                return count ? protocol("Truncated body") : Error{};
            first_ = 0;
            last_ = r.value();
        }
        size_t n =
            static_cast<size_t>(std::min<uint64_t>(last_ - first_, count.value_or(kUnknownSize)));
        if (sink)
            if (auto e = sink(Bytes(buffer_).subspan(first_, n)))
                return e;
        first_ += n;
        if (count)
            *count -= n;
    }
    return {};
}
} // namespace fractureget::net
