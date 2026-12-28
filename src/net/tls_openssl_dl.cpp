// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "internal.h"
#include "tls_stream.h"
#include <arpa/inet.h>
#include <bit>
#include <dlfcn.h>

namespace fractureget::net {
namespace {
// Only opaque handles cross the system ABI. Never mix libcrypto and libssl majors.
struct SSL;
struct SSL_CTX;
struct SSL_METHOD;
struct SSL_SESSION;
struct BIO;
struct BIO_METHOD;
struct X509;
struct X509_STORE;
struct X509_STORE_CTX;
struct X509_VERIFY_PARAM;
struct X509_PUBKEY;
using Verify = int (*)(int, X509_STORE_CTX *);
using Password = int (*)(char *, int, int, void *);
struct Api {
    void *ssl{}, *crypto{};
    bool ready{};
    const SSL_METHOD *(*TLS_client_method)(){};
    SSL_CTX *(*SSL_CTX_new)(const SSL_METHOD *){};
    void (*SSL_CTX_free)(SSL_CTX *){};
    int (*SSL_CTX_set_default_verify_paths)(SSL_CTX *){};
    X509_STORE *(*SSL_CTX_get_cert_store)(const SSL_CTX *){};
    SSL *(*SSL_new)(SSL_CTX *){};
    void (*SSL_free)(SSL *){};
    void (*SSL_set_connect_state)(SSL *){};
    void (*SSL_set_bio)(SSL *, BIO *, BIO *){};
    void (*SSL_set_verify)(SSL *, int, Verify){};
    long (*SSL_ctrl)(SSL *, int, long, void *){};
    int (*SSL_set1_host)(SSL *, const char *){};
    X509_VERIFY_PARAM *(*SSL_get0_param)(SSL *){};
    int (*SSL_set_alpn_protos)(SSL *, const unsigned char *, unsigned){};
    int (*SSL_do_handshake)(SSL *){};
    int (*SSL_get_error)(const SSL *, int){};
    long (*SSL_get_verify_result)(const SSL *){};
    X509 *(*SSL_get1_peer_certificate)(const SSL *){};
    const char *(*SSL_get_version)(const SSL *){};
    int (*SSL_read)(SSL *, void *, int){};
    int (*SSL_peek)(SSL *, void *, int){};
    int (*SSL_write)(SSL *, const void *, int){};
    int (*SSL_shutdown)(SSL *){};
    SSL_SESSION *(*SSL_get1_session)(SSL *){};
    int (*SSL_set_session)(SSL *, SSL_SESSION *){};
    void (*SSL_SESSION_free)(SSL_SESSION *){};
    int (*SSL_SESSION_is_resumable)(const SSL_SESSION *){};
    int (*i2d_SSL_SESSION)(const SSL_SESSION *, unsigned char **){};
    SSL_SESSION *(*d2i_SSL_SESSION)(SSL_SESSION **, const unsigned char **, long){};
    BIO *(*BIO_new)(const BIO_METHOD *){};
    const BIO_METHOD *(*BIO_s_mem)(){};
    int (*BIO_read)(BIO *, void *, int){};
    int (*BIO_write)(BIO *, const void *, int){};
    int (*BIO_free)(BIO *){};
    X509 *(*PEM_read_bio_X509)(BIO *, X509 **, Password, void *){};
    int (*X509_STORE_add_cert)(X509_STORE *, X509 *){};
    int (*X509_VERIFY_PARAM_set1_ip_asc)(X509_VERIFY_PARAM *, const char *){};
    int (*X509_STORE_CTX_get_error)(const X509_STORE_CTX *){};
    int (*X509_check_host)(X509 *, const char *, size_t, unsigned, char **){};
    int (*X509_check_ip_asc)(X509 *, const char *, unsigned){};
    X509_PUBKEY *(*X509_get_X509_PUBKEY)(const X509 *){};
    int (*i2d_X509_PUBKEY)(const X509_PUBKEY *, unsigned char **){};
    void (*X509_free)(X509 *){};
    void (*ERR_clear_error)(){};

