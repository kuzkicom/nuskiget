// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fractureget::nmhost {

inline constexpr std::uint32_t maxMessageBytes = 1024u * 1024u;
inline constexpr std::size_t maxUrlBytes = 8192u;
inline constexpr std::size_t maxRequestIdBytes = 128u;
inline constexpr std::size_t maxCookieBytes = 64u * 1024u;
inline constexpr std::size_t maxLinksPerMessage = 512u;

enum class FrameReadStatus { Message, NeedMoreData, EndOfStream, Error };

struct FrameReadResult {
    FrameReadStatus status{FrameReadStatus::NeedMoreData};
    std::string payload;
    std::string error;
};

// Incremental decoder for the browser native-messaging binary frame format.
// The declared length is validated before any payload-sized allocation happens.
class FrameDecoder {
public:
    void append(std::string_view bytes);
    FrameReadResult next();
    [[nodiscard]] bool failed() const noexcept { return failed_; }

private:
    std::string buffer_;
    bool failed_{false};
};

bool encodeFrame(std::string_view message, std::string& frame, std::string* error = nullptr);
FrameReadStatus readFrame(std::FILE* input, std::string& message, std::string* error = nullptr);
bool writeFrame(std::FILE* output, std::string_view message, std::string* error = nullptr);

bool isValidUtf8(std::string_view text) noexcept;
bool validTransportUrl(std::string_view url) noexcept;
std::string sanitizeFilenameHint(std::string_view hint);

enum class RequestAction { Ping, Enqueue, EnqueueLinks };

struct LinkRequest {
    std::string url;
    std::string title;
    std::string filename;
};

struct ValidatedRequest {
    RequestAction action{RequestAction::Ping};
    std::string requestId;
    std::string url;
    std::string referer;
    std::string userAgent;
    std::string filename;
    bool includeCookies{false};
    std::string cookies;
    std::vector<LinkRequest> links;

    [[nodiscard]] std::string toJson() const;
};

struct ValidationResult {
    bool ok{false};
    std::string requestId;
    std::string error;
    ValidatedRequest request;
};

ValidationResult validateRequestJson(std::string_view jsonText);
std::string makeOkResponse(std::string_view requestId);
std::string makeErrorResponse(std::string_view requestId, std::string_view error);

} // namespace fractureget::nmhost
