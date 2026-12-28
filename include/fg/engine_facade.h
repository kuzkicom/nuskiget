// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <fg/result.h>
#include <fg/types.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fractureget {

enum class DuplicatePolicy { KeepBoth, Skip, Resume, Replace };

struct AddJobRequest {
    std::string url;
    std::vector<std::string> mirrorUrls;
    std::string referer;
    std::string userAgent;
    std::string cookies;
    CategoryId categoryId;
    std::string saveDir;
    std::string fileName;
    std::string comment;
    std::string expectedSha256;
    std::uint32_t splits{5};
    ProxyId proxyId;
    bool multiProxy{false};
    std::string loginUser;
    std::string loginPassword;
    StartMode startMode{StartMode::Immediately};
    bool downloadSubdirs{false};
    bool createLocalSubdirs{false};
    bool fromBrowser{false};
    bool destinationConfirmed{false}; // only the desktop dialog can grant this
    std::string collection;
    std::string tags;
    std::uint64_t limitKbps{0};
    std::uint32_t priority{1};
    bool watchUpdates{false};
    DuplicatePolicy duplicate{DuplicatePolicy::KeepBoth};
    std::string requestId; // idempotency key from browser NMH/IPC
};

struct LinkMetadata {
    std::string url, filename, contentType, error;
    std::uint64_t size{kUnknownSize};
};

struct RemoteSiteEntry {
    std::string name;
    std::string fullUrl;
    bool isDirectory{false};
    std::uint64_t size{kUnknownSize};
    std::int64_t modifiedEpochSec{0};
    std::string permissions;
};

struct SiteBrowseResult {
    std::string resolvedUrl;
    std::vector<RemoteSiteEntry> entries;
    std::vector<LogEntry> logs;
    Error error;
};

enum class QueueMoveDir : std::uint8_t { Up, Down, Top, Bottom };

enum class EngineNoticeKind : std::uint8_t {
    JobAdded,
    JobCompleted,
    JobFailed,
    AllCompleted,
    DuplicateUrl,
    ShutdownCountdown,
    ExitCountdown,
    Info,
};

struct EngineNotice {
    EngineNoticeKind kind{EngineNoticeKind::Info};
    JobId jobId;
    std::string title;
    std::string body;
};

class IDownloadEngine {
public:
    using SnapshotCallback = std::function<void(std::shared_ptr<const WorkbenchSnapshot>)>;
    using NoticeCallback = std::function<void(const EngineNotice&)>;
    using BrowseCallback = std::function<void(SiteBrowseResult)>;

    virtual ~IDownloadEngine() = default;

    // Immutable UI snapshot & per-job telemetry queries (never block on disk/net)
    [[nodiscard]] virtual std::shared_ptr<const WorkbenchSnapshot> snapshot() const = 0;
    [[nodiscard]] virtual std::vector<LogEntry> jobLogs(const JobId& id) const = 0;
    [[nodiscard]] virtual std::vector<SpeedSample> jobSpeedHistory(const JobId& id) const = 0;
    [[nodiscard]] virtual AppSettings settings() const = 0;
    [[nodiscard]] virtual std::vector<DownloadRule> rules() const = 0;
    [[nodiscard]] virtual std::vector<ProxyProfile> proxies() const = 0;
    [[nodiscard]] virtual std::vector<SiteLimitRule> siteLimits() const = 0;
    [[nodiscard]] virtual std::vector<LoginRule> logins() const = 0;
    [[nodiscard]] virtual std::vector<SiteFavorite> favorites() const = 0;

    virtual void setSnapshotCallback(SnapshotCallback cb) = 0;
    virtual void setNoticeCallback(NoticeCallback cb) = 0;

