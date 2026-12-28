// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <fg/engine_facade.h>
#include <utility>

namespace fractureget {

// Workbench sessions borrow this adapter and the underlying engine.
class ForwardingEngine : public IDownloadEngine {
  protected:
    IDownloadEngine &engine_;

  public:
    explicit ForwardingEngine(IDownloadEngine &engine) : engine_(engine) {}
    // Immutable UI snapshot & per-job telemetry queries (never block on disk/net)
    [[nodiscard]] std::shared_ptr<const WorkbenchSnapshot> snapshot() const override {
        return engine_.snapshot();
    }
    [[nodiscard]] std::vector<LogEntry> jobLogs(const JobId &id) const override {
        return engine_.jobLogs(id);
    }
    [[nodiscard]] std::vector<SpeedSample> jobSpeedHistory(const JobId &id) const override {
        return engine_.jobSpeedHistory(id);
    }
    [[nodiscard]] AppSettings settings() const override { return engine_.settings(); }
    [[nodiscard]] std::vector<DownloadRule> rules() const override { return engine_.rules(); }
    [[nodiscard]] std::vector<ProxyProfile> proxies() const override { return engine_.proxies(); }
    [[nodiscard]] std::vector<SiteLimitRule> siteLimits() const override {
        return engine_.siteLimits();
    }
    [[nodiscard]] std::vector<LoginRule> logins() const override { return engine_.logins(); }
    [[nodiscard]] std::vector<SiteFavorite> favorites() const override {
        return engine_.favorites();
    }

    void setSnapshotCallback(SnapshotCallback cb) override {
        engine_.setSnapshotCallback(std::move(cb));
    }
    void setNoticeCallback(NoticeCallback cb) override { engine_.setNoticeCallback(std::move(cb)); }

    // Job lifecycle & queue operations
    Result<JobId> addJob(const AddJobRequest &req) override { return engine_.addJob(req); }
    Result<std::vector<JobId>> addBatchJobs(const std::vector<AddJobRequest> &reqs) override {
        return engine_.addBatchJobs(reqs);
    }
    void startJobs(const std::vector<JobId> &ids) override { engine_.startJobs(ids); }
    void pauseJobs(const std::vector<JobId> &ids) override { engine_.pauseJobs(ids); }
    void startAll() override { engine_.startAll(); }
    void pauseAll() override { engine_.pauseAll(); }
    void deleteJobs(const std::vector<JobId> &ids, bool permanent, bool deleteLocalFile,
                    bool deleteIncompleteFile) override {
        engine_.deleteJobs(ids, permanent, deleteLocalFile, deleteIncompleteFile);
    }
    void restoreJobs(const std::vector<JobId> &ids) override { engine_.restoreJobs(ids); }
    void moveJobsToCategory(const std::vector<JobId> &ids, const CategoryId &categoryId,
                            bool moveLocalFiles) override {
        engine_.moveJobsToCategory(ids, categoryId, moveLocalFiles);
    }
    void moveQueueOrder(const std::vector<JobId> &ids, QueueMoveDir dir) override {
        engine_.moveQueueOrder(ids, dir);
    }
    void increaseSplits(const std::vector<JobId> &ids) override { engine_.increaseSplits(ids); }
    void decreaseSplits(const std::vector<JobId> &ids) override { engine_.decreaseSplits(ids); }
    Result<bool> renameJob(const JobId &id, std::string_view newFileName) override {
        return engine_.renameJob(id, newFileName);
    }
    Result<bool> relocateFile(const JobId &id, const std::filesystem::path &file) override {
        return engine_.relocateFile(id, file);
    }
    void organizeJobs(const std::vector<JobId> &ids, const std::string &name,
                      bool schedule) override {
        engine_.organizeJobs(ids, name, schedule);
    }
    void updateComment(const JobId &id, std::string comment) override {
        engine_.updateComment(id, std::move(comment));
    }
    Result<bool> updateJobProperties(const JobId &id, const AddJobRequest &updated) override {
        return engine_.updateJobProperties(id, updated);
    }
    void checkForUpdate(const std::vector<JobId> &ids) override { engine_.checkForUpdate(ids); }
    void downloadAgain(const std::vector<JobId> &ids) override { engine_.downloadAgain(ids); }
    void verifySha256(const JobId &id) override { engine_.verifySha256(id); }
    void testMirrors(const JobId &id) override { engine_.testMirrors(id); }
    void addMirror(const JobId &id, std::string mirrorUrl) override {
        engine_.addMirror(id, std::move(mirrorUrl));
    }
    void removeMirror(const JobId &id, std::size_t index) override {
        engine_.removeMirror(id, index);
    }
    void clearJobLogs(const JobId &id) override { engine_.clearJobLogs(id); }

