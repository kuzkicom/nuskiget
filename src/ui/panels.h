// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "jet_block_map.h"
#include "workbench_window.h"
#include <nuski/canvas/chart_view.h>
#include <nuski/ui/data_views.h>
#include <unordered_map>
namespace fractureget {
class CategoryTreePanel final : public nuski::ui::TreeView {
  public:
    explicit CategoryTreePanel(WorkbenchWindow &);
    void refresh(const WorkbenchSnapshot &);
};
class DownloadQueuePanel final : public nuski::ui::FlexBox {
    std::shared_ptr<const WorkbenchSnapshot> data_;
    std::vector<std::size_t> order_;
    std::unordered_map<JobId, std::size_t> viewIndex_;
    std::map<std::string, nuski::ui::IconMask> badges_;
    bool showGridLines_{true};
    bool displaySizeInBytes_{false};

  public:
    nuski::ui::LineEdit &query;
    nuski::ui::LineEdit &extension;
    nuski::ui::TableView &list;
    explicit DownloadQueuePanel(WorkbenchWindow &);
    bool showGridLines() const { return showGridLines_; }
    bool displaySizeInBytes() const { return displaySizeInBytes_; }
    void refresh(WorkbenchWindow &);
    std::vector<JobId> selection() const;
    const JobRowView *item(std::size_t) const;
};
class TransferInspectorPanel final : public nuski::ui::FlexBox {
    nuski::canvas::ChartView *chart_;
    JetBlockMapWidget *map_;
    nuski::ui::ComboBox *filter_;
    nuski::ui::TableView *log_, *details_, *mirrors_;
    std::vector<std::vector<std::string>> info_;
    std::vector<nuski::canvas::Sample> history_;
    std::optional<JobId> job_;

  public:
    explicit TransferInspectorPanel(WorkbenchWindow &);
    void refresh(WorkbenchWindow &);
    void sample(WorkbenchWindow &);
};
class SiteExplorerPanel final : public nuski::ui::FlexBox {
    nuski::ui::LineEdit *address_, *user_, *password_;
    nuski::ui::TreeView *folders_;
    nuski::ui::TableView *files_, *log_;
    std::vector<RemoteSiteEntry> entries_;
    std::uint64_t generation_{};
    std::string origin_;
    void showFavorites(WorkbenchWindow &);
    void browse(WorkbenchWindow &);
    void download(WorkbenchWindow &, bool);

  public:
    explicit SiteExplorerPanel(WorkbenchWindow &);
    void visit(WorkbenchWindow &, std::string, std::string);
};
} // namespace fractureget
