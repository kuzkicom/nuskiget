// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#import <Foundation/Foundation.h>
#import <Network/Network.h>
#import <Security/Security.h>
#include "tls_stream.h"
#include "internal.h"
#include "dns_resolver.h"
#include <condition_variable>
#include <netdb.h>

namespace fractureget::net {
namespace {
// Extract the complete DER SubjectPublicKeyInfo, including algorithm parameters.
// SecKeyCopyExternalRepresentation returns only the key's algorithm-specific bytes.
std::optional<Bytes> element(Bytes &rest, uint8_t tag) {
    if (rest.size() < 2 || rest.front() != tag)
        return {};
    size_t length = rest[1], header = 2;
    if (length & 128) {
        size_t count = length & 127;
        if (!count || count > 4 || rest.size() < 2 + count)
            return {};
        length = 0;
        while (count--)
            length = length * 256 + rest[header++];
    }
    if (length > rest.size() - header)
        return {};
    auto content = rest.subspan(header, length);
    rest = rest.subspan(header + length);
    return content;
}
bool pinned(SecCertificateRef leaf, const std::string &pin) {
    if (!leaf || pin.size() != 64)
        return false;
    NSData *cert = CFBridgingRelease(SecCertificateCopyData(leaf));
    Bytes bytes(static_cast<const uint8_t *>(cert.bytes), cert.length);
    auto outer = element(bytes, 0x30);
    if (!outer)
        return false;
    auto tbs = element(*outer, 0x30);
    if (!tbs)
        return false;
    if (!tbs->empty() && tbs->front() == 0xa0 && !element(*tbs, 0xa0))
        return false;
    // A subject may be an empty SEQUENCE when identity is carried by SAN.
    for (auto tag : {2, 48, 48, 48, 48})
        if (!element(*tbs, tag))
            return false;
    auto start = *tbs;
    auto key = element(*tbs, 0x30);
    if (!key || key->empty())
        return false;
    return nuski::core::sha256Hex(start.first(start.size() - tbs->size())) == lower(pin);
}
bool evaluate(SecTrustRef trust, const TlsConfig &cfg) {
    if (!trust)
        return false;
    NSString *host = [NSString stringWithUTF8String:cfg.serverName.c_str()];
    if (!host)
        return false;
    auto policy = SecPolicyCreateSSL(true, (__bridge CFStringRef)host);
    if (!policy)
        return false;
    auto status = SecTrustSetPolicies(trust, policy);
    CFRelease(policy);
    if (status != errSecSuccess)
        return false;
    NSMutableArray *anchors = [NSMutableArray array];
    if (!cfg.extraTestCaPem.empty()) {
        bool loaded = loadTestAnchors(cfg.extraTestCaPem, [&](std::string_view block) {
            block.remove_prefix(std::string_view("-----BEGIN CERTIFICATE-----").size());
            block.remove_suffix(std::string_view("-----END CERTIFICATE-----").size());
            NSData *encoded = [NSData dataWithBytes:block.data() length:block.size()];
            NSData *der =
                [[NSData alloc] initWithBase64EncodedData:encoded
                                                  options:NSDataBase64DecodingIgnoreUnknownCharacters];
            if (!der)
                return false;
            auto ca = SecCertificateCreateWithData(nullptr, (__bridge CFDataRef)der);
            if (!ca)
                return false;
            [anchors addObject:CFBridgingRelease(ca)];
            return true;
        });
        if (!loaded)
            return false;
    }
    if (!cfg.pinnedSpkiSha256Hex.empty()) {
        if (@available(macOS 12.0, *)) {
            NSArray *chain = CFBridgingRelease(SecTrustCopyCertificateChain(trust));
            if (chain.count && pinned((__bridge SecCertificateRef)chain[0], cfg.pinnedSpkiSha256Hex))
                [anchors addObject:chain[0]];
        }
    }
    if (anchors.count &&
        (SecTrustSetAnchorCertificates(trust, (__bridge CFArrayRef)anchors) != errSecSuccess ||
         SecTrustSetAnchorCertificatesOnly(trust, false) != errSecSuccess))
        return false;
    return SecTrustEvaluateWithError(trust, nullptr);
}
struct State {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<uint8_t> preface, plaintext;
    nw_framer_t framer{};
    bool ready{}, prefaceEof{}, eof{}, reading{}, writing{}, upgrading{};
    Deadline verifyBy;
    Error error;
    void stop(Error e) {
        std::lock_guard lock(mutex);
        if (!error)
            error = std::move(e);
        framer = nullptr;
        changed.notify_all();
    }
};
IoStep drain(std::vector<uint8_t> &data, Buffer b) {
    auto n = std::min(data.size(), b.size());
    std::copy_n(data.begin(), n, b.begin());
    data.erase(data.begin(), data.begin() + n);
    return done(n);
}
class NetworkStream final : public Transport {
  public:
    std::shared_ptr<State> state = std::make_shared<State>();
    nw_connection_t connection{};
    TlsConfig config;
    ~NetworkStream() override { close(); }
    void close() noexcept override { cancel(); }
    void cancel() noexcept override {
        if (connection) {
            state->stop(fail(ErrorCode::Cancelled, "Cancelled"));
            nw_connection_cancel(connection);
        }
    }
    intptr_t nativeHandle() const noexcept override { return -1; }
    std::string peerIp() const override {
        auto path = nw_connection_copy_current_path(connection);
        auto endpoint = path ? nw_path_copy_effective_remote_endpoint(path) : nullptr;
        if (!endpoint || nw_endpoint_get_type(endpoint) != nw_endpoint_type_address)
            return {};
        auto sa = nw_endpoint_get_address(endpoint);
        char ip[NI_MAXHOST]{};
        if (!sa || getnameinfo(sa, sa->sa_len, ip, sizeof(ip), nullptr, 0, NI_NUMERICHOST))
            return {};
        return ip;
    }
    Error wait(WaitInterest interest, Operation op) override {
        std::unique_lock lock(state->mutex);
        const auto buffered = [&] {
            return hasWait(interest, WaitInterest::Read) &&
                   !(state->upgrading ? state->plaintext : state->preface).empty();
        };
        state->changed.wait_for(lock, std::chrono::milliseconds(5), [&] {
            if (state->error || (op.cancel && op.cancel->isCancelled()) || op.deadline.expired())
                return true;
            if (hasWait(interest, WaitInterest::Write) && !state->writing &&
                (state->upgrading ? state->ready : state->framer != nullptr))
                return true;
            if (!hasWait(interest, WaitInterest::Read))
                return false;
            if (!state->upgrading)
                return buffered() || state->prefaceEof;
            // Before TLS is ready, wake on handshake completion. Afterwards
            // only a completed receive should wake a blocked reader.
            return buffered() || state->eof || state->verifyBy.expired() ||
                   (state->ready && !state->reading);
        });
        return state->error && !buffered() ? state->error : op.check();
    }
    // Until AUTH TLS or the proxy reply completes, only the lower framer is active.
    IoStep read(Buffer b) override {
        std::lock_guard lock(state->mutex);
        // Once upgrading, Network.framework consumes all lower-layer bytes.
        // The engine reports receive errors after draining its plaintext.
        if (state->upgrading)
            return blocked(WaitInterest::Read);
        if (!state->preface.empty())
            return drain(state->preface, b);
        if (state->error)
            return failed(state->error);
        return state->prefaceEof ? done(0, true) : blocked(WaitInterest::Read);
    }
    IoStep write(Bytes b) override {
        auto shared = state;
        nw_framer_t f;
        {
            std::lock_guard lock(shared->mutex);
            if (shared->error)
                return failed(shared->error);
            f = shared->framer;
            if (!f || shared->writing)
                return blocked(WaitInterest::Write);
            shared->writing = true;
        }
        NSData *data = [NSData dataWithBytes:b.data() length:b.size()];
        nw_framer_async(f, ^{
          nw_framer_write_output(f, static_cast<const uint8_t *>(data.bytes), data.length);
          std::lock_guard guard(shared->mutex);
          shared->writing = false;
          shared->changed.notify_all();
        });
        return done(b.size());
    }
    IoStep shutdownWrite() override { return done(); }
};
Error tlsError() { return fail(ErrorCode::TlsHandshakeFailed, "Network TLS failed"); }
class NetworkTls final : public TlsEngine {
    NetworkStream &stream;
    std::shared_ptr<State> state;

