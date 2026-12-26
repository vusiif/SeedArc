// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings_store.hpp"

#include "compression_axis.hpp"

#include <QDir>
#include <QSettings>
#include <QVariant>

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr unsigned kMinJobs = 1;
constexpr unsigned kMaxJobs = 16;
constexpr qsizetype kMaxCustomRecipeLength = 256;
constexpr qsizetype kMaxRecentArchiveLength = 4096;
constexpr int kMaxRecentArchives = 6;

constexpr auto kKeyTierName = "compression/tierName";
constexpr auto kKeyCustomRecipeOrSeed = "compression/customRecipeOrSeed";
constexpr auto kKeyExactTimes = "compression/exactTimes";
constexpr auto kKeyFastDecode = "compression/fastDecode";
constexpr auto kKeyMaxExtractBytes = "compression/maxExtractBytes";
constexpr auto kKeyMaxDecodeMemory = "compression/maxDecodeMemory";
constexpr auto kKeyMaxPackMemory = "compression/maxPackMemory";

constexpr auto kKeyPackJobs = "runtime/packJobs";
constexpr auto kKeyExtractJobs = "runtime/extractJobs";
constexpr auto kKeyMemoryBudgetBytes = "runtime/memoryBudgetBytes";
constexpr auto kKeyMaxFiles = "runtime/maxFiles";
constexpr auto kKeyMaxOutputBytes = "runtime/maxOutputBytes";
constexpr auto kKeyRecheckContents = "runtime/recheckContents";

constexpr auto kKeyDarkMode = "appearance/darkMode";
constexpr auto kKeyFollowSystem = "appearance/followSystem";
constexpr auto kKeyPreviewPane = "appearance/previewPane";
constexpr auto kKeyHistory = "appearance/history";
constexpr auto kKeyFileView = "appearance/fileView";
constexpr auto kKeyUtcTimes = "appearance/utcTimes";

constexpr auto kKeyShellArchiveFormat = "shell/archiveFormat";
constexpr auto kKeyShellRecipeOrSeed = "shell/recipeOrSeed";

constexpr auto kKeyRecentArchives = "recent/archives";
constexpr auto kKeyProgressDetails = "progress/details";

constexpr auto kKeyLevelByHabit = "compression/levelByHabit";
constexpr auto kKeyHabitLarger = "habit/larger";
constexpr auto kKeyHabitSlower = "habit/slower";

[[nodiscard]] bool isAsciiHexDigit(QChar ch) noexcept {
    const char16_t u = ch.unicode();
    return (u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'f') || (u >= u'A' && u <= u'F');
}

[[nodiscard]] QString fromUtf8String(const std::string &text) {
    if (text.empty()) {
        return {};
    }
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

[[nodiscard]] QString defaultTierQString() {
    return QString::fromUtf8(seedarc::experimental::default_tier.data(),
                             static_cast<qsizetype>(seedarc::experimental::default_tier.size()));
}

[[nodiscard]] QString sanitizeTierName(const QString &raw) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) {
        return defaultTierQString();
    }
    const std::string utf8 = trimmed.toUtf8().toStdString();
    if (findLevel(utf8).has_value()) {
        return trimmed;
    }
    return defaultTierQString();
}

[[nodiscard]] QString sanitizeShellArchiveFormat(const QString &raw) {
    const QString normalized = raw.trimmed().toLower();
    if (normalized == QStringLiteral("zip") || normalized == QStringLiteral("7z")) {
        return normalized;
    }
    return QStringLiteral("sarc");
}

[[nodiscard]] std::uint64_t sanitizeMaxFiles(std::uint64_t value) noexcept {
    return std::clamp<std::uint64_t>(value, 1, seedarc::experimental::max_archive_files);
}

