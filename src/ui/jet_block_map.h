// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <fg/types.h>
#include <nuski/canvas/canvas2d.h>
#include <span>
namespace fractureget {
class JetBlockMapWidget final : public nuski::ui::Widget {
    std::vector<Extent> spans_;
    std::uint64_t size_{}, block_{};
    nuski::canvas::CanvasCache cache_;

  public:
    JetBlockMapWidget();
    static constexpr auto legend = "Dot = free    Bar = active    Cross = stopping    Solid = written";
    void update(std::uint64_t total, std::span<const Extent>,
                std::uint64_t blockBytes = kDefaultMinSegmentBytes);
    std::vector<ExtentState> buckets(std::size_t limit) const;
    void paint(nuski::gfx::Painter &, nuski::ui::UiContext &) override;
};
} // namespace fractureget
