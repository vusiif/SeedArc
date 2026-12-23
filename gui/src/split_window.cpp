// SPDX-License-Identifier: GPL-3.0-or-later
#include "split_window.hpp"

#include "path_utils.hpp"
#include "step_cells.hpp"
#include "theme.hpp"

#include <QFileInfo>
#include <QLabel>
#include <QStringList>
#include <QVBoxLayout>

#include <utility>

namespace seedarc::gui {

SplitWindow::SplitWindow(const AppSettings &settings, const SettingsStore &store, QWidget *parent)
    : ToolWindow(QStringLiteral("拆分压缩包"), QStringLiteral("拆分"),
                 QStringLiteral("正在拆分成 "), settings, store, parent) {
    title_ = new QLabel(this);
    title_->setTextFormat(Qt::PlainText);
    title_->setProperty("role", QStringLiteral("cardTitle"));
    title_->setWordWrap(true);
    column()->addWidget(title_);
    lead_ = addHint(column(), this);
    cells_ = new StepCells(StepCells::Kind::ticked, this);
    cells_->setAccessibleName(QStringLiteral("要放进新压缩包的几次添加"));
    cells_->setUtcTimes(settings.appearance.utcTimes);
    column()->addWidget(cells_, 1);
    issues_ = addHint(column(), this);

    connect(cells_, &QListWidget::itemChanged, this, &SplitWindow::restart);
    connect(checker(), &OperationRunner::inspectFinished, this,
            [this](const seedarc::experimental::ArchiveDescription &description,
                   const seedarc::experimental::ArchiveListing &listing) {
                if (!isCurrent()) {
                    return;
                }
                load_ = Load::done;
                std::vector<HistoryStep> steps = historySteps(listing.files);
                steps.resize(description.generations.size()); // the last may hold only folders
                setHint(lead_,
                        steps.size() > 1
                            ? QStringLiteral("勾选要放进新压缩包的几次添加。数据原样复制，原来的"
                                             "压缩包不动。")
                            : QStringLiteral("这个压缩包只添加过一次，拆出来和原来一样。"));
                cells_->setSteps(std::move(steps));
                restart();
            });
    connect(checker(), &OperationRunner::foreignInspectFinished, this, [this]() {
        if (isCurrent()) {
            load_ = Load::failed;
            readFailed(QStringLiteral("只有 .sarc 能拆分。"));
            restart();
        }
    });
    connect(checker(), &OperationRunner::splitCheckFinished, this,
            [this](const QString &, const QList<std::uint32_t> &, const QString &,
                   const seedarc::experimental::GenerationsCheck &check) {
                if (isCurrent()) {
                    setChecked(check);
                }
            });
    resize(620, 440);
}

void SplitWindow::takeArchive(const QString &path) {
    if (isBusy()) {
        return;
    }
    // Read again even when it is the same one: it may have changed since.
    archive_ = path;
    load_ = Load::wanted;
    title_->setText(QStringLiteral("从“%1”拆出一个新的压缩包").arg(QFileInfo(path).fileName()));
    setHint(lead_, QStringLiteral("正在读取…"));
    cells_->clear();
    OutputPlace place = extractOutputPlace(path);
    place.stem += QStringLiteral("（拆分）");
    output()->suggest(place);
    restart();
}

void SplitWindow::applyColors() { cells_->viewport()->update(); }

QString SplitWindow::missing() const {
    switch (load_) {
    case Load::wanted:
        return QStringLiteral("正在读取…");
    case Load::failed:
        return QStringLiteral("读不了这个压缩包。");
    case Load::done:
        break;
    }
    return cells_->ticked().isEmpty() ? QStringLiteral("请勾选至少一次添加。") : QString();
}

void SplitWindow::read(const QString &output) {
    if (load_ == Load::wanted) {
        (void)checker()->startInspect(archive_);
    } else {
        (void)checker()->startCheckSplit({archive_, cells_->ticked(), output});
    }
}

void SplitWindow::write(const QString &output) {
    (void)runner_->startSplit({archive_, cells_->ticked(), output, settings().runtime});
}

void SplitWindow::showIssues(const seedarc::experimental::GenerationsCheck *check) {
    QStringList lines;
    if (check != nullptr) {
        for (const auto &issue : check->issues) {
            const QString message = QString::fromStdString(issue.message);
            const auto plain = archiveProblem(issue.code, message, true, false);
            lines += plain ? *plain : message;
        }
    }
    setHint(issues_, lines.join(QLatin1Char('\n')), true);
}

void SplitWindow::readFailed(const QString &why) {
    if (load_ != Load::done) {
        load_ = Load::failed;
        setHint(lead_, why, true);
    } else {
        setHint(issues_, why, true);
    }
}

void SplitWindow::setInputsEnabled(bool enabled) { cells_->setEnabled(enabled); }

} // namespace seedarc::gui
