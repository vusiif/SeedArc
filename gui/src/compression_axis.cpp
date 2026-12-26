// SPDX-License-Identifier: GPL-3.0-or-later
#include "compression_axis.hpp"

#include "path_utils.hpp"

#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace seedarc::gui {

namespace {

namespace core = seedarc::experimental;

constexpr std::array<AxisPoint, kAxisPointCount> kPoints{{
    {"fastest", "", 0.0351, 1.3218, 0.9832},
    {"zstd-6", "solid/zstd-6/g1-r0/frame-32MiB/dedup/x86/store", 0.0563, 1.2373, 0.8959},
    {"zstd-9", "solid/zstd-9/g1-r0/frame-32MiB/dedup/x86/store", 0.0857, 1.1763, 0.8558},
    {"zstd-12", "solid/zstd-12/g1-r0/frame-32MiB/dedup/x86/store", 0.1610, 1.1489, 0.8310},
    {"zstd-14", "solid/zstd-14/g1-r0/frame-32MiB/dedup/x86/store", 0.3540, 1.1393, 0.8206},
    {"faster", "", 0.4743, 1.1306, 0.8100},
    {"lzma2-5", "solid/lzma2-5-sdk/g1-r0/frame-32MiB/dedup/x86/store", 0.6306, 1.0363, 0.7339},
    {"lzma2-7", "solid/lzma2-7-sdk/g1-r0/frame-32MiB/dedup/x86/store", 0.7553, 1.0168, 0.7179},
    {"medium", "", 1.0, 1.0, 0.6951},
    {"lzma2-9e-128", "solid/lzma2-9e-sdk/g1-r0/frame-128MiB/dedup/x86/store", 1.5310, 0.9818,
     0.6769},
    {"smaller", "", 1.8338, 0.9660, 0.6492},
    {"smallest", "", 2.8577, 0.9594, 0.6470},
}};
constexpr double kIncompressible = 0.97;
constexpr std::uint32_t kMemoryPercent = 50; // as measured, and as all tiers but one

} // namespace

const std::array<AxisPoint, kAxisPointCount> &axisPoints() noexcept { return kPoints; }

std::size_t axisIndex(const QString &name) {
    const std::string wanted = name.trimmed().toStdString();
    const auto find = [](std::string_view which) {
        return std::ranges::find(kPoints, which, &AxisPoint::name);
    };
    auto it = find(wanted);
    if (it == kPoints.end()) {
        it = find(core::default_tier);
    }
    return static_cast<std::size_t>(it - kPoints.begin());
}

bool isTierPoint(std::size_t index) noexcept { return kPoints[index].recipe.empty(); }

QString nearestTier(const QString &name) {
    const double wanted = std::log(kPoints[axisIndex(name)].time);
    const AxisPoint *best = nullptr;
    for (const AxisPoint &point : kPoints) {
        if (point.recipe.empty() &&
            (best == nullptr ||
             std::abs(std::log(point.time) - wanted) < std::abs(std::log(best->time) - wanted))) {
            best = &point;
        }
    }
    return fromArchivePath(best->name);
}

std::expected<core::Tier, seedarc::Error> findLevel(std::string_view name) {
    const auto it = std::ranges::find(kPoints, name, &AxisPoint::name);
    if (it != kPoints.end() && !it->recipe.empty()) {
        return core::Tier{it->name, it->recipe, kMemoryPercent};
    }
    return core::find_tier(name);
}

QString levelDisplayName(const QString &name) {
    const std::string text = name.toStdString();
    const auto it = std::ranges::find(kPoints, std::string_view(text), &AxisPoint::name);
    if (it == kPoints.end() || it->recipe.empty()) {
        return tierDisplayName(text);
    }
    const auto word = [](const AxisPoint &tier) {
        return tierDisplayName(tier.name).section(QLatin1Char(' '), 0, 0);
    };
    const auto isTier = [](const AxisPoint &point) { return point.recipe.empty(); };
    // There is one on either side: the axis starts and ends with a tier.
    const auto after = std::find_if(it, kPoints.end(), isTier);
    const auto before = std::find_if(std::make_reverse_iterator(it),
                                     std::make_reverse_iterator(kPoints.begin()), isTier);
    return QStringLiteral("%1与%2之间 (%3)").arg(word(*before), word(*after), name);
}

QString levelOfRecipe(std::string_view recipe) {
    for (const auto &tier : core::tiers()) {
        if (tier.recipe == recipe) {
            return fromArchivePath(tier.name);
        }
    }
    const auto it = std::ranges::find(kPoints, recipe, &AxisPoint::recipe);
    return it == kPoints.end() || recipe.empty() ? QString() : fromArchivePath(it->name);
}

bool isPackedName(const std::filesystem::path &path) {
    static const QSet<QString> packed = [] {
        const QString all = QStringLiteral(
            "jpg jpeg png gif webp heic heif avif jxl mp3 m4a aac ogg oga opus flac wma ape mp4 "
            "m4v mov mkv webm avi wmv flv ogv mpg mpeg ts zip 7z rar gz tgz bz2 xz txz zst lz4 br "
            "cab docx xlsx pptx docm xlsm pptm odt ods odp epub jar apk aar war whl nupkg vsix "
            "crx xpi woff woff2 sarc zipx msix appx");
        const QStringList names = all.split(QLatin1Char(' '));
        return QSet<QString>(names.begin(), names.end());
    }();
    return packed.contains(fromFsPath(path.extension()).mid(1).toLower());
}

SizeEstimate sizeEstimate(const SampleResult &sample) noexcept {
    SizeEstimate estimate;
    if (sample.whole) {
        estimate.bytes = *sample.whole;
        estimate.exact = true;
        return estimate;
    }
    const double scale = sample.sampleBytes == 0 ? 0.0
                                                 : static_cast<double>(sample.plainBytes) /
                                                       static_cast<double>(sample.sampleBytes);
    const auto whole = static_cast<double>(sample.plainBytes);
    const auto packed = static_cast<double>(sample.packedSampleBytes);
    // The factor stands for what a whole archive finds and a sample does not. Where the sample has
    // nothing to find, neither has the rest.
    const bool compresses = packed < kIncompressible * static_cast<double>(sample.sampleBytes);
    for (std::size_t i = 0; i < kPoints.size(); ++i) {
        const double plain =
            compresses ? std::min(packed * scale * kPoints[i].sizeFactor, whole) : whole;
        estimate.bytes[i] = sample.packedBytes + static_cast<std::uint64_t>(plain);
    }
    return estimate;
}

} // namespace seedarc::gui
