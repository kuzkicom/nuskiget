// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "dns_resolver.h"
#include "ftp_client.h"
#include "html_link_parser.h"
#include "http_client.h"
#include "http_auth.h"
#include "http_response.h"
#include "tls_stream.h"
#include <bit>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <nuski/core/crypto.h>
#include <thread>
#include <utility>
#ifdef __linux__
#include <dlfcn.h>
#endif
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <csignal>
#include <sys/socket.h>
#include <unistd.h>
#endif
using namespace fractureget;
using namespace fractureget::net;
namespace {
// The loopback server must finish before its captured fixtures are destroyed.
// Older Apple libc++ versions do not provide std::jthread.
struct ServerThread {
    std::thread worker;
    template <class F>
    explicit ServerThread(F&& fn) : worker(std::forward<F>(fn)) {}
    ~ServerThread() { worker.join(); }
};

#define CHECK(x)                                                                                       \
    do {                                                                                               \
        if (!(x)) {                                                                                    \
            std::cerr << "Failed at line " << __LINE__ << ": " << #x << std::endl;                     \
            std::abort();                                                                              \
        }                                                                                              \
    } while (false)
#ifdef _WIN32
using Socket = SOCKET;
using Length = int;
void dispose(Socket fd) { closesocket(fd); }
#else
using Socket = int;
using Length = socklen_t;
void dispose(Socket fd) { close(fd); }
#endif
struct Peer {
    Socket fd;
    explicit Peer(Socket f) : fd(f) {
#ifndef _WIN32
        if (f == -1)
            std::perror("Loopback socket");
#endif
        CHECK(f != static_cast<Socket>(-1));
    }
    Peer(const Peer &) = delete;
    ~Peer() { dispose(fd); }
    std::string read(size_t count) {
        std::string data(count, '\0');
        for (size_t i = 0; i < count;) {
            auto n = recv(fd, data.data() + i, static_cast<int>(count - i), 0);
            CHECK(n > 0);
            i += n;
        }
        return data;
    }
    std::string until(std::string_view end = "\r\n") {
        std::string line;
        while (!line.ends_with(end)) {
            CHECK(line.size() < 65536);
            line += read(1);
        }
        return line;
    }
    void sendText(std::string_view text) {
        while (!text.empty()) {
            auto n = send(fd, text.data(), static_cast<int>(text.size()), 0);
            CHECK(n > 0);
            text.remove_prefix(n);
        }
    }
};
struct Listener {
    Peer listener{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    uint16_t port{};
    Listener() {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        auto addr = reinterpret_cast<sockaddr *>(&a);
        Length length = sizeof(a);
        CHECK(bind(listener.fd, addr, length) == 0);
        CHECK(getsockname(listener.fd, addr, &length) == 0);
        port = ntohs(a.sin_port);
        CHECK(listen(listener.fd, 8) == 0);
    }
    Peer next() { return Peer(accept(listener.fd, nullptr, nullptr)); }
    std::string url() { return "http://127.0.0.1:" + std::to_string(port) + "/file"; }
};
Operation operation() { return {nullptr, Deadline::afterMs(3000)}; }
Sink collect(std::string &result) {
    return [&](Bytes data) -> Error {
        result.append(reinterpret_cast<const char *>(data.data()), data.size());
        return {};
    };
}
constexpr std::string_view hintsAndChunks = "103 Hints\r\nLink: </style.css>\r\n\r\n"
                                            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                                            "2 \t;foo=1\r\nab\r\n3\r\ncde\r\n0\r\nX-T: x\r\n\r\n";

// Exercise the same response reader with deterministic transport fragmentation.
class RecordedResponse final : public Transport {
    std::string_view input;
    size_t fragment;

