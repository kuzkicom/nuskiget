// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "ftp_client.h"
#include "dns_resolver.h"
#include "internal.h"
#include "tls_stream.h"
#include <deque>
#include <sstream>

namespace fractureget::net {
namespace {
struct Reply {
    int code{};
    std::string text;
    bool success() const { return code >= 200 && code < 300; }
    std::string payload() const { return text.size() > 4 ? text.substr(4) : ""; }
};
Error rejected() { return fail(ErrorCode::FtpError, "FTP command rejected"); }
uint16_t passivePort(const Reply &reply) {
    std::string_view s = reply.text;
    auto start = s.find('(');
    if (start == s.npos)
        return 0;
    s.remove_prefix(start + 1);
    auto end = s.find(')');
    if (end == s.npos)
        return 0;
    s = s.substr(0, end);
    if (reply.code == 229) {
        uint16_t port{};
        if (s.size() < 5 || s[0] != s[1] || s[1] != s[2] || s.back() != s[0])
            return 0;
        return number(s.substr(3, s.size() - 4), port) ? port : 0;
    }
    if (reply.code != 227)
        return 0;
    // Only the last two octets specify the port. Never trust the supplied address.
    unsigned octets[6]{};
    for (int i = 0; i < 6; ++i) {
        auto sep = s.find(',');
        if ((i == 5) != (sep == s.npos) || !number(trim(s.substr(0, sep)), octets[i]) ||
            octets[i] > 255)
            return 0;
        if (i < 5)
            s.remove_prefix(sep + 1);
    }
    return static_cast<uint16_t>(octets[4] * 256 + octets[5]);
}
class Session {
    const FtpRequest &req;
    Operation op;
    Stream control;
    TlsConfig tls;
    Result<Reply> reply() {
        Reader reader(*control, op);
        Reply result;
        // Exact reads leave subsequent replies and the STARTTLS boundary untouched.
        std::string terminator;
        for (size_t i = 0; i < 1024; ++i) {
            auto line = reader.line(65536 - result.text.size(), true);
            if (!line)
                return line.error();
            const auto &s = line.value();
            if (!i) {
                if (s.size() < 3 || !number(std::string_view(s).substr(0, 3), result.code) ||
                    result.code < 100 || (s.size() > 3 && s[3] != ' ' && s[3] != '-'))
                    return protocol("Invalid FTP reply");
                terminator = s.substr(0, 3) + " ";
            } else
                result.text += '\n';
            result.text += s;
            if (s.starts_with(terminator) || (!i && s.size() == 3)) {
                if (req.log)
                    req.log(LogCategory::Server, terminator.substr(0, 3));
                return result;
            }
        }
        return protocol("Excessive FTP reply");
    }
    Result<Reply> command(const std::string &text) {
        if (!clean(text))
            return fail(ErrorCode::InvalidArgument, "Unsafe FTP command");
        if (req.log)
            req.log(LogCategory::Command, text.substr(0, text.find(' ')));
        if (auto e = sendAll(*control, text + "\r\n", op))
            return e;
        return reply();
    }
    Error expect(const std::string &cmd, int code = 0) {
        auto r = command(cmd);
        if (!r)
            return r.error();
        if (code ? r.value().code != code : !r.value().success())
            return rejected();
        return {};
    }
    Error login(const std::string &userCmd, const std::string &password) {
        auto r = command(userCmd);
        if (!r)
            return r.error();
        if (r.value().code == 331)
            return expect("PASS " + password);
        return r.value().success() ? Error{} : rejected();
    }
    Result<Stream> passive() {
        auto r = command("EPSV");
        if (!r)
            return r.error();
        if (r.value().code != 229)
            r = command("PASV");
        if (!r)
            return r.error();
        uint16_t port = passivePort(r.value());
        if (!port)
            return protocol("No valid passive port");
        if (req.proxy.ftp() || req.proxy.profile.type == ProxyType::Direct)
            return ProxyTunnel::open(control->peerIp(), port, {}, op, req.explicitTls ? &tls : nullptr);
        return ProxyTunnel::open(req.host, port, req.proxy, op, req.explicitTls ? &tls : nullptr);
    }

