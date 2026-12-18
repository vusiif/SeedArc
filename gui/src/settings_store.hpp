// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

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

struct AppearanceConfig {
    QString paletteId = QStringLiteral("cobalt");
    bool darkMode = true;
    // Show modification times in UTC instead of local time (display only).
    bool utcTimes = false;

    [[nodiscard]] bool operator==(const AppearanceConfig &) const = default;
};

struct AppSettings {
    CompressionConfig compression;
    RuntimeConfig runtime;
    AppearanceConfig appearance;

    [[nodiscard]] bool operator==(const AppSettings &) const = default;
};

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

  private:
    [[nodiscard]] std::unique_ptr<QSettings> openSettings() const;

    QString iniFilePath_;
};

} // namespace seedarc::gui

Q_DECLARE_METATYPE(seedarc::gui::CompressionConfig)
Q_DECLARE_METATYPE(seedarc::gui::RuntimeConfig)
Q_DECLARE_METATYPE(seedarc::gui::AppearanceConfig)
Q_DECLARE_METATYPE(seedarc::gui::AppSettings)
