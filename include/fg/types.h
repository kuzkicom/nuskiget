// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace fractureget {

inline constexpr std::uint64_t kUnknownSize = std::numeric_limits<std::uint64_t>::max();
inline constexpr std::size_t kMaxSplitsPerJob = 10;
inline constexpr std::size_t kMaxFragmentsPerJob = 256;
inline constexpr std::uint64_t kMinSegmentFloorBytes = 64u * 1024u;
inline constexpr std::uint64_t kDefaultMinSegmentBytes = 256u * 1024u;
inline constexpr std::size_t kDefaultRollbackBytes = 4096u;
inline constexpr std::size_t kMaxJobLogLines = 10000u;

using JobId = std::string;
using CategoryId = std::string;
using ProxyId = std::string;

enum class JobStatus : std::uint8_t {
    Queued = 0,
    Probing,
    Downloading,
    Pausing,
    Paused,
    RetryWait,
    Scheduled,
    Verifying,
    Finalizing,
    Completed,
    Error,
    Deleted,
};

enum class ResumeSupport : std::uint8_t {
    Unknown = 0,
    Supported,
    Unsupported,
};

enum class StartMode : std::uint8_t {
    Immediately = 0,
    Manual,
    Scheduled,
};

enum class SpeedLimitMode : std::uint8_t {
    Unlimited = 0,
    Manual,
    Automatic,
};

enum class FileCollisionPolicy : std::uint8_t {
    AutoRename = 0,
    Overwrite,
    Stop,
};

enum class CategoryMovePolicy : std::uint8_t {
    Prompt = 0,
    DoNotMove,
    Move,
};

enum class DoubleClickAction : std::uint8_t {
    StartPause = 0,
    Properties,
    Comment,
    OpenFile,
    OpenFolder,
};

enum class LogCategory : std::uint8_t {
    State = 0,
    Command,
    Server,
    Error,
};

enum class ExtentState : std::uint8_t {
    Free = 0,
    Leased,
    Revoking,
    Sealed,
};

struct Extent {
    std::uint64_t begin{0};
    std::uint64_t end{0};       // half-open [begin, end)
    std::uint64_t submitted{0}; // handed to DiskExecutor
    std::uint64_t written{0};   // completed pwrite/WriteFile
    std::uint64_t durable{0};   // synced in data file + .fgm sidecar
    std::uint32_t ownerJet{0};  // 1..10 when Leased/Revoking
    std::uint64_t epoch{0};
    ExtentState state{ExtentState::Free};
};

struct LogEntry {
    std::int64_t timestampMs{0};
    std::int32_t jetIndex{-1}; // -1 = job level, 0..9 = Jet 1..10
    LogCategory category{LogCategory::State};
    std::string message; // always redacted before storage
};

struct MirrorInfo {
    std::string url;
    std::int64_t lastPingMs{-1};
    std::uint64_t probedSize{kUnknownSize};
    bool usable{true};
    std::string lastError;
};

struct JobRecord {
    JobId id;
    std::uint64_t queueOrder{0};
    std::string url;
    std::vector<MirrorInfo> mirrors;
    std::string referer;
    std::string userAgent;
    std::string sessionCookies; // memory-only, never persisted to disk
    CategoryId categoryId{"cat/downloading"};
    std::string saveDir;
    std::string fileName;
    std::string stagingPath;
    std::string comment;
    std::string expectedSha256;
    std::string verifiedSha256;
    std::string collection;
    std::string tags;
    std::uint64_t limitKbps{0};
    std::uint32_t priority{1}; // 0 background, 1 normal, 2 high
    bool watchUpdates{false};
    bool replaceExisting{false};
    bool refreshedSource{false};

    std::uint32_t targetSplits{5};
    ProxyId proxyId;
    bool multiProxy{false};
    std::string credentialRef; // opaque vault ref; never plaintext password

    JobStatus status{JobStatus::Queued};
    ResumeSupport resume{ResumeSupport::Unknown};
    StartMode startMode{StartMode::Immediately};

    std::uint64_t totalBytes{kUnknownSize};
    std::uint64_t completedBytes{0};
    std::uint64_t elapsedMs{0};
    std::uint64_t speedBps{0};
    std::uint64_t avgSpeedBps{0};
    std::uint32_t retryCount{0};
    std::uint32_t emptyRetryCount{0};