    // Categories
    Result<CategoryId> createCategory(const CategoryId &parentId, std::string name,
                                      std::string defaultDir) override {
        return engine_.createCategory(parentId, std::move(name), std::move(defaultDir));
    }
    Result<bool> updateCategory(const CategoryRecord &updated, bool updateSubdirs,
                                bool moveLocalFiles) override {
        return engine_.updateCategory(updated, updateSubdirs, moveLocalFiles);
    }
    Result<bool> deleteCategory(const CategoryId &id) override {
        return engine_.deleteCategory(id);
    }

    // Settings, rules, proxies, site manager, favorites
    void updateSettings(const AppSettings &next) override { engine_.updateSettings(next); }
    void setSpeedMode(SpeedLimitMode mode) override { engine_.setSpeedMode(mode); }
    void setManualSpeedLimitKbps(std::uint64_t kbps) override {
        engine_.setManualSpeedLimitKbps(kbps);
    }
    void saveRules(std::vector<DownloadRule> rules) override {
        engine_.saveRules(std::move(rules));
    }
    void saveProxies(std::vector<ProxyProfile> proxies) override {
        engine_.saveProxies(std::move(proxies));
    }
    void saveSiteLimits(std::vector<SiteLimitRule> limits) override {
        engine_.saveSiteLimits(std::move(limits));
    }
    void saveLogins(std::vector<LoginRule> logins) override {
        engine_.saveLogins(std::move(logins));
    }
    void saveFavorites(std::vector<SiteFavorite> favorites) override {
        engine_.saveFavorites(std::move(favorites));
    }
    void storeSecret(const std::string &ref, const std::string &secret) override {
        engine_.storeSecret(ref, secret);
    }

    // Site Explorer (async FTP / HTTP autoindex browse)
    void inspectLinks(std::vector<std::string> urls, ProbeCallback cb) override {
        engine_.inspectLinks(std::move(urls), std::move(cb));
    }
    void browseSite(std::string url, std::string username, std::string password,
                    BrowseCallback cb) override {
        engine_.browseSite(std::move(url), std::move(username), std::move(password), std::move(cb));
    }

    // Database & Import / Export
    Result<bool> saveDatabaseAs(const std::filesystem::path &path) override {
        return engine_.saveDatabaseAs(path);
    }
    Result<bool> openDatabase(const std::filesystem::path &path) override {
        return engine_.openDatabase(path);
    }
    Result<std::size_t> mergeDatabase(const std::filesystem::path &path) override {
        return engine_.mergeDatabase(path);
    }
    Result<bool> exportUrlList(const std::filesystem::path &path,
                               const std::vector<JobId> &ids) override {
        return engine_.exportUrlList(path, ids);
    }
    Result<std::vector<std::string>> importUrlList(const std::filesystem::path &path) override {
        return engine_.importUrlList(path);
    }
    Result<bool> exportHtmlReport(const std::filesystem::path &path, const CategoryId &categoryId,
                                  bool includeSubcats) override {
        return engine_.exportHtmlReport(path, categoryId, includeSubcats);
    }
    Result<bool> exportJobLog(const JobId &id, const std::filesystem::path &path) override {
        return engine_.exportJobLog(id, path);
    }
    Result<JobId> importExistingFile(const std::filesystem::path &filePath,
                                     const CategoryId &categoryId, std::string comment,
                                     std::string referer, bool moveFile) override {
        return engine_.importExistingFile(filePath, categoryId, std::move(comment),
                                          std::move(referer), moveFile);
    }
    Result<std::size_t> importExistingFolder(const std::filesystem::path &dirPath,
                                             const CategoryId &categoryId, bool includeSubdirs,
                                             bool autoCreateCategories) override {
        return engine_.importExistingFolder(dirPath, categoryId, includeSubdirs,
                                            autoCreateCategories);
    }
};
} // namespace fractureget