  public:
    RecordedResponse(std::string_view wire, size_t limit) : input(wire), fragment(limit) {}
    IoStep read(Buffer buffer) override {
        auto n = std::min({input.size(), buffer.size(), fragment});
        std::copy_n(input.begin(), n, buffer.begin());
        input.remove_prefix(n);
        return done(n, n == 0);
    }
    IoStep write(Bytes) override { std::abort(); }
    IoStep shutdownWrite() override { std::abort(); }
    void close() noexcept override {}
    void cancel() noexcept override {}
    intptr_t nativeHandle() const noexcept override { return -1; }
    std::string peerIp() const override { return {}; }
    Error wait(WaitInterest, Operation) override { std::abort(); }
};
void httpFraming() {
    std::string data;
    HttpRequest req;
    auto parse = [&](const std::string &response, size_t fragment = 16384) {
        data.clear();
        RecordedResponse stream(response, fragment);
        return http::readResponse(stream, req, collect(data), operation(), false);
    };
    for (auto fragment : {1, 2, 13, 16384}) {
        auto reply = parse("HTTP/1.1 " + std::string(hintsAndChunks), fragment);
        CHECK(reply && reply.value().response.status == 200 && data == "abcde");
    }
    auto future = parse("HTTP/1.1 503 Busy\r\nRetry-After: Fri, 01 Jan 2100 00:00:00 GMT\r\n\r\n");
    CHECK(future && future.value().response.retryAfter == 60);
    auto past = parse("HTTP/1.1 429 Slow\r\nRetry-After: Sun, 06 Nov 1994 08:49:37 GMT\r\n\r\n");
    CHECK(past && past.value().response.retryAfter == 0);
    auto invalid = parse("HTTP/1.1 429 Slow\r\nRetry-After: Wed, 31 Dec 1969 23:59:59 GMT\r\n\r\n");
    CHECK(invalid && !invalid.value().response.retryAfter);
    auto challenge = parse("HTTP/1.1 401 Auth\r\nWWW-Authenticate: Digest realm=\"a,b\", nonce=n, "
                           "algorithm=SHA-256, qop=\"auth-int\", Basic realm=b\r\n"
                           "WWW-Authenticate: Digest realm=d, nonce=n, algorithm=MD5\r\n\r\n");
    CHECK(challenge && challenge.value().challenge.starts_with("Digest realm=d"));
    auto preferred = parse("HTTP/1.1 401 Auth\r\nWWW-Authenticate: Basic realm=b, "
                           "Digest realm=\"a,b\", nonce=n, algorithm=SHA-256, qop=\"auth,auth-int\"\r\n"
                           "WWW-Authenticate: Digest realm=d, nonce=n, algorithm=MD5\r\n\r\n");
    CHECK(preferred && preferred.value().challenge.starts_with("Digest realm=\"a,b\""));
    auto malformed = parse("HTTP/1.1 103 Hints\r\n\r\n200 OK\r\n\r\nabcde");
    CHECK(!malformed && malformed.error().code == ErrorCode::ProtocolError && data.empty());
    CHECK(!parse("HTTP/1.1 103 Hints\r\n\r\n"));
    CHECK(!parse("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nA\r\n0\r\n"
                 "Content-Length: 1\r\n\r\n"));
    std::string fields = "HTTP/1.1 200 OK\r\n";
    for (int i = 0; i < 100; ++i)
        fields += "X: a\r\n";
    CHECK(parse(fields + "\r\n"));
    CHECK(!parse(fields + "X: a\r\n\r\n"));
    std::string large = "HTTP/1.1 200 OK\r\nX: ";
    large.resize(65536 - 4, 'a');
    CHECK(parse(large + "\r\n\r\n"));
    CHECK(!parse(large + "a\r\n\r\n"));
    req.begin = 2;
    req.end = 6;
    auto range = parse("HTTP/1.1 206 Partial\r\nContent-Range: bytes 2-5/10\r\n\r\ncdef", 1);
    CHECK(range && range.value().response.size == 10 && data == "cdef");
    CHECK(!parse("HTTP/1.1 206 Partial\r\nContent-Range: bytes 2-5/10\r\n\r\ncdefg"));
    CHECK(data == "cdef");
    CHECK(!parse("HTTP/1.1 416 Out\r\nContent-Range: bytes 2-5/10\r\n\r\n"));
    auto ignored = parse("HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nx");
    CHECK(!ignored && ignored.error().code == ErrorCode::NotResumable && data.empty());
}
void httpLoopback() {
    Listener server, other;
    ServerThread thread([&] {
        auto reply = [&](std::string_view response) {
            auto peer = server.next();
            auto request = peer.until("\r\n\r\n");
            CHECK(request.find("Accept-Encoding: identity\r\n") != request.npos);
            peer.sendText("HTTP/1.1 " + std::string(response));
            return request;
        };
        auto probe = reply("206 Partial\r\nContent-Range: bytes 0-0/10\r\nContent-Length: 1\r\n\r\na");
        CHECK(probe.find("Range: bytes=0-0\r\n") != probe.npos);
        auto range = reply(
            "206 Partial\r\nContent-Range: bytes 2-5/10\r\nContent-Length: 4\r\nContent-Disposition: "
            "attachment; filename=old; filename*=UTF-8'en'new%20file.zip\r\n\r\ncdef");
        CHECK(range.find("Range: bytes=2-5\r\n") != range.npos);
        CHECK(range.find("If-Range: tag") != range.npos);
        reply("200 OK\r\nContent-Length: 1\r\n\r\nx");
        reply("206 Partial\r\nContent-Range: bytes 3-6/10\r\nContent-Length: 4\r\n\r\nxxxx");
        reply("206 Partial\r\nContent-Range: bytes 2-5/10\r\nTransfer-Encoding: "
              "chunked\r\n\r\n5\r\nxxxxx\r\n0\r\n\r\n");
        reply("416 Out\r\nContent-Range: bytes */2\r\n\r\n");
        reply(hintsAndChunks);
        reply("200 OK\r\nContent-Length: 10\r\n\r\nshort");
        reply("200 OK\r\nContent-Length: 1\r\nTransfer-Encoding: chunked\r\n\r\n");
        reply("429 Slow\r\nRetry-After: 120\r\n\r\n");
        auto head = reply("304 Same\r\nETag: tag\r\n\r\n");
        CHECK(head.starts_with("HEAD /file ") && head.find("If-None-Match: tag") != head.npos);
        auto first = reply("302 Found\r\nLocation: /second\r\n\r\n");
        CHECK(first.find("Authorization: Bearer secret") != first.npos);
        auto redirect = reply("301 Moved\r\nLocation: " + other.url() + "\r\n\r\n");
        CHECK(redirect.starts_with("GET /second ") && redirect.find("Cookie: secret") != redirect.npos);
        auto peer = other.next();
        auto last = peer.until("\r\n\r\n");
        CHECK(last.find("Cookie:") == last.npos && last.find("Authorization:") == last.npos);
        peer.sendText("HTTP/1.1 200 OK\r\n\r\nend");
    });
    HttpRequest req;
    req.url = server.url();
    auto probe = HttpClient::probe(req, operation());
    CHECK(probe && probe.value().size == 10 && probe.value().resume == ResumeSupport::Supported);
    req.begin = 2;
    req.end = 6;
    req.ifRange = "tag";
    std::string data;
    auto get = [&] { return HttpClient::fetch(req, collect(data), operation()); };
    auto r = get();
    CHECK(r && r.value().filename == "new file.zip" && data == "cdef");
    data.clear();
    auto ignored = get();
    CHECK(!ignored && ignored.error().code == ErrorCode::NotResumable && data.empty());
    CHECK(!get() && data.empty());
    CHECK(!get() && data.empty());
    auto bad = get();
    CHECK(bad && bad.value().status == 416 && bad.value().size == 2);
    req.begin.reset();
    req.end.reset();
    CHECK(get() && data == "abcde");
    CHECK(!get());
    CHECK(!get());
    auto slow = get();
    CHECK(slow && slow.value().retryAfter == 60);
    req.ifNoneMatch = "tag";
    auto head = HttpClient::head(req, operation());
    CHECK(head && head.value().status == 304);
    req.authorization = "Bearer secret";
    req.cookie = "secret";
    req.log = [](LogCategory, std::string_view s) { CHECK(s.find("secret") == s.npos); };
    data.clear();
    CHECK(get() && data == "end");
}
void redirectLimit() {
    Listener server;
    ServerThread thread([&] {
        for (int i = 0; i < 11; ++i) {
            auto peer = server.next();
            peer.until("\r\n\r\n");
            peer.sendText("HTTP/1.1 302 Found\r\nLocation: /again\r\n\r\n");
        }
    });
    HttpRequest req;
    req.url = server.url();
    auto r = HttpClient::fetch(req, {}, operation());
    CHECK(!r && r.error().code == ErrorCode::ProtocolError);
}
void auth() {
    Listener server;
    ServerThread thread([&] {
        for (auto algorithm : {"Basic", "MD5", "SHA-256"}) {
            auto first = server.next();
            first.until("\r\n\r\n");
            std::string type = algorithm;
            auto challenge = type == "Basic" ? std::string("Basic realm=\"test\"")
                                             : "Digest realm=\"test\", nonce=\"n\", algorithm=" + type +
                                                   (type == "MD5" ? "" : ", qop=\"auth\"");
            if (type == "SHA-256")
                challenge += "\r\nWWW-Authenticate: Digest realm=test, nonce=n, algorithm=MD5";
            if (type != "Basic")
                challenge += "\r\nWWW-Authenticate: Basic realm=test";
            challenge += "\r\nWWW-Authenticate: Digest realm=test, nonce=n, algorithm=unsupported";
            first.sendText("HTTP/1.1 401 Auth\r\nWWW-Authenticate: " + challenge +
                           "\r\nContent-Length: 0\r\n\r\n");
            auto second = server.next();
            auto h = second.until("\r\n\r\n");
            if (type == "Basic")
                CHECK(h.find("Authorization: Basic dTpw\r\n") != h.npos);
            else {
                CHECK(h.find("Authorization: Digest username=\"u\"") != h.npos);
                if (type == "SHA-256") {
                    auto p = h.find("cnonce=\"");
                    CHECK(p != h.npos);
                    p += 8;
                    auto c = h.substr(p, h.find('"', p) - p);
                    using nuski::core::sha256Hex;
                    auto digest = sha256Hex(sha256Hex("u:test:p") + ":n:00000001:" + c +
                                            ":auth:" + sha256Hex("GET:/file"));
                    CHECK(h.find("response=\"" + digest + "\"") != h.npos);
                } else
                    CHECK(h.find("response=\"a3f996a0b6d9e3d6d14888d093313c27\"") != h.npos);
            }
            second.sendText("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
        }
    });
    HttpRequest req;
    req.url = server.url();
    req.username = "u";
    req.password = "p";
    for (int i = 0; i < 3; ++i) {
        auto r = HttpClient::fetch(req, {}, operation());
        CHECK(r && r.value().status == 200);
    }
}
void proxies() {
    Listener server;
    ServerThread thread([&] {
        auto http = server.next();
        auto h = http.until("\r\n\r\n");
        CHECK(h.starts_with("CONNECT remote.test:443 HTTP/1.1"));
        CHECK(h.find("Proxy-Authorization: Basic dTpw") != h.npos &&
              h.find("Pragma: no-cache") != h.npos);
        http.sendText("HTTP/1.1 200 Connected\r\n\r\n!");
        auto v4 = server.next();
        CHECK(v4.read(8) == std::string("\4\1\1\xbb\0\0\0\1", 8));
        CHECK(v4.read(2) == std::string("u\0", 2));
        CHECK(v4.read(12) == std::string("remote.test\0", 12));
        v4.sendText(std::string_view("\0\x5a\0\0\0\0\0\0!", 9));
        auto v5 = server.next();
        CHECK(v5.read(3) == "\5\1\2");
        v5.sendText("\5\2");
        CHECK(v5.read(5) == "\1\1u\1p");
        v5.sendText(std::string_view("\1\0", 2));
        CHECK(v5.read(18) == std::string("\5\1\0\3\x0bremote.test\1\xbb", 18));
        v5.sendText(std::string_view("\5\0\0\3\1x\1\1!", 9));
    });
    Proxy p;
    p.profile.host = "127.0.0.1";
    p.profile.port = server.port;
    p.profile.noCache = true;
    p.profile.authenticate = true;
    p.profile.username = "u";
    p.password = "p";
    for (auto type : {ProxyType::Http, ProxyType::Socks4a, ProxyType::Socks5}) {
        p.profile.type = type;
        auto r = ProxyTunnel::open("remote.test", 443, p, operation());
        CHECK(r);
        uint8_t b{};
        auto n = receive(*r.value(), {&b, 1}, operation());
        CHECK(n && n.value() == 1 && b == '!');
    }
}
void cancellation(bool byToken) {
    CancelToken token;
    Listener server;
    auto s = DnsResolver::connect("127.0.0.1", server.port, operation());
    CHECK(s);
    auto peer = server.next();
    std::promise<void> waiting;
    auto result = std::async(std::launch::async, [&] {
        uint8_t b{};
        waiting.set_value();
        return receive(*s.value(), {&b, 1}, {byToken ? &token : nullptr, Deadline::afterMs(3000)});
    });
    waiting.get_future().wait();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    auto start = Deadline::Clock::now();
    if (byToken)
        token.cancel();
    else
        s.value()->cancel();
    auto r = result.get();
    CHECK(!r && r.error().code == ErrorCode::Cancelled);
    CHECK(Deadline::Clock::now() - start < std::chrono::milliseconds(100));
}
void socketArguments() {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    auto missing = SocketStream::start(nullptr, sizeof(address));
    CHECK(!missing && missing.error().code == ErrorCode::InvalidArgument);
    auto truncated = SocketStream::start(reinterpret_cast<sockaddr *>(&address), 1);
    CHECK(!truncated && truncated.error().code == ErrorCode::InvalidArgument);
    auto invalid = SocketWaiter::waitAny({}, WaitInterest::Read, operation());
    CHECK(!invalid && invalid.error().code == ErrorCode::InvalidArgument);
}
void ftp() {
    Listener server;
    ServerThread thread([&] {
        for (int i = 0; i < 4; ++i) {
            auto control = server.next();
            control.sendText("220-Welcome\r\nbanner\r\n220 Ready\r\n");
            auto answer = [&](std::string cmd, std::string response) {
                CHECK(control.until() == cmd + "\r\n");
                control.sendText(response + "\r\n");
            };
            answer("USER anonymous", "331 Password");
            answer("PASS test@example.test", "230 OK");
            answer("FEAT", "211-Features\r\n REST STREAM\r\n211 End");
            answer("TYPE I", "200 OK");
            if (i != 1) {
                answer("SIZE /x", "213 10");
                answer("MDTM /x", "213 20260101000000");
            }
            Listener data;
            if (i != 1) {
                answer("EPSV", "500 Nope");
                answer("PASV", "227 (127,0,0,2," + std::to_string(data.port / 256) + "," +
                                   std::to_string(data.port % 256) + ")");
                if (!i || i == 3)
                    answer("REST 2", "350 OK");
                answer("RETR /x", "150 Data");
            } else {
                answer("EPSV", "229 (|||" + std::to_string(data.port) + "|)");
                answer("LIST /x", "150 Data");
            }
            {
                auto peer = data.next();
                peer.sendText(
                    i == 1
                        ? "-rw-r--r-- 1 aa bb 42 Jan 01 12:00 file a\r\n12-31-25  09:45AM <DIR> sub\r\n"
                        : "23456789");
            }
            if (i == 3) {
                control.sendText("426 aborted\r\n");
                // Keep the connection open until the client closes it. No ABOR
                // was sent, so there is no second reply to wait for.
                char c{};
                CHECK(recv(control.fd, &c, 1, 0) == 0);
            } else
                control.sendText(i ? "226 OK\r\n" : "426 aborted\r\n226 OK\r\n");
        }
    });
    FtpRequest req;
    req.host = "127.0.0.1";
    req.port = server.port;
    req.path = "/x";
    req.begin = 2;
    req.end = 6;
    req.anonymousEmail = "test@example.test";
    std::string data;
    auto info = FtpClient::fetch(req, collect(data), operation());
    CHECK(info && data == "2345" && info.value().size == 10 &&
          info.value().modified == "20260101000000");
    auto list = FtpClient::list(req, operation());
    req.begin = 0;
    req.end.reset();
    auto shortFile = FtpClient::fetch(req, {}, operation());
    CHECK(!shortFile && shortFile.error().code == ErrorCode::ProtocolError);
    req.begin = 2;
    req.end = 6;
    data.clear();
    auto bounded = FtpClient::fetch(req, collect(data), operation());
    CHECK(bounded && data == "2345");
    CHECK(list && list.value().size() == 2 && list.value()[0].name == "file a" &&
          list.value()[1].directory);
}
void ftpProxies() {
    for (auto type : {ProxyType::FtpUserAtHost, ProxyType::FtpOpenHost, ProxyType::FtpSiteHost}) {
        Listener server;
        ServerThread thread([&] {
            auto control = server.next();
            control.sendText("220 Proxy\r\n");
            auto answer = [&](std::string cmd, std::string response) {
                CHECK(control.until() == cmd + "\r\n");
                control.sendText(response + "\r\n");
            };
            answer("USER gateway", "331 Password");
            answer("PASS gateway-pass", "230 OK");
            if (type == ProxyType::FtpOpenHost)
                answer("OPEN origin.test:2121", "220 Ready");
            if (type == ProxyType::FtpSiteHost)
                answer("SITE origin.test:2121", "200 Ready");
            answer(type == ProxyType::FtpUserAtHost ? "USER u@origin.test:2121" : "USER u",
                   "331 Password");
            answer("PASS p", "230 OK");
            answer("FEAT", "500 Unsupported");
            answer("TYPE A", "200 OK");
            answer("SIZE /x", "213 42");
            answer("MDTM /x", "213 20260101000000");
        });
        FtpRequest req;
        req.host = "origin.test";
        req.port = 2121;
        req.path = "/x";
        req.username = "u";
        req.password = "p";
        req.ascii = true;
        req.proxy.profile.type = type;
        req.proxy.profile.host = "127.0.0.1";
        req.proxy.profile.port = server.port;
        req.proxy.profile.authenticate = true;
        req.proxy.profile.username = "gateway";
        req.proxy.password = "gateway-pass";
        auto result = FtpClient::probe(req, operation());
        CHECK(result && result.value().size == 42);
    }
}
void recursiveListings() {
    for (bool fallback : {false, true}) {
        Listener server;
        ServerThread thread([&] {
            auto control = server.next();
            auto answer = [&](std::string cmd, std::string response) {
                CHECK(control.until() == cmd + "\r\n");
                control.sendText(response + "\r\n");
            };
            control.sendText("220 Ready\r\n");
            answer("USER anonymous", "230 OK");
            answer("FEAT", "211-Features\r\n MLST type*;size*;\r\n211 End");
            answer("TYPE I", "200 OK");
            auto listing = [&](std::string cmd, std::string_view text) {
                Listener port;
                answer("EPSV", "229 (|||" + std::to_string(port.port) + "|)");
                if (text.empty()) {
                    auto unused = port.next();
                    answer(cmd, "502 Unsupported");
                    return;
                }
                answer(cmd, "150 Data");
                port.next().sendText(text);
                control.sendText("226 OK\r\n");
            };
            if (fallback) {
                listing("MLSD /root", {});
                listing("LIST /root", "drwxr-xr-x 1 u g 0 Jan 01 12:34 sub\r\n");
                listing("LIST /root/sub", "12-31-25 09:45AM 12 item\r\n");
            } else {
                listing("MLSD /root", "type=cdir; .\r\ntype=pdir; ..\r\ntype=dir; sub\r\n");
                listing("MLSD /root/sub", "type=file;size=12; item\r\n");
            }
        });
        FtpRequest req;
        req.host = "127.0.0.1";
        req.port = server.port;
        req.path = "/root";
        auto list = FtpClient::list(req, operation(), true);
        CHECK(list && list.value().size() == 2 && list.value()[0].directory);
        CHECK(list.value()[1].path == "/root/sub/item" && list.value()[1].size == 12);
    }
}
void entries() {
    auto entry = FtpClient::parseEntry("type=file;size=12;modify=20260101; item");
    CHECK(entry && entry->size == 12 && entry->name == "item");
    CHECK(!FtpClient::parseEntry("type=dir; ../unsafe"));
}
void html() {
    auto links = HtmlLinkParser::links(
        R"(<BASE href="../dir/"><a HREF='f.zip?x=a&amp;y=b'>x</a><img src=i.jpg><audio src=a><video src=v><source src=s><script><a href=x></script><!--<img src=foo>-->)",
        "https://example.test/d/p");
    CHECK(links.size() == 5 && links[0] == "https://example.test/dir/f.zip?x=a&y=b");
    auto image = HtmlLinkParser::links("<img src=i.jpg/>", "http://example.test/");
    CHECK(image.size() == 1 && image[0] == "http://example.test/i.jpg");
    auto table = HtmlLinkParser::autoindex(
        "<TR><TD><A HREF='one'>one</A></TD>\n<TD>2026-01-02 03:04</TD>\n<TD>123</TD></TR>"
        "<tr class='file'>\n<td>\n<a href='two'>two</a>\n</td>\n<td>456 B</td>\n"
        "<td><time>2026-03-04 05:06</time></td>\n</tr>",
        "http://example.test/");
    CHECK(table.size() == 2 && table[0].size == 123 && table[0].modified == "2026-01-02 03:04");
    CHECK(table[1].size == 456 && table[1].modified == "2026-03-04 05:06");
    auto filtered =
        HtmlLinkParser::links("<a href='//other.test/x.zip'><a href='X.ZIP'><img src='i.jpg'>",
                              "http://example.test/", {"example.test", {"zip"}});
    CHECK(filtered.size() == 1 && filtered[0] == "http://example.test/X.ZIP");
    auto index =
        HtmlLinkParser::autoindex("<a href='../'>Up</a>\n<a href='dir/'>dir</a>\n<a href='a%20b'>a "
                                  "b</a> 2025-01-01 42\n<a href='%2fetc'>skip</a>",
                                  "http://example.test/index/");
    CHECK(index.size() == 2 && index[0].directory && index[1].name == "a b" && index[1].size == 42);
}
#ifdef __linux__
// Synthetic P-256 test fixtures, valid 2020-2120. Only the throwaway
// loopback leaf key is included. The issuer is deliberately second.
constexpr char anchors[] = R"pem(-----BEGIN CERTIFICATE-----
MIIBUjCB+aADAgECAgEDMAoGCCqGSM49BAMCMBgxFjAUBgNVBAMMDU90aGVyIHRl
c3QgQ0EwIBcNMjAwMTAxMDAwMDAwWhgPMjEyMDAxMDEwMDAwMDBaMBgxFjAUBgNV
BAMMDU90aGVyIHRlc3QgQ0EwWTATBgcqhkjOPQIBBggqhkjOPQMBBwNCAAQfmw3c
DzBt+Z5kubJl4IBP4WI5C37ncKTmUIyJuxfbaWmz3Cc0p8RWyP4X5Rs7HBGClaBj
bhCulaDvGbTfB6deozIwMDAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQWBBTg7kiw
8/MVN3p16B3livcipce3PzAKBggqhkjOPQQDAgNIADBFAiEA76RXSmlBZeyGEvJz
mnQ7o5JU0Ok9RGp0fNOKuaO/9vcCIEI1mrSrdEEvcvBapE/KVtc5FnCywP4Dqak9
D3OFoLrM
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIIBVzCB/6ADAgECAgEBMAoGCCqGSM49BAMCMBsxGTAXBgNVBAMMEExvb3BiYWNr
IHRlc3QgQ0EwIBcNMjAwMTAxMDAwMDAwWhgPMjEyMDAxMDEwMDAwMDBaMBsxGTAX
BgNVBAMMEExvb3BiYWNrIHRlc3QgQ0EwWTATBgcqhkjOPQIBBggqhkjOPQMBBwNC
AAT2AX2F6xziePOnUh9XKC8VSw9eWrriBOKDzYw0SYLouPo8tI/2Xc04mv04qQK6
HqSvjZev6wkccRl86xdZccrhozIwMDAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQW
BBSdChEShScBfuoFUJydcNES/DPZGjAKBggqhkjOPQQDAgNHADBEAiACpDsYGqDY
+fqG/Nc+1MmfAYhA4J6JaZtybtUtjFWpIAIgAnIykcZtk0OF6T9nZjH9sYBWpLKI
Y4vWYbtq8BQ2Rx4=
-----END CERTIFICATE-----
)pem";
constexpr char leafPem[] = R"pem(-----BEGIN CERTIFICATE-----
MIIBgTCCASagAwIBAgIBAjAKBggqhkjOPQQDAjAbMRkwFwYDVQQDDBBMb29wYmFj
ayB0ZXN0IENBMCAXDTIwMDEwMTAwMDAwMFoYDzIxMjAwMTAxMDAwMDAwWjAUMRIw
EAYDVQQDDAlsb2NhbGhvc3QwWTATBgcqhkjOPQIBBggqhkjOPQMBBwNCAASZ9qxl
Nh+shbvPV19+sxi0mxh67q9ckh3nz+K1bavUzUCqRD//47aNGqhoyppUXXt4NhkO
JgmgW9R0WNbQgRHFo2AwXjAMBgNVHRMBAf8EAjAAMB0GA1UdDgQWBBRu48xuwAR0
TGDHrdYHDpg0k5yzHDAaBgNVHREEEzARgglsb2NhbGhvc3SHBH8AAAEwEwYDVR0l
BAwwCgYIKwYBBQUHAwEwCgYIKoZIzj0EAwIDSQAwRgIhAMhb1fmkTeqIe+P2ykaq
NgC1F8z3xZ3SaLfanWEja9O/AiEApDjagr0wGX5lXLRG8PTWSxr3rE6x47PJQ14n
9IW7hdo=
-----END CERTIFICATE-----
)pem";
constexpr char keyPem[] = R"pem(-----BEGIN PRIVATE KEY-----
MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgTU4+TcmUQHVYYUE3
zQLAT6Eg18rK1y+O7sXSIjQXDyOhRANCAASZ9qxlNh+shbvPV19+sxi0mxh67q9c
kh3nz+K1bavUzUCqRD//47aNGqhoyppUXXt4NhkOJgmgW9R0WNbQgRHF
-----END PRIVATE KEY-----
)pem";
constexpr char leafPin[] = "245be54b4b2c16bed2203b079f11987807c1eb95abeb4a852c41dabaa0bbae2a";