[[nodiscard]] QString sanitizeCustomRecipeOrSeed(const QString &raw) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > kMaxCustomRecipeLength) {
        return {};
    }
    for (const QChar ch : trimmed) {
        if (ch.unicode() < 0x20U || ch.unicode() == 0x7FU) {
            return {};
        }
    }
    const QString normalized = normalizeSeedOrRecipeInput(trimmed);
    if (normalized.isEmpty()) {
        return {};
    }
    if (!seedarc::experimental::resolve_recipe(normalized.toUtf8().toStdString()).has_value()) {
        return {};
    }
    return trimmed;
}

[[nodiscard]] QString sanitizeRecentArchiveEntry(const QString &raw) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > kMaxRecentArchiveLength) {
        return {};
    }
    for (const QChar ch : trimmed) {
        if (ch.unicode() < 0x20U || ch.unicode() == 0x7FU) {
            return {};
        }
    }
    return QDir::toNativeSeparators(trimmed);
}

[[nodiscard]] QString fileViewName(FileView view) {
    return view == FileView::Tiles ? QStringLiteral("tiles")
           : view == FileView::Map ? QStringLiteral("map")
                                   : QStringLiteral("list");
}

[[nodiscard]] FileView fileViewFrom(const QString &name) {
    return name == QLatin1StringView("tiles") ? FileView::Tiles
           : name == QLatin1StringView("map") ? FileView::Map
                                              : FileView::List;
}

[[nodiscard]] bool readStrictBool(const QSettings &settings, const char *key, bool fallback) {
    if (!settings.contains(QLatin1StringView(key))) {
        return fallback;
    }
    const QVariant val = settings.value(QLatin1StringView(key));
    if (val.metaType().id() == QMetaType::Bool) {
        return val.toBool();
    }
    const QString text = val.toString().trimmed().toLower();
    if (text == QStringLiteral("true") || text == QStringLiteral("1") ||
        text == QStringLiteral("yes")) {
        return true;
    }
    if (text == QStringLiteral("false") || text == QStringLiteral("0") ||
        text == QStringLiteral("no")) {
        return false;
    }
    return fallback;
}

[[nodiscard]] std::optional<std::uint64_t> readOptionalU64(const QSettings &settings,
                                                           const char *key) {
    if (!settings.contains(QLatin1StringView(key))) {
        return std::nullopt;
    }
    const QString raw = settings.value(QLatin1StringView(key)).toString().trimmed();
    if (raw.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const qulonglong value = raw.toULongLong(&ok);
    if (!ok || value == 0) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(value);
}

[[nodiscard]] std::optional<unsigned> readOptionalJobs(const QSettings &settings, const char *key) {
    if (!settings.contains(QLatin1StringView(key))) {
        return std::nullopt;
    }
    const QString raw = settings.value(QLatin1StringView(key)).toString().trimmed();
    if (raw.isEmpty() || raw.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0) {
        return std::nullopt;
    }
    bool ok = false;
    const qlonglong value = raw.toLongLong(&ok);
    if (!ok) {
        return std::nullopt;
    }
    return static_cast<unsigned>(std::clamp<qlonglong>(value, static_cast<qlonglong>(kMinJobs),
                                                       static_cast<qlonglong>(kMaxJobs)));
}

[[nodiscard]] std::uint64_t readMaxFiles(const QSettings &settings, const char *key,
                                         std::uint64_t fallback) {
    if (!settings.contains(QLatin1StringView(key))) {
        return fallback;
    }
    const QString raw = settings.value(QLatin1StringView(key)).toString().trimmed();
    if (raw.isEmpty()) {
        return fallback;
    }
    bool uOk = false;
    const qulonglong uValue = raw.toULongLong(&uOk);
    if (uOk) {
        return sanitizeMaxFiles(static_cast<std::uint64_t>(uValue));
    }
    bool sOk = false;
    const qlonglong sValue = raw.toLongLong(&sOk);
    if (sOk && sValue <= 0) {
        return 1;
    }
    return fallback;
}

void writeOptionalU64(QSettings &settings, const char *key, std::optional<std::uint64_t> value) {
    if (value.has_value() && *value > 0) {
        settings.setValue(QLatin1StringView(key),
                          QVariant::fromValue(static_cast<qulonglong>(*value)));
    } else {
        settings.remove(QLatin1StringView(key));
    }
}

} // namespace