  public:
    Session(const FtpRequest &r, Operation o) : req(r), op(o), tls(r.tls) {}
    Result<FtpMetadata> open(bool metadata) {
        if (!clean(req.path) || !clean(req.host) || req.host.find(' ') != req.host.npos)
            return fail(ErrorCode::InvalidArgument, "Invalid FTP target");
        if (req.explicitTls) {
            if (!tls.serverName.empty() && lower(tls.serverName) != lower(req.host))
                tls.pinnedSpkiSha256Hex.clear();
            tls.serverName = req.host;
            tls.alpnHttp11 = false;
            tls.sessionResumeId = nuski::core::uuidV4();
        }
        auto s = ProxyTunnel::open(req.host, req.port, req.proxy, op, req.explicitTls ? &tls : nullptr);
        if (!s)
            return s.error();
        control = std::move(s.value());
        auto banner = reply();
        if (banner && banner.value().code == 120)
            banner = reply();
        if (!banner)
            return banner.error();
        if (banner.value().code != 220)
            return rejected();
        auto type = req.proxy.profile.type;
        if (req.proxy.ftp()) {
            if (req.proxy.profile.authenticate) {
                if (auto e = login("USER " + req.proxy.profile.username, req.proxy.password))
                    return e;
            }
            if (type != ProxyType::FtpUserAtHost) {
                if (auto e = expect(ProxyTunnel::ftpCommand(type, req.host, req.port, {})))
                    return e;
            }
        }
        if (req.explicitTls) {
            if (auto e = expect("AUTH TLS", 234))
                return e;
            auto upgraded = TlsByteStream::upgrade(std::move(control), tls, op);
            if (!upgraded)
                return upgraded.error();
            control = std::move(upgraded.value());
        }
        bool anon = req.username.empty();
        std::string user = anon ? "anonymous" : req.username;
        if (auto e = login(
                ProxyTunnel::ftpCommand(type == ProxyType::FtpUserAtHost ? type : ProxyType::Direct,
                                        req.host, req.port, user),
                anon ? req.anonymousEmail : req.password))
            return e;
        if (req.explicitTls) {
            if (auto e = expect("PBSZ 0"))
                return e;
            if (auto e = expect("PROT P"))
                return e;
        }
        FtpMetadata info;
        auto feat = command("FEAT");
        if (!feat)
            return feat.error();
        if (feat.value().code == 211)
            info.features = feat.value().text;
        if (auto e = expect(req.ascii ? "TYPE A" : "TYPE I"))
            return e;
        if (metadata) {
            auto size = command("SIZE " + req.path);
            if (!size)
                return size.error();
            if (size.value().code == 213 && !number(trim(size.value().payload()), info.size))
                return protocol("Invalid SIZE");
            auto time = command("MDTM " + req.path);
            if (!time)
                return time.error();
            if (time.value().code == 213)
                info.modified = time.value().payload();
        }
        return info;
    }
    Error transfer(std::string cmd, const Sink &sink, bool file) {
        auto socket = passive();
        if (!socket)
            return socket.error();
        auto data = std::move(socket.value());
        if (file && req.begin) {
            auto rest = command("REST " + std::to_string(req.begin));
            if (!rest)
                return rest.error();
            if (rest.value().code != 350)
                return fail(ErrorCode::NotResumable, "REST unsupported");
        }
        auto first = command(cmd);
        if (!first)
            return first.error();
        if (first.value().code != 150 && first.value().code != 125)
            return rejected();
        if (req.explicitTls) {
            auto secured = TlsByteStream::upgrade(std::move(data), tls, op, control->sessionTicket());
            if (!secured)
                return secured.error();
            data = std::move(secured.value());
        }
        std::optional<uint64_t> count;
        if (file && req.end)
            count = *req.end - req.begin;
        Reader reader(*data, op);
        if (auto e = reader.pump(count, sink))
            return e;
        data->close();
        auto last = reply();
        if (!last)
            return last.error();
        // A bounded RETR closes the data socket without ABOR. The control
        // session ends here, so a trailing 226 is optional and need not be read.
        const int code = last.value().code;
        return (code == 226 || code == 250 || (count && code == 426)) ? Error{} : rejected();
    }
};
} // namespace
Result<FtpMetadata> FtpClient::probe(const FtpRequest &r, Operation op) {
    return Session(r, op).open(true);
}
Result<FtpMetadata> FtpClient::fetch(const FtpRequest &r, const Sink &sink, Operation op) {
    if (r.end && *r.end <= r.begin)
        return fail(ErrorCode::InvalidArgument, "Invalid FTP range");
    Session session(r, op);
    auto info = session.open(true);
    if (!info)
        return info.error();
    const uint64_t size = info.value().size;
    const bool known = !r.ascii && size != kUnknownSize;
    if (known && (r.begin > size || r.end.value_or(size) > size))
        return fail(ErrorCode::RemoteChanged, "FTP range exceeds SIZE");
    uint64_t position = r.begin;
    auto checked = [&](Bytes bytes) -> Error {
        if (known && bytes.size() > size - position)
            return fail(ErrorCode::RemoteChanged, "FTP data exceeds SIZE");
        position += bytes.size();
        return sink ? sink(bytes) : Error{};
    };
    if (auto e = session.transfer("RETR " + r.path, checked, true))
        return e;
    if (known && position != r.end.value_or(size))
        return protocol("Truncated FTP transfer");
    return info;
}
std::optional<RemoteEntry> FtpClient::parseEntry(std::string_view line) {
    line = trim(line);
    if (line.empty())
        return {};
    RemoteEntry entry;
    auto first = line.find(' ');
    if (first == line.npos)
        return {};
    auto facts = line.substr(0, first);
    if (facts.ends_with(';') && facts.find('=') != facts.npos) {
        std::string type;
        while (!facts.empty()) {
            auto sep = facts.find(';');
            if (sep == facts.npos)
                break;
            auto fact = facts.substr(0, sep);
            auto eq = fact.find('=');
            if (eq == fact.npos)
                return {};
            auto key = lower(fact.substr(0, eq));
            auto value = fact.substr(eq + 1);
            if (key == "type")
                type = lower(value);
            if (key == "size" && !number(value, entry.size))
                return {};
            if (key == "modify")
                entry.modified = value;
            facts.remove_prefix(sep + 1);
        }
        if (type != "file" && type != "dir")
            return {};
        entry.directory = type == "dir";
        entry.name = line.substr(first + 1);
    } else {
        std::istringstream words{std::string(line)};
        std::string a, b, c, d, size, month, day, time;
        if (line.front() == 'd' || line.front() == '-') {
            if (!(words >> a >> b >> c >> d >> size >> month >> day >> time) || a.size() < 10 ||
                !number(size, entry.size))
                return {};
            entry.directory = line.front() == 'd';
            entry.modified = month + " " + day + " " + time;
        } else {
            if (!(words >> a >> b >> size) || a.find_first_of("-/") == a.npos || b.find(':') == b.npos)
                return {};
            entry.directory = lower(size) == "<dir>";
            if (!entry.directory && !number(size, entry.size))
                return {};
            entry.modified = a + " " + b;
        }
        std::getline(words >> std::ws, entry.name);
    }
    if (entry.name.empty() || entry.name == "." || entry.name == ".." || !clean(entry.name) ||
        entry.name.find_first_of("/\\") != entry.name.npos)
        return {};
    entry.path = entry.name;
    return entry;
}
Result<std::vector<RemoteEntry>> FtpClient::list(const FtpRequest &r, Operation op, bool recursive) {
    Session session(r, op);
    auto info = session.open(false);
    if (!info)
        return info.error();
    bool machine = lower(info.value().features).find("mlst") != std::string::npos ||
                   lower(info.value().features).find("mlsd") != std::string::npos;
    std::deque<std::string> todo{r.path};
    std::vector<RemoteEntry> entries;
    size_t remaining = 16 * 1024 * 1024;
    while (!todo.empty()) {
        auto path = std::move(todo.front());
        todo.pop_front();
        std::string listing;
        auto collect = [&](Bytes b) -> Error {
            if (b.size() > remaining)
                return protocol("Excessive directory listing");
            remaining -= b.size();
            listing.append(reinterpret_cast<const char *>(b.data()), b.size());
            return {};
        };
        auto suffix = path.empty() ? std::string{} : " " + path;
        auto e = session.transfer((machine ? "MLSD" : "LIST") + suffix, collect, false);
        if (machine && e.code == ErrorCode::FtpError && listing.empty()) {
            machine = false;
            e = session.transfer("LIST" + suffix, collect, false);
        }
        if (e)
            return e;
        if (!path.empty() && !path.ends_with('/'))
            path += '/';
        std::istringstream lines(listing);
        for (std::string line; std::getline(lines, line);) {
            auto entry = parseEntry(line);
            if (!entry)
                continue;
            if (entries.size() >= 100000 || path.size() + entry->name.size() > 4096)
                return protocol("Excessive directory tree");
            entry->path = path + entry->name;
            if (recursive && entry->directory)
                todo.push_back(entry->path);
            entries.push_back(std::move(*entry));
        }
    }
    return entries;
}
} // namespace fractureget::net
