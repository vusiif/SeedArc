// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "level_habit.hpp"
#include "seedarc/error.hpp"
#include "seedarc/solid_archive.hpp"

#include <QMetaType>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

class QSettings;

namespace seedarc::gui {

// Settings that affect the Seed and exact archive bytes.
struct CompressionConfig {
    // A tier, or a point between two (compression_axis.hpp).
    QString tierName =
        QString::fromUtf8(seedarc::experimental::default_tier.data(),
                          static_cast<qsizetype>(seedarc::experimental::default_tier.size()));
    QString customRecipeOrSeed;
    bool exactTimes = false;
    bool fastDecode = false;
    std::optional<std::uint64_t> maxExtractBytes;
    std::optional<std::uint64_t> maxDecodeMemory;
    std::optional<std::uint64_t> maxPackMemory;

    [[nodiscard]] bool hasConstraints() const noexcept;
    [[nodiscard]] seedarc::experimental::Constraints toConstraints() const noexcept;
    [[nodiscard]] bool operator==(const CompressionConfig &) const = default;
};

// Execution and safety-bound settings that never affect the Seed or archive bytes.
struct RuntimeConfig {
    std::optional<unsigned> packJobs;
    std::optional<std::size_t> extractJobs;
    std::optional<std::uint64_t> memoryBudgetBytes;
    std::uint64_t maxFiles = seedarc::experimental::default_max_files;
    std::optional<std::uint64_t> maxOutputBytes;
    bool recheckContents = true;

    [[nodiscard]] bool packRuntimeEquals(const RuntimeConfig &other) const noexcept;
    [[nodiscard]] bool operator==(const RuntimeConfig &) const = default;
};

// How the new window shows a folder.
enum class FileView : std::uint8_t { List, Tiles, Map };

struct AppearanceConfig {
    bool darkMode = true;
    // The new window (GUI-006): take light or dark from Windows and ignore darkMode.
    bool followSystem = true;
    // The new window: the preview beside the file list.
    bool previewPane = true;
    bool history = false; // the strip of an own archive
    FileView fileView = FileView::List;
    // Show modification times in UTC instead of local time (display only).
    bool utcTimes = false;

    [[nodiscard]] bool operator==(const AppearanceConfig &) const = default;
};

// What Explorer's right-click commands do beyond the defaults above (SHELL-001).
struct ShellConfig {
    // The format 直接压缩 writes: "sarc", "zip" or "7z".
    QString archiveFormat = QStringLiteral("sarc");
    // The Seed or recipe 直接压缩 uses for a .sarc; empty: the default compression above.
    QString recipeOrSeed;

    [[nodiscard]] bool operator==(const ShellConfig &) const = default;
};

struct AppSettings {
    CompressionConfig compression;
    RuntimeConfig runtime;
    AppearanceConfig appearance;
    ShellConfig shell;
    // The compress window starts at a place for the files and the habit (level_habit.hpp), not at
    // the tier above.
    bool levelByHabit = true;

    [[nodiscard]] bool operator==(const AppSettings &) const = default;
};

// The compression the right-click commands start from: ShellConfig::recipeOrSeed in place of the
// default. zip and 7z know no recipe or Seed, so for them it is the default tier.
[[nodiscard]] CompressionConfig shellCompression(const AppSettings &settings);

struct CompressionResolution {
    bool valid = false;
    bool isCustomRecipe = false;
    QString effectiveRecipe;
    std::optional<std::uint32_t> canonicalSeed;
    std::optional<std::uint32_t> givenSeed;
    std::uint32_t memoryBudgetPercent = 50;
    std::optional<std::uint64_t> packMemoryBytes;
    std::optional<std::uint64_t> decodeMemoryBytes;
    std::vector<seedarc::experimental::ConstraintChange> constraintChanges;
    QString errorMessage;
};

[[nodiscard]] QString normalizeSeedOrRecipeInput(const QString &raw);
[[nodiscard]] CompressionResolution resolveCompressionConfig(const CompressionConfig &config);

class SettingsStore {
  public:
    SettingsStore();
    explicit SettingsStore(const QString &iniFilePath);

    [[nodiscard]] static AppSettings factoryDefaults();

    [[nodiscard]] AppSettings load() const;
    void save(const AppSettings &settings) const;
    void resetToFactory() const;

    [[nodiscard]] QStringList loadRecentArchives() const;
    QStringList recordRecentArchive(const QString &archivePath) const;
    void clearRecentArchives() const;

    // Apart from the settings: another window may learn while this one holds older ones.
    [[nodiscard]] std::optional<LevelHabit> loadLevelHabit() const;
    void recordLevelHabit(const LevelHabit &habit) const;
    void clearLevelHabit() const;

    // Whether the details under a progress bar were left open.
    [[nodiscard]] bool loadProgressDetails() const;
    void recordProgressDetails(bool shown) const;

  private:
    [[nodiscard]] std::unique_ptr<QSettings> openSettings() const;

    QString iniFilePath_;
};

} // namespace seedarc::gui

Q_DECLARE_METATYPE(seedarc::gui::CompressionConfig)
Q_DECLARE_METATYPE(seedarc::gui::RuntimeConfig)
Q_DECLARE_METATYPE(seedarc::gui::AppearanceConfig)
Q_DECLARE_METATYPE(seedarc::gui::ShellConfig)
Q_DECLARE_METATYPE(seedarc::gui::AppSettings)