bool CompressionConfig::hasConstraints() const noexcept {
    return fastDecode || maxExtractBytes.has_value() || maxDecodeMemory.has_value() ||
           maxPackMemory.has_value();
}

seedarc::experimental::Constraints CompressionConfig::toConstraints() const noexcept {
    seedarc::experimental::Constraints c;
    c.max_extract_bytes = maxExtractBytes;
    c.max_decode_memory = maxDecodeMemory;
    c.max_pack_memory = maxPackMemory;
    c.fast_decode = fastDecode;
    return c;
}

bool RuntimeConfig::packRuntimeEquals(const RuntimeConfig &other) const noexcept {
    return packJobs == other.packJobs && memoryBudgetBytes == other.memoryBudgetBytes &&
           maxFiles == other.maxFiles;
}

QString normalizeSeedOrRecipeInput(const QString &raw) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }

    QStringView digits(trimmed);
    const bool hasPrefix = trimmed.size() >= 2 && trimmed[0] == QLatin1Char('0') &&
                           (trimmed[1] == QLatin1Char('x') || trimmed[1] == QLatin1Char('X'));
    if (hasPrefix) {
        digits = digits.sliced(2);
    }

    if (digits.size() >= 1 && digits.size() <= 8) {
        bool allHex = true;
        for (const QChar ch : digits) {
            if (!isAsciiHexDigit(ch)) {
                allHex = false;
                break;
            }
        }
        if (allHex) {
            return QStringLiteral("0x") + digits.toString().toLower();
        }
    }

    return trimmed;
}

CompressionConfig shellCompression(const AppSettings &settings) {
    CompressionConfig out = settings.compression;
    if (settings.shell.archiveFormat != QStringLiteral("sarc")) {
        out.customRecipeOrSeed.clear();
    } else if (!settings.shell.recipeOrSeed.isEmpty()) {
        out.customRecipeOrSeed = settings.shell.recipeOrSeed;
    }
    return out;
}

CompressionResolution resolveCompressionConfig(const CompressionConfig &config) {
    CompressionResolution resolution;

    const QString custom = normalizeSeedOrRecipeInput(config.customRecipeOrSeed);
    if (!custom.isEmpty()) {
        resolution.isCustomRecipe = true;
        const std::string customUtf8 = custom.toUtf8().toStdString();

        const auto resolved = seedarc::experimental::resolve_recipe(customUtf8);
        if (!resolved) {
            resolution.errorMessage = fromUtf8String(resolved.error().message);
            return resolution;
        }
        const auto packMem = seedarc::experimental::recipe_pack_memory(resolved->recipe);
        if (!packMem) {
            resolution.errorMessage = fromUtf8String(packMem.error().message);
            return resolution;
        }
        const auto decodeMem = seedarc::experimental::recipe_decode_memory(resolved->recipe);
        if (!decodeMem) {
            resolution.errorMessage = fromUtf8String(decodeMem.error().message);
            return resolution;
        }

        resolution.valid = true;
        resolution.effectiveRecipe = fromUtf8String(resolved->recipe);
        resolution.canonicalSeed = resolved->recipe_seed;
        resolution.givenSeed = resolved->given_seed;
        resolution.packMemoryBytes = *packMem;
        resolution.decodeMemoryBytes = *decodeMem;
        return resolution;
    }

    const std::string tierUtf8 = config.tierName.trimmed().toUtf8().toStdString();
    const auto tier = findLevel(tierUtf8);
    if (!tier) {
        resolution.errorMessage = fromUtf8String(tier.error().message);
        return resolution;
    }

    resolution.memoryBudgetPercent = tier->memory_budget_percent;

    std::string effectiveUtf8;
    if (config.hasConstraints()) {
        auto constrained = seedarc::experimental::constrain_tier(*tier, config.toConstraints());
        if (!constrained) {
            resolution.errorMessage = fromUtf8String(constrained.error().message);
            return resolution;
        }
        effectiveUtf8 = std::move(constrained->recipe);
        resolution.constraintChanges = std::move(constrained->changes);
    } else {
        effectiveUtf8 = std::string{tier->recipe};
    }

    const auto resolved = seedarc::experimental::resolve_recipe(effectiveUtf8);
    if (!resolved) {
        resolution.errorMessage = fromUtf8String(resolved.error().message);
        return resolution;
    }
    const auto packMem = seedarc::experimental::recipe_pack_memory(resolved->recipe);
    if (!packMem) {
        resolution.errorMessage = fromUtf8String(packMem.error().message);
        return resolution;
    }
    const auto decodeMem = seedarc::experimental::recipe_decode_memory(resolved->recipe);
    if (!decodeMem) {
        resolution.errorMessage = fromUtf8String(decodeMem.error().message);
        return resolution;
    }

    resolution.valid = true;
    resolution.effectiveRecipe = fromUtf8String(resolved->recipe);
    resolution.canonicalSeed = resolved->recipe_seed;
    resolution.givenSeed = resolved->given_seed;
    resolution.packMemoryBytes = *packMem;
    resolution.decodeMemoryBytes = *decodeMem;
    return resolution;
}