// Use the same runtime-only dependency model as the client. The server
// context is shared across the FTPS control and passive data connections.
struct SSL;
struct SSL_CTX;
struct SSL_METHOD;
struct BIO;
struct BIO_METHOD;
struct X509;
struct EVP_PKEY;
using PasswordCallback = int (*)(char *, int, int, void *);
struct ServerTls {
    void *crypto{}, *ssl{};
    SSL_CTX *ctx{};
    template <class F> F symbol(const char *name) {
        auto ptr = dlsym(ssl, name);
        if (!ptr)
            ptr = dlsym(crypto, name);
        CHECK(ptr);
        return std::bit_cast<F>(ptr);
    }
    const SSL_METHOD *(*method)(){};
    SSL_CTX *(*create)(const SSL_METHOD *){};
    void (*destroy)(SSL_CTX *){};
    int (*identity)(SSL_CTX *, const unsigned char *, unsigned){};
    int (*certificate)(SSL_CTX *, X509 *){};
    int (*privateKey)(SSL_CTX *, EVP_PKEY *){};
    SSL *(*open)(SSL_CTX *){};
    void (*release)(SSL *){};
    int (*setFd)(SSL *, int){};
    int (*accept)(SSL *){};
    int (*reused)(const SSL *){};
    int (*read)(SSL *, void *, int){};
    int (*write)(SSL *, const void *, int){};
    int (*shutdown)(SSL *){};
    int (*error)(const SSL *, int){};
    void (*clear)(){};
    BIO *(*memory)(const void *, int){};
    BIO *(*bio)(const BIO_METHOD *){};
    const BIO_METHOD *(*memoryMethod)(){};
    int (*bioRead)(BIO *, void *, int){};
    int (*bioWrite)(BIO *, const void *, int){};
    void (*attach)(SSL *, BIO *, BIO *){};
    int (*freeBio)(BIO *){};
    X509 *(*readCert)(BIO *, X509 **, PasswordCallback, void *){};
    EVP_PKEY *(*readKey)(BIO *, EVP_PKEY **, PasswordCallback, void *){};
    void (*freeCert)(X509 *){};
    void (*freeKey)(EVP_PKEY *){};

