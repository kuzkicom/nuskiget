// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <fg/types.h>
#include <nuski/gfx/image.h>
namespace fractureget {
std::string iconSvg(std::string_view key);
std::string statusText(JobStatus status);
std::string resumeText(ResumeSupport resume);
nuski::gfx::MaskImage iconMask(std::string_view key, unsigned px);
nuski::gfx::Image trayImage();
} // namespace fractureget
