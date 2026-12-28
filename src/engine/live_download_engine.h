// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <fg/engine_facade.h>

namespace fractureget {

class LiveDownloadEngine final : public IDownloadEngine {
  public:
    explicit LiveDownloadEngine(std::filesystem::path dataDir = {});
    ~LiveDownloadEngine() override;

    // Immutable UI snapshot & per-job telemetry queries (never block on disk/net)
    [[nodiscard]] std::shared_ptr<const WorkbenchSnapshot> snapshot() const override;
    [[nodiscard]] std::vector<LogEntry> jobLogs(const JobId& id) const override;
    [[nodiscard]] std::vector<SpeedSample> jobSpeedHistory(const JobId& id) const override;
    [[nodiscard]] AppSettings settings() const override;
    [[nodiscard]] std::vector<DownloadRule> rules() const override;
    [[nodiscard]] std::vector<ProxyProfile> proxies() const override;
    [[nodiscard]] std::vector<SiteLimitRule> siteLimits() const override;
    [[nodiscard]] std::vector<LoginRule> logins() const override;
    [[nodiscard]] std::vector<SiteFavorite> favorites() const override;

    void setSnapshotCallback(SnapshotCallback cb) override;
    void setNoticeCallback(NoticeCallback cb) override;

    // Job lifecycle & queue operations
    Result<JobId> addJob(const AddJobRequest& req) override;
    Result<std::vector<JobId>> addBatchJobs(const std::vector<AddJobRequest>& reqs) override;
    void startJobs(const std::vector<JobId>& ids) override;
    void pauseJobs(const std::vector<JobId>& ids) override;
    void startAll() override;
    void pauseAll() override;
    void deleteJobs(const std::vector<JobId>& ids, bool permanent, bool deleteLocalFile,
                    bool deleteIncompleteFile) override;
    void restoreJobs(const std::vector<JobId>& ids) override;
    void moveJobsToCategory(const std::vector<JobId>& ids, const CategoryId& categoryId,
                            bool moveLocalFiles) override;
    void moveQueueOrder(const std::vector<JobId>& ids, QueueMoveDir dir) override;
    void increaseSplits(const std::vector<JobId>& ids) override;
    void decreaseSplits(const std::vector<JobId>& ids) override;
    Result<bool> renameJob(const JobId& id, std::string_view newFileName) override;
    Result<bool> relocateFile(const JobId& id, const std::filesystem::path& file) override;
    void organizeJobs(const std::vector<JobId>& ids, const std::string& name,
                      bool schedule) override;
    void updateComment(const JobId& id, std::string comment) override;
    Result<bool> updateJobProperties(const JobId& id, const AddJobRequest& updated) override;
    void checkForUpdate(const std::vector<JobId>& ids) override;
    void downloadAgain(const std::vector<JobId>& ids) override;
    void verifySha256(const JobId& id) override;
    void testMirrors(const JobId& id) override;
    void addMirror(const JobId& id, std::string mirrorUrl) override;
    void removeMirror(const JobId& id, std::size_t index) override;
    void clearJobLogs(const JobId& id) override;

    // Categories
    Result<CategoryId> createCategory(const CategoryId& parentId, std::string name,
                                      std::string defaultDir) override;
    Result<bool> updateCategory(const CategoryRecord& updated, bool updateSubdirs,
                                bool moveLocalFiles) override;
    Result<bool> deleteCategory(const CategoryId& id) override;

    // Settings, rules, proxies, site manager, favorites
    void updateSettings(const AppSettings& next) override;
    void setSpeedMode(SpeedLimitMode mode) override;
    void setManualSpeedLimitKbps(std::uint64_t kbps) override;
    void saveRules(std::vector<DownloadRule> rules) override;
    void saveProxies(std::vector<ProxyProfile> proxies) override;
    void saveSiteLimits(std::vector<SiteLimitRule> limits) override;
    void saveLogins(std::vector<LoginRule> logins) override;
    void saveFavorites(std::vector<SiteFavorite> favorites) override;
    void storeSecret(const std::string& ref, const std::string& secret) override;

    // Site Explorer (async FTP / HTTP autoindex browse)
    void inspectLinks(std::vector<std::string> urls, ProbeCallback cb) override;
    void browseSite(std::string url, std::string username, std::string password,
                    BrowseCallback cb) override;

    // Database & Import / Export
    Result<bool> saveDatabaseAs(const std::filesystem::path& path) override;
    Result<bool> openDatabase(const std::filesystem::path& path) override;
    Result<std::size_t> mergeDatabase(const std::filesystem::path& path) override;
    Result<bool> exportUrlList(const std::filesystem::path& path,
                               const std::vector<JobId>& ids) override;
    Result<std::vector<std::string>> importUrlList(const std::filesystem::path& path) override;
    Result<bool> exportHtmlReport(const std::filesystem::path& path, const CategoryId& categoryId,
                                  bool includeSubcats) override;
    Result<bool> exportJobLog(const JobId& id, const std::filesystem::path& path) override;
    Result<JobId> importExistingFile(const std::filesystem::path& filePath,
                                     const CategoryId& categoryId, std::string comment,
                                     std::string referer, bool moveFile) override;
    Result<std::size_t> importExistingFolder(const std::filesystem::path& dirPath,
                                             const CategoryId& categoryId, bool includeSubdirs,
                                             bool autoCreateCategories) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fractureget
