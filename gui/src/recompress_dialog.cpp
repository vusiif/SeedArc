// SPDX-License-Identifier: GPL-3.0-or-later
#include "recompress_dialog.hpp"

#include "path_utils.hpp"
#include "theme.hpp"
#include "ui_helpers.hpp"

#include <QCheckBox>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace seedarc::gui {

namespace {

// The tier with that recipe; empty when it is another one.
QString tierOf(const QString &recipe) {
    const auto tiers = seedarc::experimental::tiers();
    const auto it = std::ranges::find(tiers, std::string_view(recipe.toStdString()),
                                      &seedarc::experimental::Tier::recipe);
    return it == tiers.end() ? QString() : fromArchivePath(it->name);
}

} // namespace

RecompressDialog::RecompressDialog(const QString &archivePath, const ArchiveInfo &info,
                                   const AppSettings &settings, QWidget *parent)
    : QDialog(parent), info_(info) {
    setObjectName(QStringLiteral("RecompressDialog"));
    setWindowTitle(QStringLiteral("重新压缩"));
    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);

    scroll_ = new QScrollArea(this);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    content_ = new QWidget(scroll_);
    auto *column = new QVBoxLayout(content_);
    column->setContentsMargins(metrics::kSpace6, metrics::kSpace4, metrics::kSpace6,
                               metrics::kSpace3);
    column->setSpacing(metrics::kSpace3);

    auto *title = new QLabel(content_);
    title->setTextFormat(Qt::PlainText);
    title->setProperty("role", QStringLiteral("cardTitle"));
    title->ensurePolished();
    const QString name = QFileInfo(archivePath).fileName();
    title->setText(title->fontMetrics().elidedText(QStringLiteral("重新压缩“%1”").arg(name),
                                                   Qt::ElideMiddle,
                                                   title->fontMetrics().averageCharWidth() * 60));
    title->setToolTip(plainToolTip(name));
    column->addWidget(title);
    auto *now =
        new QLabel(QStringLiteral("现在 %1，全部解开是 %2")
                       .arg(formatBytes(info.archiveBytes), formatBytes(info.expandedBytes)),
                   content_);
    now->setProperty("role", QStringLiteral("muted"));
    column->addWidget(now);

    const QString tier = tierOf(info.recipe);
    keep_ = makeCheckBox(
        QStringLiteral("沿用原来的压缩方式：%1")
            .arg(tier.isEmpty() ? QStringLiteral("自定义") : tierDisplayName(tier.toStdString())),
        content_);
    keep_->setToolTip(plainToolTip(info.recipe));
    keep_->setChecked(true);
    column->addWidget(keep_);
    level_ = new LevelSlider(content_);
    level_->setTierName(tier.isEmpty() ? settings.compression.tierName : tier);
    column->addWidget(level_);
    levelHint_ = addHint(column, content_);

    moreButton_ = new QPushButton(QStringLiteral("更多选项"), content_);
    moreButton_->setCheckable(true);
    moreButton_->setAutoDefault(false);
    column->addWidget(moreButton_, 0, Qt::AlignLeft);
    more_ = createMore(content_);
    more_->hide();
    column->addWidget(more_);
    column->addStretch(1);
    scroll_->setWidget(content_);
    page->addWidget(scroll_, 1);

    footer_ = new QWidget(this);
    auto *bottom = new QVBoxLayout(footer_);
    bottom->setContentsMargins(metrics::kSpace6, metrics::kSpace2, metrics::kSpace6,
                               metrics::kSpace4);
    bottom->setSpacing(metrics::kSpace3);
    plan_ = addHint(bottom, footer_);
    hint_ = addHint(bottom, footer_);
    auto *buttons = new QHBoxLayout();
    auto *cancel = new QPushButton(QStringLiteral("取消"), footer_);
    cancel->setAutoDefault(false);
    start_ = new QPushButton(QStringLiteral("开始重新压缩"), footer_);
    start_->setProperty("variant", QStringLiteral("primary"));
    start_->setDefault(true);
    buttons->addStretch(1);
    buttons->addWidget(cancel);
    buttons->addWidget(start_);
    bottom->addLayout(buttons);
    page->addWidget(footer_);

    seed_->setText(settings.compression.customRecipeOrSeed);
    limits_->setConfig(settings.compression);
    configureLineEditClearIcon(seed_, activeThemeTokens());
    OutputPlace place = extractOutputPlace(archivePath);
    place.stem += QStringLiteral("（重新压缩）");
    output_->suggest(place);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(start_, &QPushButton::clicked, this, &RecompressDialog::start);
    connect(keep_, &QCheckBox::toggled, this, &RecompressDialog::refresh);
    connect(level_, &LevelSlider::changed, this, &RecompressDialog::refresh);
    connect(seed_, &QLineEdit::textChanged, this, &RecompressDialog::refresh);
    connect(limits_, &LimitFields::changed, this, &RecompressDialog::refresh);
    connect(separate_, &QCheckBox::toggled, this, &RecompressDialog::refresh);
    connect(output_, &OutputFields::changed, this, &RecompressDialog::refresh);
    connect(moreButton_, &QPushButton::toggled, this, [this](bool shown) {
        more_->setVisible(shown);
        moreButton_->setText(shown ? QStringLiteral("收起更多选项") : QStringLiteral("更多选项"));
        fitFormHeight(this, scroll_, content_, footer_, !shown);
    });

    // Wide enough for the longest row, whatever the font.
    const int width = std::max(content_->minimumSizeHint().width(),
                               more_->minimumSizeHint().width() + 2 * metrics::kSpace6) +
                      metrics::kSpace4; // the scroll bar
    scroll_->setMinimumWidth(width);
    resize(width, 0);
    refresh();
    start_->setFocus();
}