    template <class F> bool bind(F &f, void *lib, const char *name) {
        f = std::bit_cast<F>(dlsym(lib, name));
        return f != nullptr;
    }
    bool load(bool modern) {
        crypto = dlopen(modern ? "libcrypto.so.3" : "libcrypto.so.1.1", RTLD_LOCAL | RTLD_NOW);
        if (!crypto)
            return false;
        ssl = dlopen(modern ? "libssl.so.3" : "libssl.so.1.1", RTLD_LOCAL | RTLD_NOW);
        if (!ssl)
            return false;
#define LOAD(lib, name)                                                                                \
    if (!bind(name, lib, #name))                                                                       \
    return false
        LOAD(ssl, TLS_client_method);
        LOAD(ssl, SSL_CTX_new);
        LOAD(ssl, SSL_CTX_free);
        LOAD(ssl, SSL_CTX_set_default_verify_paths);
        LOAD(ssl, SSL_CTX_get_cert_store);
        LOAD(ssl, SSL_new);
        LOAD(ssl, SSL_free);
        LOAD(ssl, SSL_set_connect_state);
        LOAD(ssl, SSL_set_bio);
        LOAD(ssl, SSL_set_verify);
        LOAD(ssl, SSL_ctrl);
        LOAD(ssl, SSL_set1_host);
        LOAD(ssl, SSL_get0_param);
        LOAD(ssl, SSL_set_alpn_protos);
        LOAD(ssl, SSL_do_handshake);
        LOAD(ssl, SSL_get_error);
        LOAD(ssl, SSL_get_verify_result);
        if (!bind(SSL_get1_peer_certificate, ssl,
                  modern ? "SSL_get1_peer_certificate" : "SSL_get_peer_certificate"))
            return false;
        LOAD(ssl, SSL_get_version);
        LOAD(ssl, SSL_read);
        LOAD(ssl, SSL_peek);
        LOAD(ssl, SSL_write);
        LOAD(ssl, SSL_shutdown);
        LOAD(ssl, SSL_get1_session);
        LOAD(ssl, SSL_set_session);
        LOAD(ssl, SSL_SESSION_free);
        LOAD(ssl, SSL_SESSION_is_resumable);
        LOAD(ssl, i2d_SSL_SESSION);
        LOAD(ssl, d2i_SSL_SESSION);
        LOAD(crypto, BIO_new);
        LOAD(crypto, BIO_s_mem);
        LOAD(crypto, BIO_read);
        LOAD(crypto, BIO_write);
        LOAD(crypto, BIO_free);
        LOAD(crypto, PEM_read_bio_X509);
        LOAD(crypto, X509_STORE_add_cert);
        LOAD(crypto, X509_VERIFY_PARAM_set1_ip_asc);
        LOAD(crypto, X509_check_host);
        LOAD(crypto, X509_STORE_CTX_get_error);
        LOAD(crypto, X509_check_ip_asc);
        LOAD(crypto, X509_get_X509_PUBKEY);
        LOAD(crypto, i2d_X509_PUBKEY);
        LOAD(crypto, X509_free);
        LOAD(crypto, ERR_clear_error);
#undef LOAD
        return true;
    }
    void unload() {
        if (ssl)
            dlclose(std::exchange(ssl, nullptr));
        if (crypto)
            dlclose(std::exchange(crypto, nullptr));
    }
    Api() {
        ready = load(true);
        if (!ready) {
            unload();
            ready = load(false);
        }
        if (!ready)
            unload();
    }
    // Keep a successful pair loaded for process lifetime (OpenSSL thread destructors).
};
const Api &api() {
    static const Api instance;
    return instance;
}
int ioSize(size_t n) { return static_cast<int>(std::min<size_t>(16384, n)); }
class OpenSsl final : public TlsEngine {
    const Api &a = api();
    SSL *ssl{};
    BIO *in{}, *out{};
    bool complete{}, ip{}, started{};
    TlsConfig config;
    static Error badCert() { return fail(ErrorCode::TlsCertInvalid, "TLS certificate rejected"); }
    static Error badTls() { return fail(ErrorCode::TlsHandshakeFailed, "TLS protocol error"); }
    IoStep result(int n) {
        if (n > 0)
            return done(static_cast<size_t>(n));
        switch (a.SSL_get_error(ssl, n)) {
        case 2:
            return blocked(WaitInterest::Read);
        case 3:
            return blocked(WaitInterest::Write);
        case 6:
            return done(0, true);
        default:
            return failed(!complete && a.SSL_get_verify_result(ssl) != 0 ? badCert() : badTls());
        }
    }
    bool verify() {
        auto *cert = a.SSL_get1_peer_certificate(ssl);
        if (!cert)
            return false;
        const char *host = config.serverName.c_str();
        // An exception for an untrusted chain never waives identity checks.
        bool name = ip ? a.X509_check_ip_asc(cert, host, 0) == 1
                       : a.X509_check_host(cert, host, 0, 4, nullptr) == 1;
        bool trusted = a.SSL_get_verify_result(ssl) == 0;
        if (!trusted && !config.pinnedSpkiSha256Hex.empty()) {
            auto *key = a.X509_get_X509_PUBKEY(cert);
            int n = key ? a.i2d_X509_PUBKEY(key, nullptr) : 0;
            if (n > 0) {
                std::vector<uint8_t> der(n);
                auto p = der.data();
                trusted = a.i2d_X509_PUBKEY(key, &p) == n &&
                          nuski::core::sha256Hex(der) == lower(config.pinnedSpkiSha256Hex);
            }
        }
        a.X509_free(cert);
        return name && trusted;
    }

  public:
    ~OpenSsl() override {
        if (ssl)
            a.SSL_free(ssl);
    }
    Error initClient(const TlsConfig &cfg) override {
        if (!a.ready)
            return fail(ErrorCode::TlsUnavailable, "System TLS library unavailable");
        if (ssl || cfg.serverName.empty() || !clean(cfg.serverName))
            return fail(ErrorCode::InvalidArgument, "Invalid TLS configuration");
        config = cfg;
        auto ctx = a.SSL_CTX_new(a.TLS_client_method());
        if (!ctx)
            return badTls();
        bool roots = a.SSL_CTX_set_default_verify_paths(ctx) == 1;
        if (!cfg.extraTestCaPem.empty()) {
            roots = loadTestAnchors(cfg.extraTestCaPem, [&](std::string_view block) {
                auto pem = a.BIO_new(a.BIO_s_mem());
                if (!pem)
                    return false;
                const int size = static_cast<int>(block.size());
                auto ca = a.BIO_write(pem, block.data(), size) == size
                              ? a.PEM_read_bio_X509(pem, nullptr, nullptr, nullptr)
                              : nullptr;
                a.BIO_free(pem);
                if (!ca)
                    return false;
                bool added = a.X509_STORE_add_cert(a.SSL_CTX_get_cert_store(ctx), ca) == 1;
                a.X509_free(ca);
                return added;
            });
        }
        if (roots)
            ssl = a.SSL_new(ctx);
        a.SSL_CTX_free(ctx);
        if (!roots)
            return badCert();
        if (!ssl)
            return badTls();
        auto input = a.BIO_new(a.BIO_s_mem()), output = a.BIO_new(a.BIO_s_mem());
        if (!input || !output) {
            if (input)
                a.BIO_free(input);
            if (output)
                a.BIO_free(output);
            return badTls();
        }
        a.SSL_set_bio(ssl, in = input, out = output);
        a.SSL_set_connect_state(ssl);
        Verify defer = nullptr;
        if (!cfg.pinnedSpkiSha256Hex.empty())
            defer = [](int ok, X509_STORE_CTX *ctx) {
                if (ok)
                    return 1;
                // Defer only missing issuer and self-signed chain errors until
                // verify() can compare the leaf SPKI against the origin's pin.
                switch (api().X509_STORE_CTX_get_error(ctx)) {
                case 2:
                case 18:
                case 19:
                case 20:
                case 21:
                    return 1;
                default:
                    return 0;
                }
            };
        a.SSL_set_verify(ssl, 1, defer);
        auto host = cfg.serverName.c_str();
        in6_addr addr{};
        ip = inet_pton(AF_INET, host, &addr) == 1 || inet_pton(AF_INET6, host, &addr) == 1;
        // SSL_CTRL_SET_MIN_PROTO_VERSION and SSL_CTRL_SET_TLSEXT_HOSTNAME.
        if (a.SSL_ctrl(ssl, 123, 0x303, nullptr) != 1)
            return badTls();
        if (ip) {
            if (!a.X509_VERIFY_PARAM_set1_ip_asc(a.SSL_get0_param(ssl), host))
                return badCert();
        } else if (!a.SSL_set1_host(ssl, host) || a.SSL_ctrl(ssl, 55, 0, config.serverName.data()) != 1)
            return badTls();
        static constexpr unsigned char http[] = "\x08http/1.1";
        if (cfg.alpnHttp11 && a.SSL_set_alpn_protos(ssl, http, sizeof(http) - 1))
            return badTls();
        return {};
    }
    IoStep feedCiphertext(Bytes b) override {
        if (!in)
            return failed(badTls());
        if (b.empty())
            return done();
        int n = a.BIO_write(in, b.data(), ioSize(b.size()));
        return n > 0 ? done(n) : failed(badTls());
    }
    IoStep takeCiphertext(Buffer b) override {
        if (!out)
            return failed(badTls());
        int n = a.BIO_read(out, b.data(), ioSize(b.size()));
        return done(n > 0 ? n : 0);
    }
    IoStep handshakeStep() override {
        if (!in)
            return failed(badTls());
        if (complete)
            return done();
        started = true;
        a.ERR_clear_error();
        int n = a.SSL_do_handshake(ssl);
        if (n != 1)
            return result(n);
        if (!verify())
            return failed(badCert());
        complete = true;
        return done();
    }
    IoStep feedPlaintext(Bytes b) override {
        if (!complete)
            return failed(badTls());
        a.ERR_clear_error();
        return result(a.SSL_write(ssl, b.data(), ioSize(b.size())));
    }
    IoStep takePlaintext(Buffer b) override {
        if (!complete)
            return failed(badTls());
        // SSL_read also processes post-handshake TLS 1.3 NewSessionTicket records.
        a.ERR_clear_error();
        return result(a.SSL_read(ssl, b.data(), ioSize(b.size())));
    }
    IoStep shutdown() override {
        if (!complete)
            return failed(badTls());
        a.ERR_clear_error();
        int n = a.SSL_shutdown(ssl);
        return n >= 0 ? done() : result(n);
    }
    bool handshakeComplete() const noexcept override { return complete; }
    std::string negotiatedSummary() const override { return complete ? a.SSL_get_version(ssl) : ""; }
    std::vector<uint8_t> exportSessionTicket() const override {
        std::vector<uint8_t> ticket;
        if (complete) {
            // Drain buffered TLS 1.3 tickets without consuming application data.
            uint8_t byte{};
            a.ERR_clear_error();
            (void)a.SSL_peek(ssl, &byte, 1);
        }
        auto session = complete ? a.SSL_get1_session(ssl) : nullptr;
        if (session) {
            int len = a.SSL_SESSION_is_resumable(session) ? a.i2d_SSL_SESSION(session, nullptr) : 0;
            if (len > 0) {
                ticket.resize(len);
                auto p = ticket.data();
                if (a.i2d_SSL_SESSION(session, &p) != len)
                    ticket.clear();
            }
            a.SSL_SESSION_free(session);
        }
        return ticket;
    }
    bool importSessionTicket(Bytes b) override {
        if (!in || started || b.empty() || b.size() > 1048576)
            return false;
        auto p = b.data();
        auto s = a.d2i_SSL_SESSION(nullptr, &p, static_cast<long>(b.size()));
        if (!s)
            return false;
        bool ok = p == b.data() + b.size() && a.SSL_set_session(ssl, s) == 1;
        a.SSL_SESSION_free(s);
        return ok;
    }
};
} // namespace
std::unique_ptr<TlsEngine> makeTlsEngine(Transport *) { return std::make_unique<OpenSsl>(); }
} // namespace fractureget::net
