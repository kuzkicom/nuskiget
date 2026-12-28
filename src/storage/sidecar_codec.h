// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "sidecar_meta.h"
#include <array>

namespace fractureget::sidecar_codec {
using Slot = std::array<char, 4096>;
Slot encode(const SidecarMeta& meta, std::uint64_t sequence);
std::optional<SidecarMeta> decode(const Slot& bytes, std::size_t slot, std::uint64_t dataSize);
} // namespace fractureget::sidecar_codec
