// SPDX-License-Identifier: GPL-3.0-or-later
#include "progress_details.hpp"

#include "path_utils.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace seedarc::gui {

namespace {

constexpr int kUpdateMs = 250;
constexpr qsizetype kMaxRows = 4;
constexpr quint64 kLargeFile = quint64{32} << 20;
constexpr int kSteps = 1000;
constexpr qint64 kRateWindowMs = 15'000;
constexpr qint64 kRateLeastMs = 2'000;

QLabel *makeLabel(QWidget *parent) {
    auto *label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    return label;
}

// One line, shortened in the middle; it never makes the window wider.
void setElided(QLabel *label, const QString &text) {
    label->ensurePolished();
    label->setText(label->fontMetrics().elidedText(text, Qt::ElideMiddle, label->width()));
    label->setToolTip(plainToolTip(text));
}

} // namespace

void RateMeter::reset() { samples_.clear(); }

void RateMeter::add(qint64 atMs, quint64 done) {
    samples_.append({atMs, done});
    // One sample older than the window stays: the rate runs over the whole of it.
    while (samples_.size() > 2 && atMs - samples_[1].atMs >= kRateWindowMs) {
        samples_.removeFirst();
    }
}

std::optional<double> RateMeter::rate() const {
    if (samples_.size() < 2) {
        return std::nullopt;
    }
    const auto &first = samples_.first();
    const auto &last = samples_.last();
    if (last.atMs - first.atMs < kRateLeastMs || last.done <= first.done) {
        return std::nullopt;
    }
    return static_cast<double>(last.done - first.done) * 1000.0 /
           static_cast<double>(last.atMs - first.atMs);
}

QString remainingText(double seconds) {
    if (seconds < 10) {
        return QStringLiteral("马上就好");
    }
    if (seconds < 55) {
        return QStringLiteral("大约还剩 %1 秒").arg(std::ceil(seconds / 10) * 10);
    }
    const auto minutes = static_cast<qint64>(std::ceil(seconds / 60 - 0.1));
    if (minutes < 60) {
        return QStringLiteral("大约还剩 %1 分钟").arg(minutes);
    }
    const auto tens = (minutes + 5) / 10 * 10;
    return tens % 60 == 0
               ? QStringLiteral("大约还剩 %1 小时").arg(tens / 60)
               : QStringLiteral("大约还剩 %1 小时 %2 分钟").arg(tens / 60).arg(tens % 60);
}

ProgressDetails::ProgressDetails(QWidget *parent) : QWidget(parent), timer_(new QTimer(this)) {
    setObjectName(QStringLiteral("ProgressDetails"));
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, metrics::kSpace1, 0, metrics::kSpace1);
    column->setSpacing(metrics::kSpace2);
    const auto line = [&](QLabel *&left, QLabel *&right) {
        auto *row = new QHBoxLayout();
        left = makeLabel(this);
        right = makeLabel(this);
        row->addWidget(left, 1);
        row->addWidget(right);
        column->addLayout(row);
    };
    line(files_, bytes_);
    line(speed_, remaining_);
    for (qsizetype i = 0; i < kMaxRows; ++i) {
        Row r;
        r.box = new QWidget(this);
        auto *inner = new QVBoxLayout(r.box);
        inner->setContentsMargins(0, 0, 0, 0);
        inner->setSpacing(2);
        auto *top = new QHBoxLayout();
        r.name = makeLabel(r.box);
        r.name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        r.share = makeLabel(r.box);
        top->addWidget(r.name, 1);
        top->addWidget(r.share);
        inner->addLayout(top);
        r.bar = new QProgressBar(r.box);
        r.bar->setTextVisible(false);
        r.bar->setRange(0, kSteps);
        // Its place stays when it goes, or the lines below would jump with every file.
        QSizePolicy keep = r.bar->sizePolicy();
        keep.setRetainSizeWhenHidden(true);
        r.bar->setSizePolicy(keep);
        inner->addWidget(r.bar);
        column->addWidget(r.box);
        rows_.append(r);
    }
    more_ = makeLabel(this);
    column->addWidget(more_);
    timer_->setSingleShot(true);
    timer_->setInterval(kUpdateMs);
    connect(timer_, &QTimer::timeout, this, &ProgressDetails::apply);
    reset();
}