    std::int64_t createdEpochSec{0};
    std::int64_t completedEpochSec{0};
    std::int64_t serverModEpochSec{0};
    std::string etag;
    std::string lastModifiedHeader;
    std::string lastError;

    bool downloadSubdirs{false};
    bool createLocalSubdirs{false};
    bool fromBrowser{false};
};

struct CategoryRecord {
    CategoryId id;
    CategoryId parentId;
    std::string name;
    std::string defaultDir;
    bool isSpecial{false};
    std::uint32_t sortOrder{0};
};

struct DownloadRule {
    std::string id;
    std::string name;
    bool enabled{true};
    std::string hostPattern;      // e.g. "*.example.org" or substring
    std::string extensionPattern; // e.g. "zip;7z;tar.gz"
    CategoryId targetCategoryId;
};

enum class ProxyType : std::uint8_t {
    Direct = 0,
    Http,
    Socks4a,
    Socks5,
    FtpUserAtHost,
    FtpOpenHost,
    FtpSiteHost,
};

struct ProxyProfile {
    ProxyId id;
    std::string title;
    std::string host;
    std::uint16_t port{0};
    ProxyType type{ProxyType::Direct};
    bool noCache{false};
    bool pasvMode{true};
    bool authenticate{false};
    std::string username;
    std::string credentialRef; // vault reference only
    bool isHttpDefault{false};
    bool isFtpDefault{false};
};

struct SiteLimitRule {
    std::string host; // lowercase exact host
    std::uint32_t maxConnections{0}; // 0 = unlimited
    bool oneConnectionPerFile{false};
    std::string credentialRef;
};

struct LoginRule {
    std::string id;
    std::string urlMask;
    std::string username;
    std::string credentialRef;
};

struct ScheduleConfig {
    bool enabled{false};
    std::uint8_t startHour{2};
    std::uint8_t startMinute{0};
    bool stopEnabled{false};
    std::uint8_t stopHour{7};
    std::uint8_t stopMinute{0};
    std::uint64_t limitKbps{0};
    std::array<bool, 7> weekdays{true, true, true, true, true, true, true}; // Mon..Sun
};

struct SiteFavorite {
    std::string id;
    std::string folder;
    std::string name;
    std::string url;
    std::string username;
    std::string credentialRef;
};

struct ColumnPref {
    std::string key;
    float width{120.f};
    bool visible{true};
};

struct AppSettings {
    std::vector<std::string> savedSearches;
    std::vector<std::string> linkFilters;
    // General
    bool startMinimized{false};
    bool hideWhenMinimized{true};
    bool minimizeOnClose{false};
    bool autoStartOnLaunch{false};
    bool downloadNonResumable{true};
    bool stopOnError{false};
    bool useJcTempExtension{true};
    bool preallocateDiskSpace{false};
    bool preserveServerTimestamp{true};
    bool dailyAutoBackup{true};
    bool writeIndividualLogFile{false};
    bool moveOrDeleteLogWithFile{true};
    bool deleteJobOnComplete{false};
    std::uint32_t autoSaveMinutes{5};
    std::uint32_t minSegmentKb{256};
    std::uint32_t diskFlushKb{4096};
    std::uint32_t defaultSplits{5};
    bool rememberLastCategory{true};
    CategoryId lastCategoryId{"cat/downloading"};
    std::string defaultSaveDir;

    // Connection & Speed
    std::uint32_t connectTimeoutSec{20};
    std::uint32_t dataTimeoutSec{30};
    std::uint32_t maxSimultaneousJobs{5};
    std::uint32_t maxGlobalSockets{48};
    std::uint32_t maxRetries{20};
    std::uint32_t retryDelaySec{5};
    bool alwaysRetry{false};
    bool stopAfter99EmptyTries{true};
    bool moveToBottomAfter10Retries{true};
    std::uint32_t rollbackBytes{4096};
    SpeedLimitMode speedLimitMode{SpeedLimitMode::Unlimited};
    bool rememberSpeedMode{true};
    std::uint64_t manualSpeedLimitKbps{1024};

