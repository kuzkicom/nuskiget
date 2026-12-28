// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#define SECURITY_WIN32
#define SCHANNEL_USE_BLACKLISTS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <subauth.h>
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include "dns_resolver.h"
#include "internal.h"
#include "tls_stream.h"
#include <future>
#include <map>
#include <cstring>
#include <cstddef>

namespace fractureget::net {
namespace {
using Cert = std::shared_ptr<const CERT_CONTEXT>;
using Data = std::vector<uint8_t>;
bool matchesPin(PCCERT_CONTEXT cert, const std::string &pin) {
    if (pin.size() != 64)
        return false;
    BYTE *data = nullptr;
    DWORD count = 0;
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_PUBLIC_KEY_INFO,
                             &cert->pCertInfo->SubjectPublicKeyInfo, CRYPT_ENCODE_ALLOC_FLAG, nullptr,
                             &data, &count))
        return false;
    bool match = nuski::core::sha256Hex(Bytes(data, count)) == lower(pin);
    LocalFree(data);
    return match;
}
bool verify(const Cert &cert, const TlsConfig &cfg, std::wstring host) {
    CERT_CHAIN_PARA params{};
    params.cbSize = sizeof(params);
    LPSTR usage = const_cast<LPSTR>(szOID_PKIX_KP_SERVER_AUTH);
    params.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    params.RequestedUsage.Usage = {1, &usage};
    HCERTSTORE store = nullptr;
    std::vector<Cert> anchors;
    if (!cfg.extraTestCaPem.empty()) {
        store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
        if (!store)
            return false;
        bool loaded = loadTestAnchors(cfg.extraTestCaPem, [&](std::string_view pem) {
            DWORD size{};
            const auto length = static_cast<DWORD>(pem.size());
            if (!CryptStringToBinaryA(pem.data(), length, CRYPT_STRING_BASE64HEADER, nullptr, &size,
                                      nullptr, nullptr))
                return false;
            Data der(size);
            if (!CryptStringToBinaryA(pem.data(), length, CRYPT_STRING_BASE64HEADER, der.data(), &size,
                                      nullptr, nullptr))
                return false;
            PCCERT_CONTEXT added = nullptr;
            if (!CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, der.data(), size,
                                                  CERT_STORE_ADD_ALWAYS, &added))
                return false;
            anchors.emplace_back(added, CertFreeCertificateContext);
            return true;
        });
        if (!loaded) {
            CertCloseStore(store, 0);
            return false;
        }
        // Keep intermediates supplied in the handshake available to the chain builder.
        PCCERT_CONTEXT next = nullptr;
        while (cert->hCertStore && (next = CertEnumCertificatesInStore(cert->hCertStore, next)))
            CertAddCertificateContextToStore(store, next, CERT_STORE_ADD_USE_EXISTING, nullptr);
    }
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    BOOL built = CertGetCertificateChain(nullptr, cert.get(), nullptr, store ? store : cert->hCertStore,
                                         &params, 0, nullptr, &chain);
    if (store)
        CertCloseStore(store, 0);
    if (!built)
        return false;
    bool exception = matchesPin(cert.get(), cfg.pinnedSpkiSha256Hex);
    if (!anchors.empty() && chain->cChain) {
        auto simple = chain->rgpChain[0];
        if (simple->cElement) {
            auto last = simple->rgpElement[simple->cElement - 1]->pCertContext;
            exception = exception || std::ranges::any_of(anchors, [&](const Cert &anchor) {
                            return last->cbCertEncoded == anchor->cbCertEncoded &&
                                   std::memcmp(last->pbCertEncoded, anchor->pbCertEncoded,
                                               last->cbCertEncoded) == 0;
                        });
        }
    }
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl{};
    ssl.cbSize = sizeof(ssl);
    ssl.dwAuthType = AUTHTYPE_SERVER;
    ssl.pwszServerName = host.data();
    CERT_CHAIN_POLICY_PARA policy{};
    policy.cbSize = sizeof(policy);
    policy.pvExtraPolicyPara = &ssl;
    constexpr DWORD issuerErrors = CERT_TRUST_IS_UNTRUSTED_ROOT | CERT_TRUST_IS_PARTIAL_CHAIN;
    if (exception && !(chain->TrustStatus.dwErrorStatus & ~issuerErrors))
        policy.dwFlags = CERT_CHAIN_POLICY_ALLOW_UNKNOWN_CA_FLAG;
    CERT_CHAIN_POLICY_STATUS status{};
    status.cbSize = sizeof(status);
    const bool ok = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &policy, &status) &&
                    !status.dwError;
    CertFreeCertificateChain(chain);
    return ok;
}
struct Credentials {
    CredHandle handle{};
    bool valid{};
    Credentials() {
        TLS_PARAMETERS tls{};
        tls.grbitDisabledProtocols =
            SP_PROT_SSL2_CLIENT | SP_PROT_SSL3_CLIENT | SP_PROT_TLS1_0_CLIENT | SP_PROT_TLS1_1_CLIENT;
        SCH_CREDENTIALS config{};
        config.dwVersion = SCH_CREDENTIALS_VERSION;
        config.dwFlags =
            SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
        config.cTlsParameters = 1;
        config.pTlsParameters = &tls;
        TimeStamp expiry{};
        valid = AcquireCredentialsHandleW(nullptr, const_cast<wchar_t *>(UNISP_NAME_W),
                                          SECPKG_CRED_OUTBOUND, nullptr, &config, nullptr, nullptr,
                                          &handle, &expiry) == SEC_E_OK;
    }
    ~Credentials() {
        if (valid)
            FreeCredentialsHandle(&handle);
    }
};
// Schannel's session cache is scoped to the credential handle and target name.
std::shared_ptr<Credentials> credentials(const TlsConfig &config) {
    if (config.sessionResumeId.empty())
        return std::make_shared<Credentials>();
    static std::mutex mutex;
    static std::map<std::pair<std::string, std::string>, std::weak_ptr<Credentials>> cache;
    std::lock_guard lock(mutex);
    std::erase_if(cache, [](auto &p) { return p.second.expired(); });
    auto &item = cache[{config.sessionResumeId, config.serverName}];
    auto result = item.lock();
    if (!result)
        item = result = std::make_shared<Credentials>();
    return result;
}
IoStep drain(Data &source, Buffer dst) {
    size_t n = std::min(source.size(), dst.size());
    std::copy_n(source.begin(), n, dst.begin());
    source.erase(source.begin(), source.begin() + n);
    return done(n);
}
class Schannel final : public TlsEngine {
    std::shared_ptr<Credentials> cred;
    CtxtHandle context{};
    SecPkgContext_StreamSizes sizes{};
    bool started{}, complete{}, closing{}, closed{};
    std::wstring host;
    TlsConfig config;
    Data incoming, outgoing, plain;
    Deadline verifyBy;
    std::future<bool> verified;
    static Error failure() { return fail(ErrorCode::TlsHandshakeFailed, "Schannel TLS error"); }
    void preserve(SecBuffer *buffers, size_t n) {
        size_t extra = 0;
        for (size_t i = 0; i < n; ++i)
            if (buffers[i].BufferType == SECBUFFER_EXTRA)
                extra = buffers[i].cbBuffer;
        incoming.erase(incoming.begin(), incoming.end() - std::min(extra, incoming.size()));
    }
    IoStep advance() {
        SecBuffer from[] = {{static_cast<ULONG>(incoming.size()), SECBUFFER_TOKEN, incoming.data()},
                            {0, SECBUFFER_EMPTY, nullptr}};
        SecBuffer to{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc in{SECBUFFER_VERSION, 2, from}, out{SECBUFFER_VERSION, 1, &to};
        // SEC_APPLICATION_PROTOCOLS contains a variable-length protocol list.
        // Exclude struct tail padding from both lengths.
        struct HttpAlpn {
            ULONG listsSize;
            SEC_APPLICATION_PROTOCOL_NEGOTIATION_EXT extension;
            USHORT listSize;
            unsigned char protocols[9];
        };
        constexpr ULONG length = offsetof(HttpAlpn, protocols) + 9;
        HttpAlpn http{length - sizeof(ULONG),
                      SecApplicationProtocolNegotiationExt_ALPN,
                      9,
                      {8, 'h', 't', 't', 'p', '/', '1', '.', '1'}};
        SecBuffer alpn{length, SECBUFFER_APPLICATION_PROTOCOLS, &http};
        SecBufferDesc protocols{SECBUFFER_VERSION, 1, &alpn};
        auto input = started && !closing ? &in : (!started && config.alpnHttp11 ? &protocols : nullptr);
        ULONG flags = ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_CONFIDENTIALITY | ISC_REQ_REPLAY_DETECT |
                      ISC_REQ_SEQUENCE_DETECT | ISC_REQ_STREAM | ISC_REQ_MANUAL_CRED_VALIDATION;
        ULONG attrs{};
        TimeStamp expiry{};
        auto code = InitializeSecurityContextW(&cred->handle, started ? &context : nullptr, host.data(),
                                               flags, 0, SECURITY_NATIVE_DREP, input, 0, &context, &out,
                                               &attrs, &expiry);
        if (to.pvBuffer) {
            auto p = static_cast<uint8_t *>(to.pvBuffer);
            outgoing.insert(outgoing.end(), p, p + to.cbBuffer);
            FreeContextBuffer(to.pvBuffer);
        }
        if (code == SEC_E_INCOMPLETE_MESSAGE)
            return blocked(WaitInterest::Read);
        if (code != SEC_E_OK && code != SEC_I_CONTINUE_NEEDED && code != SEC_I_CONTEXT_EXPIRED)
            return failed(failure());
        if (started && !closing)
            preserve(from, 2);
        started = true;
        if (closing) {
            closed = true;
            return done();
        }
        if (code == SEC_I_CONTEXT_EXPIRED)
            return failed(failure());
        if (code == SEC_I_CONTINUE_NEEDED)
            return incoming.empty() ? blocked(WaitInterest::Read) : done();
        PCCERT_CONTEXT peer = nullptr;
        if (QueryContextAttributesW(&context, SECPKG_ATTR_STREAM_SIZES, &sizes) != SEC_E_OK ||
            QueryContextAttributesW(&context, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &peer) != SEC_E_OK ||
            !peer)
            return failed(failure());
        Cert cert(peer, CertFreeCertificateContext);
        auto job = std::make_shared<std::packaged_task<bool()>>(
            [cert, cfg = config, name = host] { return verify(cert, cfg, name); });
        verified = job->get_future();
        verifyBy = Deadline::afterMs(std::clamp(config.verifyTimeoutMs, 1, 4000));
        if (!submitBackground([job] { (*job)(); }))
            return failed(failure());
        return blocked(WaitInterest::AsyncPending);
    }

  public:
    ~Schannel() override {
        if (started)
            DeleteSecurityContext(&context);
    }
    Error initClient(const TlsConfig &cfg) override {
        if (cred || cfg.serverName.empty() || !clean(cfg.serverName))
            return failure();
        config = cfg;
        int count =
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, cfg.serverName.c_str(), -1, nullptr, 0);
        if (count <= 1)
            return failure();
        host.resize(count);
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, cfg.serverName.c_str(), -1, host.data(),
                                count) != count)
            return failure();
        host.pop_back();
        cred = credentials(cfg);
        return cred->valid ? Error{} : fail(ErrorCode::TlsUnavailable, "Schannel unavailable");
    }
    IoStep handshakeStep() override {
        if (!cred || !cred->valid)
            return failed(failure());
        if (complete)
            return done();
        if (!verified.valid())
            return advance();
        if (verifyBy.expired())
            return failed(fail(ErrorCode::TimedOut, "Certificate verification timeout"));
        if (verified.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return blocked(WaitInterest::AsyncPending);
        if (!verified.get())
            return failed(fail(ErrorCode::TlsCertInvalid, "Certificate rejected"));
        complete = true;
        return done();
    }
    IoStep feedCiphertext(Bytes b) override {
        if (b.size() > 1048576 - incoming.size())
            return failed(failure());
        incoming.insert(incoming.end(), b.begin(), b.end());
        return done(b.size());
    }
    IoStep takeCiphertext(Buffer b) override { return drain(outgoing, b); }
    IoStep feedPlaintext(Bytes b) override {
        if (!complete)
            return handshakeStep();
        auto n = static_cast<ULONG>(std::min<size_t>(b.size(), sizes.cbMaximumMessage));
        Data record(sizes.cbHeader + n + sizes.cbTrailer);
        auto start = record.data();
        std::copy_n(b.data(), n, start + sizes.cbHeader);
        SecBuffer parts[] = {{sizes.cbHeader, SECBUFFER_STREAM_HEADER, start},
                             {n, SECBUFFER_DATA, start + sizes.cbHeader},
                             {sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, start + sizes.cbHeader + n},
                             {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc desc{SECBUFFER_VERSION, 4, parts};
        if (EncryptMessage(&context, 0, &desc, 0) != SEC_E_OK)
            return failed(failure());
        for (auto &part : parts)
            if (part.cbBuffer) {
                auto p = static_cast<uint8_t *>(part.pvBuffer);
                outgoing.insert(outgoing.end(), p, p + part.cbBuffer);
            }
        return done(n);
    }
    IoStep takePlaintext(Buffer b) override {
        if (!complete)
            return handshakeStep();
        if (!plain.empty())
            return drain(plain, b);
        if (incoming.empty())
            return blocked(WaitInterest::Read);
        SecBuffer parts[4] = {{static_cast<ULONG>(incoming.size()), SECBUFFER_DATA, incoming.data()}};
        SecBufferDesc desc{SECBUFFER_VERSION, 4, parts};
        auto code = DecryptMessage(&context, &desc, 0, nullptr);
        if (code == SEC_E_INCOMPLETE_MESSAGE)
            return blocked(WaitInterest::Read);
        if (code == SEC_I_CONTEXT_EXPIRED)
            return done(0, true);
        if (code != SEC_E_OK && code != SEC_I_RENEGOTIATE)
            return failed(failure());
        for (auto &part : parts)
            if (part.BufferType == SECBUFFER_DATA && part.cbBuffer) {
                auto p = static_cast<uint8_t *>(part.pvBuffer);
                plain.insert(plain.end(), p, p + part.cbBuffer);
            }
        preserve(parts, 4);
        if (code == SEC_I_RENEGOTIATE) {
            complete = false;
            return handshakeStep();
        }
        return drain(plain, b);
    }
    IoStep shutdown() override {
        if (!complete)
            return failed(failure());
        if (closed)
            return done();
        DWORD token = SCHANNEL_SHUTDOWN;
        SecBuffer msg{sizeof(token), SECBUFFER_TOKEN, &token};
        SecBufferDesc d{SECBUFFER_VERSION, 1, &msg};
        if (ApplyControlToken(&context, &d) != SEC_E_OK)
            return failed(failure());
        closing = true;
        return advance();
    }
    bool handshakeComplete() const noexcept override { return complete; }
    std::string negotiatedSummary() const override { return complete ? "Schannel TLS" : ""; }
};
} // namespace
std::unique_ptr<TlsEngine> makeTlsEngine(Transport *) { return std::make_unique<Schannel>(); }
} // namespace fractureget::net
