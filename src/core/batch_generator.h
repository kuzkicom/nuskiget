// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <fg/result.h>
#include <vector>

namespace fractureget {
struct BatchGenerator {
    static constexpr std::size_t cap = 10000;
    // A preview validates the entire inclusive range before limiting the result.
    static Result<std::vector<std::string>> expand(std::string_view pattern, std::string_view first,
                                                   std::string_view last,
                                                   std::size_t preview = cap);
};
} // namespace fractureget
