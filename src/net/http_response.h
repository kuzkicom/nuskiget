// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "http_client.h"

namespace fractureget::net::http {
// Read one final response, including any preceding informational responses,
// without retaining the entire body or exposing challenge headers to callers.
struct Reply {
    HttpResponse response;
    std::string challenge, location;
};
Result<Reply> readResponse(Transport &, const HttpRequest &, const Sink &, Operation, bool probe);
} // namespace fractureget::net::http