void ProgressDetails::reset() {
    timer_->stop();
    latest_ = {};
    rate_.reset();
    clock_.start();
    const bool hadRows = shownRows_ > 1;
    const bool hadMore = !more_->isHidden();
    shownRows_ = 1;
    apply();
    if (hadRows && hadMore == !more_->isHidden()) {
        emit heightChanged();
    }
}

void ProgressDetails::setProgress(const OperationProgress &progress) {
    if (progress.phase != latest_.phase || progress.done < latest_.done) {
        rate_.reset();
    }
    latest_ = progress;
    if (progress.total != 0) {
        rate_.add(clock_.elapsed(), progress.done);
    }
    if (!timer_->isActive()) {
        timer_->start();
    }
}

void ProgressDetails::apply() {
    files_->setText(latest_.filesTotal == 0 ? QString()
                                            : QStringLiteral("已完成 %1 / %2 个文件")
                                                  .arg(latest_.filesDone)
                                                  .arg(latest_.filesTotal));
    bytes_->setText(latest_.total == 0 ? QString()
                                       : formatBytes(latest_.done) + QStringLiteral(" / ") +
                                             formatBytes(latest_.total));
    const auto rate = latest_.done < latest_.total ? rate_.rate() : std::nullopt;
    speed_->setText(rate ? QStringLiteral("每秒 ") +
                               formatBytes(static_cast<std::uint64_t>(std::llround(*rate)))
                         : QStringLiteral("正在计算速度…"));
    remaining_->setText(
        rate ? remainingText(static_cast<double>(latest_.total - latest_.done) / *rate)
             : QString());

    // The threads of a large file each report their own place in it: one line, the furthest.
    QList<WorkingFile> files;
    for (const auto &file : latest_.files) {
        const auto same = std::ranges::find(files, file.path, &WorkingFile::path);
        if (same == files.end()) {
            files.append(file);
        } else {
            same->done = std::max(same->done, file.done);
        }
    }
    const auto lines = std::clamp<qsizetype>(files.size(), shownRows_, kMaxRows);
    const bool grew = lines > shownRows_;
    shownRows_ = lines;
    for (qsizetype i = 0; i < kMaxRows; ++i) {
        rows_[i].box->setVisible(i < lines);
        if (i < lines) {
            applyRow(rows_[i], i < files.size() ? files[i] : WorkingFile{});
        }
    }
    const auto rest = files.size() - kMaxRows;
    const bool hadMore = !more_->isHidden();
    more_->setText(rest > 0 ? QStringLiteral("另外还有 %1 个文件同时在处理").arg(rest) : QString());
    more_->setVisible(hadMore ? shownRows_ == kMaxRows : rest > 0);
    if (grew || hadMore == more_->isHidden()) {
        emit heightChanged();
    }
}

void ProgressDetails::applyRow(const Row &row, const WorkingFile &file) {
    const bool large = file.size >= kLargeFile;
    const double share =
        file.size == 0
            ? 0.0
            : std::clamp(static_cast<double>(file.done) / static_cast<double>(file.size), 0.0, 1.0);
    setElided(row.name, file.path);
    row.share->setText(large            ? QStringLiteral("%1%").arg(static_cast<int>(share * 100))
                       : file.size != 0 ? formatBytes(file.size)
                                        : QString());
    row.bar->setValue(static_cast<int>(share * kSteps));
    row.bar->setAccessibleName(file.path);
    row.bar->setVisible(large);
}

void ProgressDetails::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    if (!timer_->isActive()) {
        timer_->start(); // the names fit the new width
    }
}

} // namespace seedarc::gui
