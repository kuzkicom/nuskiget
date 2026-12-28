// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "file_sink.h"
#include <fg/types.h>
#include <optional>

namespace fractureget {
struct SealedExtent {
    std::uint64_t begin, end;
    bool operator==(const SealedExtent&) const = default;
};
struct SidecarMeta {
    std::uint64_t sequence = 0;
    std::uint64_t totalBytes = kUnknownSize;
    std::string etag, lastModified;
    std::vector<SealedExtent> sealed;
    // Ignore torn slots. Only trust extents still covered by the staging file.
    static std::optional<SidecarMeta> recover(const FileSink& data);
    // Returns the new on-disk sequence. Serialize with writes on the data FIFO.
    std::uint64_t checkpoint(FileSink& data) const;
};
} // namespace fractureget