    // Protocol
    std::string userAgent{"FractureGet/1.0"};
    bool sendReferer{true};
    bool enableCookies{false};
    std::string ftpAnonEmail{"anonymous@fractureget.local"};
    std::string ftpAsciiExtensions{"txt;htm;html;xml;css;js;ini;cfg;md;csv"};
    bool reuseFtpConnections{true};

    // Monitor & Browser
    bool monitorClipboard{false};
    bool confirmClipboard{true};
    bool fillCommentFromClipboard{false};
    std::string monitoredExtensions{
        "zip;rar;7z;tar;gz;xz;bz2;zst;iso;img;exe;msi;dmg;pkg;deb;rpm;AppImage;pdf;mp3;flac;mp4;mkv;avi;mov"};
    bool browserCaptureEnabled{true};
    bool confirmBrowserAdd{true};

    // Graph / Log / Appearance
    std::uint32_t graphScaleKbps{2048};
    std::uint32_t blockMapSizeKb{256};
    bool showDropZone{false};
    bool showGraphInDropZone{true};
    bool compactDesktop{false};
    std::string themeMode{"system"}; // "system" | "light" | "dark"
    std::string lightTheme{"daylight"};   // "daylight" | "paper" | "sage" | "amber" | "native"
    std::string darkTheme{"midnight"};    // "midnight" | "graphite" | "nord" | "solarized_dark" | "native"
    std::string accentColor{"default"};   // "default" | "system" | "blue" | "teal" | "emerald" | "amber" | "coral" | "violet"
    std::string uiDensity{"standard"};    // "compact" | "standard" | "comfortable"
    std::string interfaceStyle{"standard"}; // "standard" | "sculpted" | "flat" | "minimal" | "high_contrast" | "desktop"
    std::string buttonStyle{"classic"};   // "classic" | "modern_flat" | "soft" | "pill" | "square" | "outline" | "compact"
    bool showToolbarText{false};
    bool showGridLines{true};
    bool displaySizeInBytes{false};

    // File Manager & Post-Actions
    CategoryMovePolicy categoryMovePolicy{CategoryMovePolicy::Prompt};
    FileCollisionPolicy collisionPolicy{FileCollisionPolicy::AutoRename};
    bool virusScanEnabled{false};
    std::string virusScannerPath;
    std::string virusScannerArgs{"{file}"};
    std::string virusScanExtensions{"zip;rar;7z;exe;msi;dmg;pkg;deb;rpm;iso"};
    bool autoOpenCompleted{false};
    std::string autoOpenExtensions{"pdf;txt;png;jpg;mp3;mp4"};
    bool exitWhenDone{false};
    bool shutdownWhenDone{false};

    // Sounds & Notifications
    bool enableSounds{true};
    bool showCompletionNotification{true};

    // Double-click actions
    DoubleClickAction dblClickDownloading{DoubleClickAction::StartPause};
    DoubleClickAction dblClickFailed{DoubleClickAction::Properties};
    DoubleClickAction dblClickCompleted{DoubleClickAction::OpenFile};

    // Schedule
    ScheduleConfig schedule;
};

struct JobRowView {
    JobRecord record;
    std::vector<Extent> extents;
    std::uint32_t activeJets{0};
    double percent{0.0};
    std::int64_t etaSec{-1};
    std::int64_t retryInSec{-1};
    std::string updateStatus;
};

struct SpeedSample {
    double timeSec{0.0};
    double speedKbps{0.0};
};

struct WorkbenchSnapshot {
    std::uint64_t revision{0};
    std::vector<JobRowView> jobs;
    std::vector<CategoryRecord> categories;
    std::vector<SpeedSample> globalSpeedHistory;
    std::uint64_t totalSpeedBps{0};
    std::uint64_t effectiveLimitBps{0};
    std::uint32_t activeJobCount{0};
    std::uint32_t queuedJobCount{0};
    SpeedLimitMode speedMode{SpeedLimitMode::Unlimited};
    bool clipboardMonitoring{false};
    bool schedulerActive{false};
    bool exitWhenDone{false};
    bool shutdownWhenDone{false};
};

} // namespace fractureget
