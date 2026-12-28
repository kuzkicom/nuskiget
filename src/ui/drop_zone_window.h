// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "workbench_window.h"
namespace fractureget {
std::vector<std::string> extractLinks(std::string_view);
class DropZoneWindow final : public nuski::ui::Widget {
    nuski::WeakRef<WorkbenchWindow> owner_;
    std::shared_ptr<const WorkbenchSnapshot> data_;
    double progress_{};
    void receive(std::string);

  public:
    explicit DropZoneWindow(WorkbenchWindow &);
    static nuski::window::WindowHandle create(WorkbenchWindow &);
    void refresh(std::shared_ptr<const WorkbenchSnapshot>);
    void paint(nuski::gfx::Painter &, nuski::ui::UiContext &) override;
    bool onPointer(const nuski::window::PointerButtonEvent &, nuski::ui::UiContext &) override;
    nuski::window::DragAction onDragEnter(const nuski::window::DragEnterEvent &,
                                          nuski::ui::UiContext &) override;
    nuski::window::DragAction onDragMove(const nuski::window::DragMoveEvent &,
                                         nuski::ui::UiContext &) override;
    nuski::window::DragAction onDragDrop(const nuski::window::DragDropEvent &,
                                         nuski::ui::UiContext &) override;
    bool onFileDrop(const nuski::window::FileDropEvent &, nuski::ui::UiContext &) override;
};
} // namespace fractureget
