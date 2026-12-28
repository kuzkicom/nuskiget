// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "ftp_client.h"
namespace fractureget::net {
struct LinkFilter {
    std::string host; // optional exact host
    std::vector<std::string> extensions;
};
class HtmlLinkParser {
  public:
    static std::vector<std::string> links(std::string_view html, std::string_view documentUrl,
                                          const LinkFilter &filter = {});
    static std::vector<RemoteEntry> autoindex(std::string_view html, std::string_view directoryUrl);
};
} // namespace fractureget::net
