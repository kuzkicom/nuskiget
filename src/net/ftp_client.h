// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "proxy_tunnel.h"
namespace fractureget::net {
struct RemoteEntry {
    std::string name, path, modified;
    uint64_t size{kUnknownSize};
    bool directory{};
};
struct FtpRequest {
    std::string host, path;
    uint16_t port{21};
    std::string username, password, anonymousEmail{"anonymous@fractureget.local"};
    bool explicitTls{}, ascii{};
    uint64_t begin{};
    std::optional<uint64_t> end; // exclusive
    Proxy proxy;
    TlsConfig tls;
    LogFn log;
};
struct FtpMetadata {
    uint64_t size{kUnknownSize};
    std::string modified, features;
};
class FtpClient {
  public:
    static Result<FtpMetadata> probe(const FtpRequest &, Operation = {});
    static Result<FtpMetadata> fetch(const FtpRequest &, const Sink &, Operation = {});
    static Result<std::vector<RemoteEntry>> list(const FtpRequest &, Operation = {},
                                                 bool recursive = false);
    static std::optional<RemoteEntry> parseEntry(std::string_view);
};
} // namespace fractureget::net
