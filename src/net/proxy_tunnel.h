// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "socket_stream.h"
namespace fractureget::net {
struct Proxy {
    ProxyProfile profile;
    std::string password;
    bool ftp() const {
        return profile.type == ProxyType::FtpUserAtHost || profile.type == ProxyType::FtpOpenHost ||
               profile.type == ProxyType::FtpSiteHost;
    }
};
struct ProxyTunnel {
    static Result<Stream> open(std::string host, uint16_t port, const Proxy &, Operation,
                               const TlsConfig *plannedTls = nullptr);
    // FTP gateways consume their greeting and login on the control channel.
    static std::string ftpCommand(ProxyType, std::string_view host, uint16_t port,
                                  std::string_view user);
};
} // namespace fractureget::net