    ServerTls() {
        for (auto version : {"3", "1.1"}) {
            auto load = [&](std::string base) {
                return dlopen((base + version).c_str(), RTLD_NOW | RTLD_LOCAL);
            };
            crypto = load("libcrypto.so.");
            if (!crypto)
                continue;
            ssl = load("libssl.so.");
            if (ssl)
                break;
            dlclose(crypto);
        }
        CHECK(ssl);
#define BIND(field, name) field = symbol<decltype(field)>(#name)
        BIND(method, TLS_server_method);
        BIND(create, SSL_CTX_new);
        BIND(destroy, SSL_CTX_free);
        BIND(identity, SSL_CTX_set_session_id_context);
        BIND(certificate, SSL_CTX_use_certificate);
        BIND(privateKey, SSL_CTX_use_PrivateKey);
        BIND(open, SSL_new);
        BIND(release, SSL_free);
        BIND(setFd, SSL_set_fd);
        BIND(accept, SSL_accept);
        BIND(reused, SSL_session_reused);
        BIND(read, SSL_read);
        BIND(write, SSL_write);
        BIND(shutdown, SSL_shutdown);
        BIND(error, SSL_get_error);
        BIND(clear, ERR_clear_error);
        BIND(memory, BIO_new_mem_buf);
        BIND(bio, BIO_new);
        BIND(memoryMethod, BIO_s_mem);
        BIND(bioRead, BIO_read);
        BIND(bioWrite, BIO_write);
        BIND(attach, SSL_set_bio);
        BIND(freeBio, BIO_free);
        BIND(readCert, PEM_read_bio_X509);
        BIND(readKey, PEM_read_bio_PrivateKey);
        BIND(freeCert, X509_free);
        BIND(freeKey, EVP_PKEY_free);
#undef BIND
        ctx = create(method());
        CHECK(ctx);
        constexpr unsigned char id[] = "ftps";
        CHECK(identity(ctx, id, sizeof(id)) == 1);
        auto pem = memory(leafPem, -1);
        CHECK(pem);
        auto leaf = readCert(pem, nullptr, nullptr, nullptr);
        CHECK(leaf && certificate(ctx, leaf) == 1);
        freeCert(leaf);
        freeBio(pem);
        pem = memory(keyPem, -1);
        CHECK(pem);
        auto key = readKey(pem, nullptr, nullptr, nullptr);
        CHECK(key && privateKey(ctx, key) == 1);
        freeKey(key);
        freeBio(pem);
    }
    ServerTls(const ServerTls &) = delete;
    ~ServerTls() {
        destroy(ctx);
        dlclose(ssl);
        dlclose(crypto);
    }
};
struct SecurePeer {
    ServerTls &api;
    SSL *session;
    explicit SecurePeer(ServerTls &a) : api(a), session(a.open(a.ctx)) { CHECK(session); }
    SecurePeer(const SecurePeer &) = delete;
    ~SecurePeer() { api.release(session); }
    bool accept(Peer &p) {
        CHECK(api.setFd(session, p.fd) == 1);
        api.clear();
        return api.accept(session) == 1;
    }
    void sendText(std::string_view text) {
        auto n = static_cast<int>(text.size());
        CHECK(api.write(session, text.data(), n) == n);
    }
    std::string until(std::string_view end = "\r\n") {
        std::string text;
        while (!text.ends_with(end)) {
            char ch{};
            CHECK(text.size() < 65536 && api.read(session, &ch, 1) == 1);
            text += ch;
        }
        return text;
    }
};