SettingsStore::SettingsStore() = default;

SettingsStore::SettingsStore(const QString &iniFilePath) : iniFilePath_(iniFilePath) {}

AppSettings SettingsStore::factoryDefaults() { return AppSettings{}; }

std::unique_ptr<QSettings> SettingsStore::openSettings() const {
    if (iniFilePath_.isEmpty()) {
        return std::make_unique<QSettings>(QStringLiteral("SeedArc"), QStringLiteral("SeedArc"));
    }
    return std::make_unique<QSettings>(iniFilePath_, QSettings::IniFormat);
}

AppSettings SettingsStore::load() const {
    AppSettings out = factoryDefaults();
    const auto settings = openSettings();

    out.compression.tierName = sanitizeTierName(
        settings->value(QLatin1StringView(kKeyTierName), out.compression.tierName).toString());
    out.compression.customRecipeOrSeed = sanitizeCustomRecipeOrSeed(
        settings
            ->value(QLatin1StringView(kKeyCustomRecipeOrSeed), out.compression.customRecipeOrSeed)
            .toString());
    out.compression.exactTimes =
        readStrictBool(*settings, kKeyExactTimes, out.compression.exactTimes);
    out.compression.fastDecode =
        readStrictBool(*settings, kKeyFastDecode, out.compression.fastDecode);
    out.compression.maxExtractBytes = readOptionalU64(*settings, kKeyMaxExtractBytes);
    out.compression.maxDecodeMemory = readOptionalU64(*settings, kKeyMaxDecodeMemory);
    out.compression.maxPackMemory = readOptionalU64(*settings, kKeyMaxPackMemory);

    // Settings from before this key: another level than the default was chosen, so it stays.
    out.levelByHabit =
        readStrictBool(*settings, kKeyLevelByHabit,
                       out.compression.tierName == factoryDefaults().compression.tierName);

    out.runtime.packJobs = readOptionalJobs(*settings, kKeyPackJobs);
    if (const auto extractJobs = readOptionalJobs(*settings, kKeyExtractJobs);
        extractJobs.has_value()) {
        out.runtime.extractJobs = static_cast<std::size_t>(*extractJobs);
    } else {
        out.runtime.extractJobs = std::nullopt;
    }
    out.runtime.memoryBudgetBytes = readOptionalU64(*settings, kKeyMemoryBudgetBytes);
    out.runtime.maxFiles = readMaxFiles(*settings, kKeyMaxFiles, out.runtime.maxFiles);
    out.runtime.maxOutputBytes = readOptionalU64(*settings, kKeyMaxOutputBytes);
    out.runtime.recheckContents =
        readStrictBool(*settings, kKeyRecheckContents, out.runtime.recheckContents);

    out.appearance.darkMode = readStrictBool(*settings, kKeyDarkMode, out.appearance.darkMode);
    // Settings from before this key: a mode was chosen, so it stays.
    out.appearance.followSystem = readStrictBool(
        *settings, kKeyFollowSystem, !settings->contains(QLatin1StringView(kKeyDarkMode)));
    out.appearance.history = readStrictBool(*settings, kKeyHistory, out.appearance.history);
    out.appearance.previewPane =
        readStrictBool(*settings, kKeyPreviewPane, out.appearance.previewPane);
    out.appearance.fileView =
        fileViewFrom(settings->value(QLatin1StringView(kKeyFileView)).toString());
    out.appearance.utcTimes = readStrictBool(*settings, kKeyUtcTimes, out.appearance.utcTimes);

    out.shell.archiveFormat = sanitizeShellArchiveFormat(
        settings->value(QLatin1StringView(kKeyShellArchiveFormat), out.shell.archiveFormat)
            .toString());
    out.shell.recipeOrSeed = sanitizeCustomRecipeOrSeed(
        settings->value(QLatin1StringView(kKeyShellRecipeOrSeed)).toString());

    return out;
}

