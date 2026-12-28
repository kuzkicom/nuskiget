// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
// Phase 0 Spike S0 (macOS): Empirically test Security.framework (SecureTransport SSLSetIOFuncs)
// AND Network.framework (nw_connection + nw_framer below TLS) on Apple Silicon macOS.

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <Network/Network.h>
#import <Security/Security.h>

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

struct PipePair {
    int fds[2]{-1, -1};
    PipePair() { (void)::socketpair(AF_UNIX, SOCK_STREAM, 0, fds); }
    ~PipePair() {
        if (fds[0] >= 0) ::close(fds[0]);
        if (fds[1] >= 0) ::close(fds[1]);
    }
};

struct CancelSocketCtx {
    int fd{-1};
    std::atomic<bool> cancel{false};
};

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

OSStatus stRead(SSLConnectionRef ref, void* data, size_t* len) {
    auto* ctx = static_cast<CancelSocketCtx*>(const_cast<void*>(ref));
    if (ctx->cancel.load(std::memory_order_acquire)) {
        *len = 0;
        return errSSLClosedAbort;
    }
    const ssize_t n = ::recv(ctx->fd, data, *len, 0);
    if (n > 0) {
        const bool partial = static_cast<size_t>(n) < *len;
        *len = static_cast<size_t>(n);
        return partial ? OSStatus{errSSLWouldBlock} : OSStatus{noErr};
    }
    *len = 0;
    if (n == 0) return errSSLClosedGraceful;
    if (errno == EAGAIN || errno == EWOULDBLOCK) return errSSLWouldBlock;
    return errSSLClosedAbort;
}

OSStatus stWrite(SSLConnectionRef ref, const void* data, size_t* len) {
    auto* ctx = static_cast<CancelSocketCtx*>(const_cast<void*>(ref));
    if (ctx->cancel.load(std::memory_order_acquire)) {
        *len = 0;
        return errSSLClosedAbort;
    }
    const ssize_t n = ::send(ctx->fd, data, *len, 0);
    if (n > 0) {
        const bool partial = static_cast<size_t>(n) < *len;
        *len = static_cast<size_t>(n);
        return partial ? OSStatus{errSSLWouldBlock} : OSStatus{noErr};
    }
    *len = 0;
    if (errno == EAGAIN || errno == EWOULDBLOCK) return errSSLWouldBlock;
    return errSSLClosedAbort;
}

bool probeSecureTransportApi() {
    PipePair pair;
    if (pair.fds[0] < 0) return false;
    ::fcntl(pair.fds[0], F_SETFL, O_NONBLOCK);
    CancelSocketCtx ctx{pair.fds[0], false};

    SSLContextRef ssl = SSLCreateContext(kCFAllocatorDefault, kSSLClientSide, kSSLStreamType);
    if (!ssl) {
        std::cout << "[S0] SecureTransport SSLCreateContext FAILED\n";
        return false;
    }
    OSStatus s1 = SSLSetIOFuncs(ssl, stRead, stWrite);
    OSStatus s2 = SSLSetConnection(ssl, &ctx);
    OSStatus s3 = SSLSetPeerDomainName(ssl, "example.com", std::strlen("example.com"));
    OSStatus s4 = SSLSetProtocolVersionMin(ssl, kTLSProtocol12);
    OSStatus s5 = SSLSetProtocolVersionMax(ssl, kTLSProtocol13);
    OSStatus s6 = SSLSetSessionOption(ssl, kSSLSessionOptionBreakOnServerAuth, true);
    const char* peerId = "ftps-reuse-test";
    OSStatus s7 = SSLSetPeerID(ssl, peerId, std::strlen(peerId));

    // Measure cancel latency on stalled handshake
    const auto t0 = std::chrono::steady_clock::now();
    OSStatus hs1 = SSLHandshake(ssl); // expect errSSLWouldBlock (sends ClientHello)
    ctx.cancel.store(true, std::memory_order_release);
    OSStatus hs2 = SSLHandshake(ssl); // must abort immediately
    const double cancelMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    std::cout << "[S0] SecureTransport setup: io=" << s1 << " conn=" << s2 << " sni=" << s3
              << " min12=" << s4 << " max13=" << s5 << " breakAuth=" << s6 << " peerId=" << s7
              << " hs1=" << hs1 << " hs2_abort=" << hs2 << " cancel_ms=" << cancelMs << "\n";
    CFRelease(ssl);
    return (s1 == noErr && s2 == noErr && s3 == noErr && s4 == noErr && s6 == noErr &&
            hs2 == errSSLClosedAbort && cancelMs < 100.0);
}
#pragma clang diagnostic pop

