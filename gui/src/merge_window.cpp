// SPDX-License-Identifier: GPL-3.0-or-later
#include "merge_window.hpp"

#include "path_utils.hpp"
#include "task_banner.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace seedarc::gui {

namespace {

using seedarc::experimental::GenerationsCheck;
using seedarc::experimental::PlanIssue;

constexpr int kRolePath = Qt::UserRole;

QStringList localFiles(const QMimeData *mime) {
    QStringList files;
    for (const QUrl &url : mime->urls()) {
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile()) {
            files += url.toLocalFile();
        }
    }
    return files;
}

// The core's words for what a user can run into; anything else as it is.
QString issueText(const PlanIssue &issue, const QStringList &archives) {
    const QString message = QString::fromStdString(issue.message);
    static const QRegularExpression twice(QStringLiteral("^in archives (\\d+) and (\\d+): (.*)$"),
                                          QRegularExpression::DotMatchesEverythingOption);
    if (const auto match = twice.match(message); match.hasMatch()) {
        return QStringLiteral("第 %1 个和第 %2 个里都有：%3")
            .arg(match.captured(1), match.captured(2), match.captured(3));
    }
    const QString name = issue.input && *issue.input < static_cast<std::uint32_t>(archives.size())
                             ? QFileInfo(archives[static_cast<qsizetype>(*issue.input)]).fileName()
                             : QString();
    if (!name.isEmpty() && message.endsWith(QStringLiteral("it can only come first"))) {
        return QStringLiteral("“%1”第一次添加的只有空文件夹，它只能排在最前面。").arg(name);
    }
    if (!name.isEmpty()) {
        const auto plain = archiveProblem(issue.code, message, true, false);
        return QStringLiteral("“%1”：%2").arg(name, plain ? *plain : message);
    }
    if (const QString clash = QStringLiteral("the archives' paths clash: ");
        message.startsWith(clash)) {
        return QStringLiteral("有的名字只差大小写，或者一边是文件、另一边是文件夹：") +
               message.sliced(clash.size());
    }
    return message;
}

} // namespace

MergeWindow::MergeWindow(const AppSettings &settings, const SettingsStore &store, QWidget *parent)
    : ToolWindow(QStringLiteral("合并压缩包"), QStringLiteral("合并"),
                 QStringLiteral("正在合并成 "), settings, store, parent) {
    setAcceptDrops(true);
    auto *lead = new QLabel(QStringLiteral("把几个 .sarc 合成一个新的，原来的都不动。按从上到下的"
                                           "顺序放，拖动可以调整。"),
                            this);
    lead->setProperty("role", QStringLiteral("muted"));
    lead->setWordWrap(true);
    column()->addWidget(lead);

    auto *row = new QHBoxLayout();
    row->setSpacing(metrics::kSpace3);
    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("MergeList"));
    list_->setAccessibleName(QStringLiteral("要合并的压缩包"));
    list_->setDragDropMode(QAbstractItemView::InternalMove);
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->setMinimumHeight(140);
    row->addWidget(list_, 1);
    auto *buttons = new QVBoxLayout();
    buttons->setSpacing(metrics::kSpace2);
    const auto addButton = [this, buttons](const QString &text, auto slot) {
        auto *button = new QPushButton(text, this);
        connect(button, &QPushButton::clicked, this, slot);
        buttons->addWidget(button);
        return button;
    };
    add_ = addButton(QStringLiteral("添加…"), &MergeWindow::choose);
    up_ = addButton(QStringLiteral("上移"), [this]() { move(-1); });
    down_ = addButton(QStringLiteral("下移"), [this]() { move(1); });
    remove_ = addButton(QStringLiteral("移除"), &MergeWindow::remove);
    buttons->addStretch(1);
    row->addLayout(buttons);
    column()->addLayout(row, 1);

    issues_ = new QPlainTextEdit(this);
    issues_->setAccessibleName(QStringLiteral("合并不了的原因"));
    issues_->setReadOnly(true);
    issues_->setFixedHeight(issues_->fontMetrics().lineSpacing() * 5 + 2 * metrics::kSpace3);
    issues_->hide();
    column()->addWidget(issues_);

    connect(list_, &QListWidget::currentRowChanged, this, &MergeWindow::updateButtons);
    connect(list_->model(), &QAbstractItemModel::rowsMoved, this, &MergeWindow::onListChanged);
    connect(checker(), &OperationRunner::spliceCheckFinished, this,
            [this](const QStringList &, const QString &, const GenerationsCheck &check) {
                if (isCurrent()) {
                    setChecked(check);
                }
            });
    resize(620, 560);
    restart();
    add_->setFocus();
}

