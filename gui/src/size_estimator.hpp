// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Estimates in the background how large an archive of some files will be (AXIS-001): packs a
// sample of at most 16 MiB, or a few small files at every point. The files are only read; the
// sample lies in this process's temporary directory (ItemFetcher) and goes right after.

#include "compression_axis.hpp"

#include <QObject>
#include <QStringList>

#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>

namespace seedarc::gui {

// Blocks; nullopt when stopped or when it cannot be told (nothing readable, too many files).
[[nodiscard]] std::optional<SampleResult> sampleFiles(const QStringList &paths,
                                                      const std::stop_token &stop);

class SizeEstimator final : public QObject {
    Q_OBJECT

  public:
    explicit SizeEstimator(QObject *parent = nullptr);
    // Does not wait: a sample being packed cannot stop for a few seconds, and ends on its own.
    ~SizeEstimator() override;

    SizeEstimator(const SizeEstimator &) = delete;
    SizeEstimator &operator=(const SizeEstimator &) = delete;

    // finished() follows, unless it is cancelled or started anew before.
    void start(const QStringList &paths);
    void cancel();

  signals:
    void finished(const std::optional<seedarc::gui::SizeEstimate> &estimate);

  private:
    struct Job;
    std::shared_ptr<Job> job_; // the one whose result is wanted
};

} // namespace seedarc::gui