bool probeNetworkFrameworkCancel() {
    // Open a stalling loopback listener that never writes back
    int srv = ::socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(srv);
        return false;
    }
    ::listen(srv, 4);
    socklen_t alen = sizeof(addr);
    ::getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &alen);
    const std::string portStr = std::to_string(ntohs(addr.sin_port));

    // Test nw_framer placed BELOW nw_protocol_tls (prepend puts protocol on top,
    // append puts protocol below TLS in application stack — verify empirically!)
    nw_protocol_definition_t framerDef = nw_framer_create_definition(
        "fg-proxy-probe", NW_FRAMER_CREATE_FLAGS_DEFAULT,
        ^nw_framer_start_result_t(nw_framer_t framer) {
            nw_framer_set_input_handler(framer, ^size_t(nw_framer_t f) {
                nw_framer_pass_through_input(f);
                return 0;
            });
            nw_framer_set_output_handler(framer, ^(nw_framer_t f, nw_framer_message_t, size_t len, bool) {
                nw_framer_write_output_no_copy(f, len);
                nw_framer_pass_through_output(f);
            });
            // Send synthetic CONNECT-style preface before TLS ClientHello
            const char* preface = "PROBE\r\n";
            nw_framer_write_output(framer, reinterpret_cast<const uint8_t*>(preface), 7);
            nw_framer_mark_ready(framer);
            return nw_framer_start_result_ready;
        });

    // Start with plain TCP, prepend custom proxy/STARTTLS framer FIRST, then prepend TLS ON TOP!
    nw_parameters_t params = nw_parameters_create_secure_tcp(
        NW_PARAMETERS_DISABLE_PROTOCOL, NW_PARAMETERS_DEFAULT_CONFIGURATION);

    nw_protocol_stack_t stack = nw_parameters_copy_default_protocol_stack(params);
    nw_protocol_options_t framerOpts = nw_framer_create_options(framerDef);
    nw_protocol_stack_prepend_application_protocol(stack, framerOpts);
    nw_release(framerOpts);

    nw_protocol_options_t tlsOpts = nw_tls_create_options();
    sec_protocol_options_t sec = nw_tls_copy_sec_protocol_options(tlsOpts);
    sec_protocol_options_set_min_tls_protocol_version(sec, tls_protocol_version_TLSv12);
    sec_protocol_options_set_tls_server_name(sec, "example.com");
    nw_release(sec);
    nw_protocol_stack_prepend_application_protocol(stack, tlsOpts);
    nw_release(tlsOpts);
    nw_release(stack);

    nw_endpoint_t ep = nw_endpoint_create_host("127.0.0.1", portStr.c_str());
    nw_connection_t conn = nw_connection_create(ep, params);
    dispatch_queue_t q = dispatch_queue_create("fg.spike.s0", DISPATCH_QUEUE_SERIAL);
    nw_connection_set_queue(conn, q);

    dispatch_semaphore_t cancelledSem = dispatch_semaphore_create(0);
    nw_connection_set_state_changed_handler(conn, ^(nw_connection_state_t state, nw_error_t) {
        if (state == nw_connection_state_cancelled) {
            dispatch_semaphore_signal(cancelledSem);
        }
    });

    nw_connection_start(conn);
    int acc = ::accept(srv, nullptr, nullptr);
    char firstBytes[16]{};
    ssize_t got = 0;
    if (acc >= 0) {
        timeval tv{1, 0};
        ::setsockopt(acc, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        got = ::recv(acc, firstBytes, sizeof(firstBytes), 0);
    }
    const bool prefaceBeforeTls = (got >= 5 && std::memcmp(firstBytes, "PROBE", 5) == 0);
    const bool tlsRecordFirst = (got >= 3 && static_cast<unsigned char>(firstBytes[0]) == 0x16);

    const auto t0 = std::chrono::steady_clock::now();
    nw_connection_cancel(conn);
    const long waitRc =
        dispatch_semaphore_wait(cancelledSem, dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC));
    const double cancelMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    std::cout << "[S0] Network.framework append framer: got=" << got
              << " prefaceBeforeTls=" << prefaceBeforeTls << " tlsRecordFirst=" << tlsRecordFirst
              << " cancel_ok=" << (waitRc == 0) << " cancel_ms=" << cancelMs << "\n";

    if (acc >= 0) ::close(acc);
    ::close(srv);
    nw_release(conn);
    nw_release(ep);
    nw_release(params);
    nw_release(framerDef);
    return (waitRc == 0 && cancelMs < 100.0);
}

} // namespace

int main() {
    const bool stOk = probeSecureTransportApi();
    const bool nwOk = probeNetworkFrameworkCancel();
    std::cout << "[S0] Summary: SecureTransport=" << stOk << " NetworkFramework=" << nwOk << "\n";
    return (stOk && nwOk) ? 0 : 1;
}