// Run the real client against a TLS server with memory BIOs as well, so
// ticket delivery after the handshake is deterministic without a TCP race.
class MemoryTlsPeer final : public Transport {
    ServerTls &api;
    SecurePeer peer;
    BIO *input, *output;

  public:
    explicit MemoryTlsPeer(ServerTls &a)
        : api(a), peer(a), input(a.bio(a.memoryMethod())), output(a.bio(a.memoryMethod())) {
        CHECK(input && output);
        api.attach(peer.session, input, output);
    }
    IoStep read(Buffer b) override {
        int n = api.bioRead(output, b.data(), static_cast<int>(b.size()));
        return n > 0 ? done(n) : blocked(WaitInterest::Read);
    }
    IoStep write(Bytes b) override {
        auto n = static_cast<int>(b.size());
        CHECK(api.bioWrite(input, b.data(), n) == n);
        api.clear();
        auto rc = api.accept(peer.session);
        CHECK(rc == 1 || api.error(peer.session, rc) == 2); // SSL_ERROR_WANT_READ
        return done(b.size());
    }
    bool resumed() { return api.reused(peer.session) == 1; }
    void sendText(std::string_view s) { peer.sendText(s); }
    void corruptRecord() {
        constexpr char invalid[] = "HTTP/1.1";
        CHECK(api.bioWrite(output, invalid, 8) == 8);
    }
    IoStep shutdownWrite() override { return done(); }
    void cancel() noexcept override {}
    void close() noexcept override {}
    intptr_t nativeHandle() const noexcept override { return -1; }
    std::string peerIp() const override { return "127.0.0.1"; }
    Error wait(WaitInterest, Operation) override { return protocol("TLS fixture stalled"); }
};
void offlineTrust() {
    ServerTls api;
    TlsConfig cfg;
    cfg.serverName = "localhost";
    auto connect = [&] {
        return TlsByteStream::upgrade(std::make_unique<MemoryTlsPeer>(api), cfg, operation());
    };
    auto reject = [&] {
        auto result = connect();
        CHECK(!result && result.error().code == ErrorCode::TlsCertInvalid);
    };
    reject();
    cfg.extraTestCaPem = anchors;
    cfg.serverName = "wrong.test";
    reject();
    cfg.serverName = "127.0.0.2";
    reject();
    cfg.serverName = "localhost";
    auto client = connect();
    CHECK(client);
    auto ticket = client.value()->sessionTicket();
    CHECK(!ticket.empty());
    auto next = std::make_unique<MemoryTlsPeer>(api);
    auto server = next.get();
    auto resumed = TlsByteStream::upgrade(std::move(next), cfg, operation(), ticket);
    CHECK(resumed && server->resumed());
    server->sendText("ok");
    (void)resumed.value()->sessionTicket();
    std::array<uint8_t, 2> buf{};
    auto step = resumed.value()->read(buf);
    CHECK(step.bytes == 2 && buf[0] == 'o' && buf[1] == 'k');

    cfg.extraTestCaPem.clear();
    cfg.pinnedSpkiSha256Hex = std::string(64, '0');
    reject();
    cfg.pinnedSpkiSha256Hex = leafPin;
    cfg.serverName = "wrong.test";
    reject();
    cfg.serverName = "localhost";
    auto pinnedPeer = std::make_unique<MemoryTlsPeer>(api);
    auto pinnedServer = pinnedPeer.get();
    auto pinned = TlsByteStream::upgrade(std::move(pinnedPeer), cfg, operation());
    CHECK(pinned);
    pinnedServer->corruptRecord();
    CHECK(pinned.value()->read(buf).error.code == ErrorCode::TlsHandshakeFailed);
}
void tlsLoopback() {
    ServerTls api;
    Listener listener;
    auto exchange = [&](const TlsConfig &cfg, bool success) {
        ServerThread thread([&] {
            auto socket = listener.next();
            SecurePeer peer(api);
            bool accepted = peer.accept(socket);
            if (success) {
                CHECK(accepted);
                peer.sendText("x");
            }
        });
        auto s = DnsResolver::connect("127.0.0.1", listener.port, operation());
        CHECK(s);
        auto client = TlsByteStream::upgrade(std::move(s.value()), cfg, operation());
        if (success) {
            CHECK(client);
            uint8_t byte{};
            auto n = receive(*client.value(), {&byte, 1}, operation());
            CHECK(n && n.value() == 1 && byte == 'x');
        } else {
            CHECK(!client && client.error().code == ErrorCode::TlsCertInvalid);
        }
    };
    TlsConfig cfg;
    cfg.serverName = "localhost";
    exchange(cfg, false);
    cfg.extraTestCaPem = anchors;
    exchange(cfg, true);
    cfg.serverName = "wrong.test";
    exchange(cfg, false);
    cfg.serverName = "127.0.0.2";
    exchange(cfg, false);
    cfg.serverName = "127.0.0.1";
    cfg.extraTestCaPem.clear();
    cfg.pinnedSpkiSha256Hex = leafPin;
    exchange(cfg, true);
    cfg.pinnedSpkiSha256Hex[0] ^= 1;
    exchange(cfg, false);

    ServerThread thread([&] {
        auto socket = listener.next();
        SecurePeer peer(api);
        CHECK(peer.accept(socket));
        CHECK(peer.until("\r\n\r\n").starts_with("GET /file "));
        peer.sendText("HTTP/1.1 302 Found\r\nLocation: " + listener.url() + "\r\n\r\n");
    });
    HttpRequest req;
    req.url = listener.url();
    req.url.insert(4, "s");
    req.tls.extraTestCaPem = anchors;
    auto result = HttpClient::fetch(req, {}, operation());
    CHECK(!result && result.error().code == ErrorCode::ProtocolError);
}
void ftps() {
    ServerTls api;
    Listener server;
    ServerThread thread([&] {
        auto socket = server.next();
        socket.sendText("220 Ready\r\n");
        CHECK(socket.until() == "AUTH TLS\r\n");
        socket.sendText("234 Start TLS\r\n");
        SecurePeer control(api);
        CHECK(control.accept(socket));
        auto answer = [&](std::string cmd, std::string response) {
            CHECK(control.until() == cmd + "\r\n");
            control.sendText(response + "\r\n");
        };
        answer("USER anonymous", "331 Password");
        answer("PASS test@example.test", "230 OK");
        answer("PBSZ 0", "200 OK");
        answer("PROT P", "200 OK");
        answer("FEAT", "211 End");
        answer("TYPE I", "200 OK");
        answer("SIZE /x", "213 4");
        answer("MDTM /x", "213 20260101000000");
        Listener data;
        answer("EPSV", "229 (|||" + std::to_string(data.port) + "|)");
        answer("RETR /x", "150 Data");
        auto channel = data.next();
        SecurePeer encrypted(api);
        CHECK(encrypted.accept(channel));
        CHECK(api.reused(encrypted.session) == 1);
        encrypted.sendText("abcd");
        CHECK(api.shutdown(encrypted.session) >= 0);
        control.sendText("226 Done\r\n");
    });
    FtpRequest req;
    req.host = "127.0.0.1";
    req.port = server.port;
    req.path = "/x";
    req.anonymousEmail = "test@example.test";
    req.explicitTls = true;
    req.tls.extraTestCaPem = anchors;
    std::string text;
    auto result = FtpClient::fetch(req, collect(text), operation());
    CHECK(result && result.value().size == 4 && text == "abcd");
}
void tls() {
    auto engine = makeTlsEngine();
    TlsConfig c;
    c.serverName = "localhost";
    CHECK(!engine->initClient(c));
    CHECK(!engine->importSessionTicket(std::array<uint8_t, 2>{1, 2}));
    auto step = engine->handshakeStep();
    CHECK(step.wait == WaitInterest::Read);
    std::array<uint8_t, 4096> buf{};
    CHECK(engine->takeCiphertext(buf).bytes > 5 && buf[0] == 22);
    CHECK(!engine->handshakeComplete());
    c.extraTestCaPem = std::string(anchors) + "-----BEGIN CERTIFICATE-----";
    CHECK(makeTlsEngine()->initClient(c).code == ErrorCode::TlsCertInvalid);
    c.extraTestCaPem = "invalid";
    CHECK(makeTlsEngine()->initClient(c).code == ErrorCode::TlsCertInvalid);
    const std::array<uint8_t, 6> invalid{'H', 'T', 'T', 'P', '/', '1'};
    CHECK(engine->feedCiphertext(invalid).bytes == invalid.size());
    CHECK(engine->handshakeStep().error.code == ErrorCode::TlsHandshakeFailed);
}
void tlsFailure() {
    Listener server;
    ServerThread thread([&] {
        auto peer = server.next();
        auto record = peer.read(5);
        CHECK(record[0] == 22);
        peer.read(static_cast<uint8_t>(record[3]) * 256 + static_cast<uint8_t>(record[4]));
        peer.sendText("HTTP/1.1 400 No TLS\r\n\r\n");
    });
    HttpRequest req;
    req.url = server.url();
    req.url.insert(4, "s");
    auto r = HttpClient::fetch(req, {}, operation());
    CHECK(!r && r.error().code == ErrorCode::TlsHandshakeFailed);
}
#endif
} // namespace
int main(int argc, char **argv) {
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif
    CHECK(initSockets());
    if (argc == 2 && std::string_view(argv[1]) == "--offline") {
        socketArguments();
        httpFraming();
        html();
        entries();
        HttpRequest request;
        request.username = "u";
        request.password = "p";
        CHECK(http::authenticate(request, "Digest realm=test, nonce=n, qop=auth-int", "/file").empty());
        CHECK(http::authenticate(request, "Digest realm=test, nonce=n, algorithm=unknown", "/file")
                  .empty());
        CHECK(http::authenticate(request, "Digest realm=test, nonce=n", "/file")
                  .find("a3f996a0b6d9e3d6d14888d093313c27") != std::string::npos);
        request.url = "http://127.0.0.1/";
        request.cookie = "cookie\r\nHeader: injected";
        auto unsafe = HttpClient::fetch(request, {}, operation());
        CHECK(!unsafe && unsafe.error().code == ErrorCode::InvalidArgument);
        request.cookie.clear();
        for (auto target : {"/bad path", "/?bad\tquery", "/bad\r\nheader"}) {
            request.url = std::string("http://127.0.0.1") + target;
            auto bad = HttpClient::fetch(request, {}, operation());
            CHECK(!bad && bad.error().code == ErrorCode::InvalidArgument);
        }
        CancelToken cancelled;
        cancelled.cancel();
        auto aborted = DnsResolver::connect("127.0.0.1", 80, {&cancelled, {}});
        CHECK(!aborted && aborted.error().code == ErrorCode::Cancelled);
        CHECK(fractureget::net::http::md5("abc") == "900150983cd24fb0d6963f7d28e17f72");
#ifdef __linux__
        tls();
        offlineTrust();
#endif
        return 0;
    }
    httpLoopback();
    auth();
    proxies();
    redirectLimit();
    cancellation(false);
    cancellation(true);
    ftp();
    ftpProxies();
    recursiveListings();
#ifdef __linux__
    tlsFailure();
    tlsLoopback();
    ftps();
#endif
    std::cout << "Loopback network tests passed\n";
}