  public:
    explicit NetworkTls(NetworkStream &socket) : stream(socket), state(socket.state) {}
    Error initClient(const TlsConfig &cfg) override {
        if (stream.config.serverName != cfg.serverName ||
            cfg.pinnedSpkiSha256Hex != stream.config.pinnedSpkiSha256Hex ||
            cfg.extraTestCaPem != stream.config.extraTestCaPem)
            return tlsError();
        auto shared = state;
        nw_framer_t f;
        {
            std::lock_guard lock(shared->mutex);
            if (shared->error)
                return shared->error;
            if (shared->upgrading || !shared->framer)
                return tlsError();
            shared->upgrading = true;
            f = shared->framer;
        }
        nw_framer_async(f, ^{
          std::vector<uint8_t> pending;
          bool eof;
          {
              std::lock_guard guard(shared->mutex);
              if (shared->error)
                  return;
              pending.swap(shared->preface);
              eof = shared->prefaceEof;
          }
          if (!pending.empty())
              nw_framer_deliver_input(f, pending.data(), pending.size(), nw_framer_message_create(f),
                                      false);
          if (eof) {
              shared->stop(tlsError());
              return;
          }
          nw_framer_pass_through_output(f);
          nw_framer_pass_through_input(f);
          nw_framer_mark_ready(f);
        });
        return {};
    }
    IoStep handshakeStep() override {
        std::lock_guard lock(state->mutex);
        if (state->error)
            return failed(state->error);
        if (state->verifyBy.expired())
            return failed(fail(ErrorCode::TimedOut, "Certificate verification timeout"));
        return state->ready ? done() : blocked(WaitInterest::Read);
    }
    bool handshakeComplete() const noexcept override {
        std::lock_guard lock(state->mutex);
        return state->ready && !state->error;
    }
    std::string negotiatedSummary() const override {
        return handshakeComplete() ? "Network.framework TLS" : "";
    }
    // Network.framework owns record I/O after mark_ready.
    IoStep feedCiphertext(Bytes) override { return failed(tlsError()); }
    IoStep takeCiphertext(Buffer) override { return done(); }
    IoStep feedPlaintext(Bytes b) override {
        auto shared = state;
        std::lock_guard lock(shared->mutex);
        if (shared->error)
            return failed(shared->error);
        if (shared->writing)
            return blocked(WaitInterest::Write);
        shared->writing = true;
        auto n = std::min<size_t>(b.size(), 16384);
        auto content = dispatch_data_create(b.data(), n, nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        nw_connection_send(stream.connection, content, NW_CONNECTION_DEFAULT_MESSAGE_CONTEXT, true,
                           ^(nw_error_t error) {
                             if (error) {
                                 shared->stop(tlsError());
                                 return;
                             }
                             std::lock_guard guard(shared->mutex);
                             shared->writing = false;
                             shared->changed.notify_all();
                           });
        return done(n);
    }
    IoStep takePlaintext(Buffer b) override {
        auto shared = state;
        std::lock_guard lock(shared->mutex);
        if (!shared->plaintext.empty())
            return drain(shared->plaintext, b);
        if (shared->error)
            return failed(shared->error);
        if (shared->eof)
            return done(0, true);
        if (!shared->reading) {
            shared->reading = true;
            nw_connection_receive(
                stream.connection, 1, 16384,
                ^(dispatch_data_t data, nw_content_context_t, bool complete, nw_error_t error) {
                  std::lock_guard guard(shared->mutex);
                  if (data)
                      dispatch_data_apply(data,
                                          ^bool(dispatch_data_t, size_t, const void *buf, size_t n) {
                                            auto p = static_cast<const uint8_t *>(buf);
                                            shared->plaintext.insert(shared->plaintext.end(), p, p + n);
                                            return true;
                                          });
                  shared->reading = false;
                  shared->eof = complete;
                  if (error && !shared->error)
                      shared->error = tlsError();
                  shared->changed.notify_all();
                });
        }
        return blocked(WaitInterest::Read);
    }
    IoStep shutdown() override {
        nw_connection_send(stream.connection, nullptr, NW_CONNECTION_FINAL_MESSAGE_CONTEXT, true,
                           NW_CONNECTION_SEND_IDEMPOTENT_CONTENT);
        return done();
    }
};
} // namespace
std::unique_ptr<TlsEngine> makeTlsEngine(Transport *transport) {
    auto native = dynamic_cast<NetworkStream *>(transport);
    if (!native)
        return {};
    return std::make_unique<NetworkTls>(*native);
}
Result<Stream> openNetworkStream(const std::string &host, uint16_t port, const TlsConfig &config,
                                 Operation op) {
    if (host.empty() || !port || !clean(host) || config.serverName.empty() || !clean(config.serverName))
        return tlsError();
    auto socket = std::make_unique<NetworkStream>();
    socket->config = config;
    auto state = socket->state;
    std::weak_ptr<State> weak = state;
    auto def = nw_framer_create_definition(
        "fg-proxy-starttls", NW_FRAMER_CREATE_FLAGS_DEFAULT, ^nw_framer_start_result_t(nw_framer_t f) {
          auto shared = weak.lock();
          if (!shared) {
              nw_framer_mark_failed_with_error(f, ECANCELED);
              return nw_framer_start_result_ready;
          }
          nw_framer_set_output_handler(f, ^(nw_framer_t framer, nw_framer_message_t, size_t n, bool) {
            nw_framer_write_output_no_copy(framer, n);
            nw_framer_pass_through_output(framer);
          });
          nw_framer_set_input_handler(f, ^size_t(nw_framer_t framer) {
            nw_framer_parse_input(framer, 1, 16384, nullptr,
                                  ^size_t(uint8_t *buf, size_t n, bool complete) {
                                    auto owner = weak.lock();
                                    if (!owner)
                                        return n;
                                    std::lock_guard guard(owner->mutex);
                                    if (owner->error)
                                        return n;
                                    if ((n && !buf) || n > 131072 - owner->preface.size())
                                        owner->error = tlsError();
                                    else if (n)
                                        owner->preface.insert(owner->preface.end(), buf, buf + n);
                                    owner->prefaceEof |= complete;
                                    owner->changed.notify_all();
                                    return n;
                                  });
            return 1;
          });
          std::lock_guard guard(shared->mutex);
          if (shared->error) {
              nw_framer_mark_failed_with_error(f, ECANCELED);
              return nw_framer_start_result_ready;
          }
          shared->framer = f;
          shared->changed.notify_all();
          return nw_framer_start_result_will_mark_ready;
        });
    auto params = nw_parameters_create_secure_tcp(NW_PARAMETERS_DISABLE_PROTOCOL,
                                                  NW_PARAMETERS_DEFAULT_CONFIGURATION);
    auto stack = nw_parameters_copy_default_protocol_stack(params);
    nw_protocol_stack_prepend_application_protocol(stack, nw_framer_create_options(def));
    auto tls = nw_tls_create_options();
    auto sec = nw_tls_copy_sec_protocol_options(tls);
    sec_protocol_options_set_min_tls_protocol_version(sec, tls_protocol_version_TLSv12);
    sec_protocol_options_set_tls_server_name(sec, config.serverName.c_str());
    if (config.alpnHttp11)
        sec_protocol_options_add_tls_application_protocol(sec, "http/1.1");
    sec_protocol_options_set_tls_resumption_enabled(sec, true);
    sec_protocol_options_set_tls_tickets_enabled(sec, true);
    auto queue = dispatch_queue_create("fg.network", DISPATCH_QUEUE_SERIAL);
    TlsConfig cfg = config;
    sec_protocol_options_set_verify_block(
        sec,
        ^(sec_protocol_metadata_t, sec_trust_t trust, sec_protocol_verify_complete_t finish) {
          auto state = weak.lock();
          if (!state || !trust) {
              finish(false);
              return;
          }
          {
              std::lock_guard guard(state->mutex);
              state->verifyBy = Deadline::afterMs(std::clamp(cfg.verifyTimeoutMs, 1, 4000));
          }
          // ARC retains the copied trust even if the connection is cancelled
          // while this job is still queued on the side pool.
          id ref = CFBridgingRelease(sec_trust_copy_ref(trust));
          auto job = [weak, cfg, ref, finish] {
              @autoreleasepool {
                  bool ok = !weak.expired() && evaluate((__bridge SecTrustRef)ref, cfg);
                  auto shared = weak.lock();
                  if (!shared) {
                      finish(false);
                      return;
                  }
                  {
                      std::lock_guard guard(shared->mutex);
                      if (shared->verifyBy.expired() && !shared->error)
                          shared->error = fail(ErrorCode::TimedOut, "Certificate verification timeout");
                      shared->verifyBy = {};
                      ok = ok && !shared->error;
                  }
                  if (!ok)
                      shared->stop(fail(ErrorCode::TlsCertInvalid, "Certificate rejected"));
                  finish(ok);
              }
          };
          if (!submitBackground(job)) {
              state->stop(tlsError());
              finish(false);
          }
        },
        queue);
    nw_protocol_stack_prepend_application_protocol(stack, tls);
    auto endpoint = nw_endpoint_create_host(host.c_str(), std::to_string(port).c_str());
    if (!endpoint)
        return tlsError();
    auto conn = nw_connection_create(endpoint, params);
    if (!conn)
        return tlsError();
    socket->connection = conn;
    nw_connection_set_queue(conn, queue);
    __weak nw_connection_t weakConnection = conn;
    nw_connection_set_state_changed_handler(conn, ^(nw_connection_state_t status, nw_error_t error) {
      auto owner = weak.lock();
      if (!owner)
          return;
      if (status == nw_connection_state_waiting) {
          auto code = ErrorCode::ConnectFailed;
          if (error) {
              const auto domain = nw_error_get_error_domain(error);
              if (domain == nw_error_domain_dns)
                  code = ErrorCode::DnsFailed;
              else if (domain == nw_error_domain_tls)
                  code = ErrorCode::TlsHandshakeFailed;
          }
          owner->stop(
              fail(code, "Network connection unavailable", error ? nw_error_get_error_code(error) : 0));
          if (auto connection = weakConnection)
              nw_connection_cancel(connection);
          return;
      }
      if (status == nw_connection_state_failed || status == nw_connection_state_cancelled)
          owner->stop(tlsError());
      if (status == nw_connection_state_ready) {
          std::lock_guard guard(owner->mutex);
          owner->ready = true;
          owner->changed.notify_all();
      }
    });
    nw_connection_start(conn);
    std::unique_lock lock(state->mutex);
    while (!state->framer && !state->error) {
        if (auto e = op.check())
            return e;
        state->changed.wait_for(lock, std::chrono::milliseconds(5), [&] {
            return state->framer || state->error || (op.cancel && op.cancel->isCancelled()) ||
                   op.deadline.expired();
        });
    }
    if (state->error)
        return state->error;
    return Stream(std::move(socket));
}
} // namespace fractureget::net