QWidget *RecompressDialog::createMore(QWidget *parent) {
    auto *box = new QWidget(parent);
    auto *column = new QVBoxLayout(box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(metrics::kSpace3);
    separate_ = makeCheckBox(QStringLiteral("另存为新的包，原来的不动"), box);
    column->addWidget(separate_);
    output_ = new OutputFields(box);
    column->addWidget(output_);
    seed_ = new QLineEdit(box);
    seed_->setPlaceholderText(QStringLiteral("留空：按压缩程度"));
    addRow(column, QStringLiteral("Seed 或配方"), seed_, box);
    seedHint_ = addHint(column, box);
    limits_ = new LimitFields(box, false);
    column->addWidget(limits_);
    return box;
}

FormProblem RecompressDialog::problem() {
    if (!keep_->isChecked()) {
        if (isInvalid(seed_)) {
            return {QStringLiteral("“更多选项”里的 Seed 或配方不对。"), true};
        }
        if (!limits_->areValid()) {
            return {QStringLiteral("“更多选项”里的几项限制合不到一起。"), true};
        }
    }
    return separate_->isChecked() ? output_->check() : FormProblem{};
}

void RecompressDialog::refresh() {
    const bool keep = keep_->isChecked();
    const QString seed = seed_->text().trimmed();
    const bool own = !keep && !seed.isEmpty();
    level_->setAdjustable(!keep && !own,
                          keep ? QStringLiteral("沿用原来的") : QStringLiteral("按 Seed 或配方"));
    setHint(levelHint_, keep && info_.additions <= 1
                            ? QStringLiteral("只添加过一次，用原来的方式再压一遍通常不会变小。")
                            : QString());
    seed_->setEnabled(!keep);
    const CompressionResolution resolved = resolveSeed(seed);
    markInvalid(seed_, own && !resolved.valid);
    setHint(seedHint_,
            !own             ? QString()
            : resolved.valid ? seedMeaning(resolved)
                             : QStringLiteral("这不是有效的 Seed 或配方。"),
            isInvalid(seed_));
    limits_->setLimitsEnabled(!keep && !own);
    limits_->check(keep || own ? QString() : level_->tierName(),
                   QStringLiteral("这几项合不到一起："));

    const bool separate = separate_->isChecked();
    output_->setVisible(separate);
    QString plan = separate ? QStringLiteral("原来的压缩包不动。")
                            : QStringLiteral("做完后换掉原来的压缩包，旧的放进回收站，可以撤销。");
    if (info_.additions > 1) {
        plan += QStringLiteral("%1 次添加会并成一次，新的包里不再有历史。").arg(info_.additions);
    }
    const std::uint64_t space =
        info_.expandedBytes + std::min(info_.archiveBytes, UINT64_MAX - info_.expandedBytes);
    plan += QStringLiteral("期间约需 %1 临时空间。").arg(formatBytes(space));
    setHint(plan_, plan);

    const FormProblem found = problem();
    setHint(hint_, found.text.isEmpty() && separate ? output_->note() : found.text, found.wrong);
    start_->setEnabled(found.text.isEmpty());
    fitFormHeight(this, scroll_, content_, footer_, false);
}

void RecompressDialog::start() {
    refresh(); // the folder may have changed since
    if (!start_->isEnabled()) {
        return;
    }
    ChangeRequest::Recompression how;
    how.keepRecipe = keep_->isChecked();
    how.compression.tierName = level_->tierName();
    how.compression.customRecipeOrSeed = seed_->text().trimmed();
    limits_->readLimits(how.compression);
    const QString saveAs = separate_->isChecked() ? output_->path() : QString();
    accept();
    emit recompressRequested(how, saveAs);
}

} // namespace seedarc::gui