QStringList MergeWindow::archives() const {
    QStringList out;
    for (int i = 0; i < list_->count(); ++i) {
        out += list_->item(i)->data(kRolePath).toString();
    }
    return out;
}

void MergeWindow::applyColors() { list_->viewport()->update(); }

// ---- the list -----------------------------------------------------------------------------------

void MergeWindow::add(const QStringList &paths) {
    if (isBusy()) {
        return;
    }
    int added = 0;
    for (const QString &path : paths) {
        const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
        const QStringList held = archives();
        if (std::ranges::any_of(held, [&clean](const QString &other) {
                return normalizedArchivePathsEqual(other, clean);
            })) {
            continue;
        }
        const QFileInfo info(clean);
        auto *item = new QListWidgetItem(
            QStringLiteral("%1　%2").arg(info.fileName(),
                                         formatBytes(static_cast<std::uint64_t>(info.size()))),
            list_);
        item->setData(kRolePath, clean);
        item->setToolTip(plainToolTip(QDir::toNativeSeparators(clean)));
        item->setFlags(item->flags() & ~Qt::ItemIsDropEnabled); // between items, not onto one
        ++added;
    }
    if (added == 0) {
        return;
    }
    list_->setCurrentRow(list_->count() - 1);
    onListChanged();
}

void MergeWindow::choose() {
    const QStringList held = archives();
    add(QFileDialog::getOpenFileNames(this, QStringLiteral("选择要合并的压缩包"),
                                      held.isEmpty() ? QString() : QFileInfo(held.last()).path(),
                                      QStringLiteral("SeedArc 压缩包 (*.sarc);;所有文件 (*)")));
}

void MergeWindow::move(int by) {
    const int from = list_->currentRow();
    const int to = from + by;
    if (from < 0 || to < 0 || to >= list_->count()) {
        return;
    }
    list_->insertItem(to, list_->takeItem(from));
    list_->setCurrentRow(to);
    onListChanged();
}

void MergeWindow::remove() {
    if (list_->currentRow() >= 0) {
        delete list_->takeItem(list_->currentRow());
        onListChanged();
    }
}

void MergeWindow::onListChanged() {
    if (const QStringList held = archives(); !held.isEmpty()) {
        OutputPlace place = extractOutputPlace(held.first());
        place.stem += QStringLiteral("（合并）");
        output()->suggest(place);
    }
    updateButtons();
    restart();
}

void MergeWindow::updateButtons() {
    const int row = list_->currentRow();
    add_->setEnabled(enabled_);
    up_->setEnabled(enabled_ && row > 0);
    down_->setEnabled(enabled_ && row >= 0 && row + 1 < list_->count());
    remove_->setEnabled(enabled_ && row >= 0);
}

void MergeWindow::setInputsEnabled(bool enabled) {
    enabled_ = enabled;
    list_->setEnabled(enabled);
    updateButtons();
}

void MergeWindow::dragEnterEvent(QDragEnterEvent *event) {
    if (!isBusy() && !localFiles(event->mimeData()).isEmpty()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
}

void MergeWindow::dropEvent(QDropEvent *event) {
    event->setDropAction(Qt::CopyAction);
    event->accept();
    add(localFiles(event->mimeData()));
}

// ---- checking and writing -----------------------------------------------------------------------

QString MergeWindow::missing() const {
    return list_->count() >= 2 ? QString() : QStringLiteral("至少要两个压缩包，可以直接拖进来。");
}

void MergeWindow::read(const QString &output) {
    (void)checker()->startCheckSplice({archives(), output});
}

void MergeWindow::write(const QString &output) {
    (void)runner_->startSplice({archives(), output, settings().runtime});
}

void MergeWindow::showIssues(const GenerationsCheck *check) {
    issues_->setVisible(check != nullptr);
    if (check == nullptr) {
        return;
    }
    QStringList lines;
    if (check->path_conflicts > 0) {
        lines += QStringLiteral("有 %1 个文件在两个压缩包里都有，合并不了。可以先移除一个压缩包，"
                                "或者打开它删掉重复的文件。")
                     .arg(check->path_conflicts);
    }
    const QStringList held = archives();
    for (const PlanIssue &issue : check->issues) {
        // The core's own line about how many more there are says nothing new.
        if (check->path_conflicts == 0 || issue.input) {
            lines += issueText(issue, held);
        }
    }
    if (check->path_conflicts > seedarc::experimental::max_listed_conflicts) {
        lines +=
            QStringLiteral("…… 只列出前 %1 个").arg(seedarc::experimental::max_listed_conflicts);
    }
    issues_->setPlainText(lines.join(QLatin1Char('\n')));
}

void MergeWindow::readFailed(const QString &why) {
    issues_->setPlainText(why);
    issues_->show();
}

} // namespace seedarc::gui
