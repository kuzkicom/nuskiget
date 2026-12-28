// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "proxy_tunnel.h"
namespace fractureget::net {
struct HttpRequest {
    std::string url;
    std::optional<uint64_t> begin, end; // half-open range
    bool head{};
    std::string ifRange, ifNoneMatch, ifModifiedSince;
    std::string username, password, authorization, cookie, referer;
    std::string userAgent{"FractureGet/1.0"};
    Proxy proxy;
    TlsConfig tls;
    LogFn log;
    std::function<void(std::uint32_t)> latency;
};
struct HttpResponse {
    int status{};
    std::string url, etag, lastModified, filename, contentType;
    uint64_t size{kUnknownSize};
    ResumeSupport resume{ResumeSupport::Unknown};
    std::optional<int> retryAfter;
};
class HttpClient {
  public:
    // Only successful representations reach the sink. Inspect status for HTTP errors.
    static Result<HttpResponse> fetch(HttpRequest, const Sink &, Operation = {});
    static Result<HttpResponse> probe(HttpRequest, Operation = {});
    static Result<HttpResponse> head(HttpRequest, Operation = {});
};
} // namespace fractureget::net
