// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "socket_stream.h"

namespace fractureget::net {
bool initSockets();
bool submitBackground(std::function<void()> task);
class DnsResolver {
  public:
    static Result<Stream> connect(std::string host, uint16_t port, Operation op = {});
};
} // namespace fractureget::net