void SettingsStore::save(const AppSettings &settings) const {
    const auto store = openSettings();

    store->setValue(QLatin1StringView(kKeyTierName),
                    sanitizeTierName(settings.compression.tierName));
    store->setValue(QLatin1StringView(kKeyCustomRecipeOrSeed),
                    sanitizeCustomRecipeOrSeed(settings.compression.customRecipeOrSeed));
    store->setValue(QLatin1StringView(kKeyExactTimes), settings.compression.exactTimes);
    store->setValue(QLatin1StringView(kKeyFastDecode), settings.compression.fastDecode);
    writeOptionalU64(*store, kKeyMaxExtractBytes, settings.compression.maxExtractBytes);
    writeOptionalU64(*store, kKeyMaxDecodeMemory, settings.compression.maxDecodeMemory);
    writeOptionalU64(*store, kKeyMaxPackMemory, settings.compression.maxPackMemory);
    store->setValue(QLatin1StringView(kKeyLevelByHabit), settings.levelByHabit);

    if (settings.runtime.packJobs.has_value()) {
        store->setValue(QLatin1StringView(kKeyPackJobs),
                        std::clamp(*settings.runtime.packJobs, kMinJobs, kMaxJobs));
    } else {
        store->remove(QLatin1StringView(kKeyPackJobs));
    }
    if (settings.runtime.extractJobs.has_value()) {
        const auto clamped =
            std::clamp<std::size_t>(*settings.runtime.extractJobs, kMinJobs, kMaxJobs);
        store->setValue(QLatin1StringView(kKeyExtractJobs), static_cast<unsigned>(clamped));
    } else {
        store->remove(QLatin1StringView(kKeyExtractJobs));
    }
    writeOptionalU64(*store, kKeyMemoryBudgetBytes, settings.runtime.memoryBudgetBytes);
    store->setValue(
        QLatin1StringView(kKeyMaxFiles),
        QVariant::fromValue(static_cast<qulonglong>(sanitizeMaxFiles(settings.runtime.maxFiles))));
    writeOptionalU64(*store, kKeyMaxOutputBytes, settings.runtime.maxOutputBytes);
    store->setValue(QLatin1StringView(kKeyRecheckContents), settings.runtime.recheckContents);

    store->setValue(QLatin1StringView(kKeyDarkMode), settings.appearance.darkMode);
    store->setValue(QLatin1StringView(kKeyFollowSystem), settings.appearance.followSystem);
    store->setValue(QLatin1StringView(kKeyHistory), settings.appearance.history);
    store->setValue(QLatin1StringView(kKeyPreviewPane), settings.appearance.previewPane);
    store->setValue(QLatin1StringView(kKeyFileView), fileViewName(settings.appearance.fileView));
    store->setValue(QLatin1StringView(kKeyUtcTimes), settings.appearance.utcTimes);

    store->setValue(QLatin1StringView(kKeyShellArchiveFormat),
                    sanitizeShellArchiveFormat(settings.shell.archiveFormat));
    store->setValue(QLatin1StringView(kKeyShellRecipeOrSeed),
                    sanitizeCustomRecipeOrSeed(settings.shell.recipeOrSeed));

    store->sync();
}