    // Job lifecycle & queue operations
    virtual Result<JobId> addJob(const AddJobRequest& req) = 0;
    virtual Result<std::vector<JobId>> addBatchJobs(const std::vector<AddJobRequest>& reqs) = 0;
    virtual void startJobs(const std::vector<JobId>& ids) = 0;
    virtual void pauseJobs(const std::vector<JobId>& ids) = 0;
    virtual void startAll() = 0;
    virtual void pauseAll() = 0;
    virtual void deleteJobs(const std::vector<JobId>& ids, bool permanent, bool deleteLocalFile,
                            bool deleteIncompleteFile) = 0;
    virtual void restoreJobs(const std::vector<JobId>& ids) = 0;
    virtual void moveJobsToCategory(const std::vector<JobId>& ids, const CategoryId& categoryId,
                                    bool moveLocalFiles) = 0;
    virtual void moveQueueOrder(const std::vector<JobId>& ids, QueueMoveDir dir) = 0;
    virtual void increaseSplits(const std::vector<JobId>& ids) = 0;
    virtual void decreaseSplits(const std::vector<JobId>& ids) = 0;
    virtual Result<bool> renameJob(const JobId& id, std::string_view newFileName) = 0;
    virtual Result<bool> relocateFile(const JobId& id, const std::filesystem::path& file) = 0;
    // Scheduling preserves each job’s collection. Otherwise assign the supplied name.
    virtual void organizeJobs(const std::vector<JobId>& ids, const std::string& name,
                              bool schedule) = 0;
    virtual void updateComment(const JobId& id, std::string comment) = 0;
    virtual Result<bool> updateJobProperties(const JobId& id, const AddJobRequest& updated) = 0;
    virtual void checkForUpdate(const std::vector<JobId>& ids) = 0;
    virtual void downloadAgain(const std::vector<JobId>& ids) = 0;
    virtual void verifySha256(const JobId& id) = 0;
    virtual void testMirrors(const JobId& id) = 0;
    virtual void addMirror(const JobId& id, std::string mirrorUrl) = 0;
    virtual void removeMirror(const JobId& id, std::size_t index) = 0;
    virtual void clearJobLogs(const JobId& id) = 0;

    // Categories
    virtual Result<CategoryId> createCategory(const CategoryId& parentId, std::string name,
                                              std::string defaultDir) = 0;
    virtual Result<bool> updateCategory(const CategoryRecord& updated, bool updateSubdirs,
                                        bool moveLocalFiles) = 0;
    virtual Result<bool> deleteCategory(const CategoryId& id) = 0;

    // Settings, rules, proxies, site manager, favorites
    virtual void updateSettings(const AppSettings& next) = 0;
    virtual void setSpeedMode(SpeedLimitMode mode) = 0;
    virtual void setManualSpeedLimitKbps(std::uint64_t kbps) = 0;
    virtual void saveRules(std::vector<DownloadRule> rules) = 0;
    virtual void saveProxies(std::vector<ProxyProfile> proxies) = 0;
    virtual void saveSiteLimits(std::vector<SiteLimitRule> limits) = 0;
    virtual void saveLogins(std::vector<LoginRule> logins) = 0;
    virtual void saveFavorites(std::vector<SiteFavorite> favorites) = 0;
    virtual void storeSecret(const std::string& ref, const std::string& secret) = 0;

    // Returning false stops a preview before the next request.
    using ProbeCallback = std::function<bool(LinkMetadata)>;
    virtual void inspectLinks(std::vector<std::string>, ProbeCallback cb) { cb({}); }

    // Site Explorer (async FTP / HTTP autoindex browse)
    virtual void browseSite(std::string url, std::string username, std::string password,
                            BrowseCallback cb) = 0;

    // Database & Import / Export
    virtual Result<bool> saveDatabaseAs(const std::filesystem::path& path) = 0;
    virtual Result<bool> openDatabase(const std::filesystem::path& path) = 0;
    virtual Result<std::size_t> mergeDatabase(const std::filesystem::path& path) = 0;
    virtual Result<bool> exportUrlList(const std::filesystem::path& path,
                                       const std::vector<JobId>& ids) = 0;
    virtual Result<std::vector<std::string>> importUrlList(const std::filesystem::path& path) = 0;
    virtual Result<bool> exportHtmlReport(const std::filesystem::path& path,
                                          const CategoryId& categoryId, bool includeSubcats) = 0;
    virtual Result<bool> exportJobLog(const JobId& id, const std::filesystem::path& path) = 0;
    virtual Result<JobId> importExistingFile(const std::filesystem::path& filePath,
                                             const CategoryId& categoryId, std::string comment,
                                             std::string referer, bool moveFile) = 0;
    virtual Result<std::size_t> importExistingFolder(const std::filesystem::path& dirPath,
                                                     const CategoryId& categoryId,
                                                     bool includeSubdirs,
                                                     bool autoCreateCategories) = 0;
};

} // namespace fractureget