void SettingsStore::resetToFactory() const {
    const auto store = openSettings();
    store->clear();
    store->sync();
}

QStringList SettingsStore::loadRecentArchives() const {
    const auto store = openSettings();
    const QStringList raw = store->value(QLatin1StringView(kKeyRecentArchives)).toStringList();
    QStringList out;
    out.reserve(std::min<qsizetype>(raw.size(), kMaxRecentArchives));
    for (const QString &entry : raw) {
        const QString cleaned = sanitizeRecentArchiveEntry(entry);
        if (cleaned.isEmpty()) {
            continue;
        }
        bool duplicate = false;
        for (const QString &existing : out) {
#ifdef _WIN32
            if (existing.compare(cleaned, Qt::CaseInsensitive) == 0) {
#else
            if (existing == cleaned) {
#endif
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            out.push_back(cleaned);
            if (out.size() >= kMaxRecentArchives) {
                break;
            }
        }
    }
    return out;
}

QStringList SettingsStore::recordRecentArchive(const QString &archivePath) const {
    const QString cleaned = sanitizeRecentArchiveEntry(archivePath);
    QStringList list = loadRecentArchives();
    if (cleaned.isEmpty()) {
        return list;
    }

    for (qsizetype i = list.size() - 1; i >= 0; --i) {
#ifdef _WIN32
        if (list[i].compare(cleaned, Qt::CaseInsensitive) == 0) {
#else
        if (list[i] == cleaned) {
#endif
            list.removeAt(i);
        }
    }
    list.prepend(cleaned);
    while (list.size() > kMaxRecentArchives) {
        list.removeLast();
    }

    const auto store = openSettings();
    store->setValue(QLatin1StringView(kKeyRecentArchives), list);
    store->sync();
    return list;
}

void SettingsStore::clearRecentArchives() const {
    const auto store = openSettings();
    store->remove(QLatin1StringView(kKeyRecentArchives));
    store->sync();
}

std::optional<LevelHabit> SettingsStore::loadLevelHabit() const {
    const auto store = openSettings();
    bool largerRead = false;
    bool slowerRead = false;
    const LevelHabit habit{store->value(QLatin1StringView(kKeyHabitLarger)).toDouble(&largerRead),
                           store->value(QLatin1StringView(kKeyHabitSlower)).toDouble(&slowerRead)};
    return largerRead && slowerRead ? sanitizeLevelHabit(habit) : std::nullopt;
}

void SettingsStore::recordLevelHabit(const LevelHabit &habit) const {
    if (const auto kept = sanitizeLevelHabit(habit)) {
        const auto store = openSettings();
        store->setValue(QLatin1StringView(kKeyHabitLarger), kept->larger);
        store->setValue(QLatin1StringView(kKeyHabitSlower), kept->slower);
        store->sync();
    }
}

void SettingsStore::clearLevelHabit() const {
    const auto store = openSettings();
    store->remove(QLatin1StringView(kKeyHabitLarger));
    store->remove(QLatin1StringView(kKeyHabitSlower));
    store->sync();
}

bool SettingsStore::loadProgressDetails() const {
    return openSettings()->value(QLatin1StringView(kKeyProgressDetails), false).toBool();
}

void SettingsStore::recordProgressDetails(bool shown) const {
    const auto store = openSettings();
    store->setValue(QLatin1StringView(kKeyProgressDetails), shown);
    store->sync();
}

} // namespace seedarc::gui
