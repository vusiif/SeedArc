// SPDX-License-Identifier: GPL-3.0-or-later
#include "footer_bar.hpp"

#include "motion.hpp"
#include "ui_helpers.hpp"

#include <QEasingCurve>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointF>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSize>
#include <QSizePolicy>
#include <QStyle>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>

namespace seedarc::gui {

namespace {

constexpr int kFooterBarHeight = 38;
constexpr int kStatusDotBoxSize = 16;
constexpr qreal kStatusDotCoreRadius = 4.0;
constexpr qreal kStatusDotHaloMinRadius = 4.5;
constexpr qreal kStatusDotHaloMaxRadius = 7.5;
constexpr qreal kStatusDotHaloMaxAlpha = 0.35;
constexpr int kStatusDotPulseDurationMs = 1400;
constexpr int kProgressBarWidth = 200;
constexpr int kProgressBarHeight = 10;
constexpr int kProgressScale = 1000;
constexpr int kProgressAnimDurationMs = 140;
constexpr int kDrawerMinHeight = 84;
constexpr int kDrawerMaxHeight = 140;

[[nodiscard]] QString defaultRunningPhaseText(OperationKind kind) {
    switch (kind) {
    case OperationKind::Pack:
        return QStringLiteral("压缩中…");
    case OperationKind::Extract:
        return QStringLiteral("解压中…");
    case OperationKind::Verify:
        return QStringLiteral("校验中…");
    case OperationKind::Inspect:
    case OperationKind::Describe:
    case OperationKind::Detect:
        return QStringLiteral("读取中…");
    case OperationKind::Append:
        return QStringLiteral("追加中…");
    case OperationKind::Consolidate:
        return QStringLiteral("整理解压中…");
    case OperationKind::CheckSplice:
        return QStringLiteral("预检拼包…");
    case OperationKind::Splice:
        return QStringLiteral("拼包中…");
    case OperationKind::CheckSplit:
        return QStringLiteral("预检拆包…");
    case OperationKind::Split:
        return QStringLiteral("拆包中…");
    case OperationKind::None:
        break;
    }
    return QStringLiteral("处理中…");
}

[[nodiscard]] QString completedToneLabel(FooterBar::StatusTone tone) {
    switch (tone) {
    case FooterBar::StatusTone::Idle:
        return QStringLiteral("就绪");
    case FooterBar::StatusTone::Running:
        return QStringLiteral("处理中…");
    case FooterBar::StatusTone::Success:
        return QStringLiteral("完成");
    case FooterBar::StatusTone::Warning:
        return QStringLiteral("注意");
    case FooterBar::StatusTone::Cancelled:
        return QStringLiteral("已取消");
    case FooterBar::StatusTone::Error:
        return QStringLiteral("失败");
    }
    return QStringLiteral("就绪");
}

} // namespace

class FooterBar::StatusDotWidget final : public QWidget {
  public:
    explicit StatusDotWidget(QWidget *parent = nullptr)
        : QWidget(parent), pulseAnim_(new QVariantAnimation(this)) {
        setFixedSize(kStatusDotBoxSize, kStatusDotBoxSize);

        pulseAnim_->setDuration(kStatusDotPulseDurationMs);
        pulseAnim_->setStartValue(0.0);
        pulseAnim_->setEndValue(1.0);
        pulseAnim_->setEasingCurve(QEasingCurve::InOutSine);
        pulseAnim_->setLoopCount(-1);
        connect(pulseAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            pulsePhase_ = std::clamp(v.toReal(), 0.0, 1.0);
            update();
        });
    }

    void setColor(const QColor &color) {
        if (color_ == color) {
            return;
        }
        color_ = color;
        update();
    }

    void setRunning(bool running) {
        if (running_ == running) {
            syncPulseState();
            return;
        }
        running_ = running;
        syncPulseState();
    }

  protected:
    void showEvent(QShowEvent *event) override {
        QWidget::showEvent(event);
        syncPulseState();
    }

    void hideEvent(QHideEvent *event) override {
        QWidget::hideEvent(event);
        syncPulseState();
    }

    void paintEvent(QPaintEvent *event) override {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);

        const QPointF center(static_cast<qreal>(width()) * 0.5, static_cast<qreal>(height()) * 0.5);
        if (running_ && pulseAnim_->state() == QAbstractAnimation::Running) {
            constexpr qreal kPi = 3.14159265358979323846;
            const qreal wave = std::sin(kPi * pulsePhase_);
            const qreal haloRadius = kStatusDotHaloMinRadius +
                                     (kStatusDotHaloMaxRadius - kStatusDotHaloMinRadius) * wave;
            const qreal haloAlpha = kStatusDotHaloMaxAlpha * (1.0 - wave);
            if (haloAlpha > 0.005) {
                QColor haloColor = color_;
                haloColor.setAlphaF(static_cast<float>(haloAlpha));
                painter.setBrush(haloColor);
                painter.drawEllipse(center, haloRadius, haloRadius);
            }
        }

        painter.setBrush(color_);
        painter.drawEllipse(center, kStatusDotCoreRadius, kStatusDotCoreRadius);
    }

  private:
    void syncPulseState() {
        const bool shouldPulse = running_ && isVisible() && animationsEnabled();
        if (shouldPulse) {
            if (pulseAnim_->state() != QAbstractAnimation::Running) {
                pulsePhase_ = 0.0;
                pulseAnim_->start();
            }
        } else {
            if (pulseAnim_->state() == QAbstractAnimation::Running) {
                pulseAnim_->stop();
            }
            pulsePhase_ = 0.0;
            update();
        }
    }

    QColor color_;
    QVariantAnimation *pulseAnim_ = nullptr;
    bool running_ = false;
    qreal pulsePhase_ = 0.0;
};

class FooterBar::ElidedLabel final : public QLabel {
  public:
    explicit ElidedLabel(QWidget *parent = nullptr) : QLabel(parent) {
        setTextFormat(Qt::PlainText);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        setMinimumWidth(0);
    }

    void setFullText(const QString &text) {
        if (fullText_ == text) {
            return;
        }
        fullText_ = text;
        updateElidedText();
    }

    [[nodiscard]] QSize minimumSizeHint() const override {
        return QSize(0, QLabel::minimumSizeHint().height());
    }

  protected:
    void resizeEvent(QResizeEvent *event) override {
        QLabel::resizeEvent(event);
        updateElidedText();
    }

    void changeEvent(QEvent *event) override {
        QLabel::changeEvent(event);
        if (event != nullptr && event->type() == QEvent::FontChange) {
            updateElidedText();
        }
    }

  private:
    void updateElidedText() {
        const int availableWidth = std::max(0, contentsRect().width());
        if (availableWidth <= 0) {
            QLabel::setText(fullText_);
            setToolTip(QString());
            return;
        }
        const QString elided = fontMetrics().elidedText(fullText_, Qt::ElideRight, availableWidth);
        QLabel::setText(elided);
        setToolTip(elided != fullText_ ? plainToolTip(fullText_) : QString());
    }

    QString fullText_;
};

FooterBar::FooterBar(QWidget *parent)
    : QWidget(parent), tokens_(themeTokens(PaletteId::Cobalt, true)) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto *barWidget = new QWidget(this);
    barWidget->setObjectName(QStringLiteral("FooterBar"));
    barWidget->setAttribute(Qt::WA_StyledBackground, true);
    barWidget->setMinimumHeight(kFooterBarHeight);

    auto *barLayout = new QHBoxLayout(barWidget);
    barLayout->setContentsMargins(metrics::kSpace3, 0, metrics::kSpace3, 0);
    barLayout->setSpacing(metrics::kSpace3);

    auto *statusGroup = new QHBoxLayout();
    statusGroup->setContentsMargins(0, 0, 0, 0);
    statusGroup->setSpacing(metrics::kSpace1);

    statusDot_ = new StatusDotWidget(barWidget);
    statusGroup->addWidget(statusDot_, 0, Qt::AlignVCenter);

    const QFont kStatusBodyFont = uiFont();
    statusLabel_ = new QLabel(QStringLiteral("就绪"), barWidget);
    statusLabel_->setTextFormat(Qt::PlainText);
    QFont statusFont = kStatusBodyFont;
    statusFont.setWeight(QFont::DemiBold);
    statusLabel_->setFont(statusFont);
    statusLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    statusGroup->addWidget(statusLabel_, 0, Qt::AlignVCenter);
    barLayout->addLayout(statusGroup, 0);

    messageLabel_ = new ElidedLabel(barWidget);
    messageLabel_->setFont(kStatusBodyFont);
    messageLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    messageLabel_->setProperty("role", QStringLiteral("secondary"));
    barLayout->addWidget(messageLabel_, 1, Qt::AlignVCenter);

    progressBar_ = new QProgressBar(barWidget);
    progressBar_->setFixedWidth(kProgressBarWidth);
    progressBar_->setFixedHeight(kProgressBarHeight);
    progressBar_->setTextVisible(false);
    progressBar_->setRange(0, 0);
    progressBar_->setVisible(false);
    progressBar_->setAccessibleName(QStringLiteral("当前任务进度"));
    barLayout->addWidget(progressBar_, 0, Qt::AlignVCenter);

    const QFont kMono = monoFont();

    metricsLabel_ = new QLabel(barWidget);
    metricsLabel_->setTextFormat(Qt::PlainText);
    metricsLabel_->setFont(kMono);
    metricsLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    metricsLabel_->setProperty("role", QStringLiteral("muted"));
    metricsLabel_->setVisible(false);
    barLayout->addWidget(metricsLabel_, 0, Qt::AlignVCenter);

    metaSeparator_ = new QFrame(barWidget);
    metaSeparator_->setObjectName(QStringLiteral("NavSeparator"));
    metaSeparator_->setFrameShape(QFrame::VLine);
    metaSeparator_->setFixedHeight(14);
    metaSeparator_->setVisible(false);
    barLayout->addWidget(metaSeparator_, 0, Qt::AlignVCenter);

    metaLabel_ = new QLabel(barWidget);
    metaLabel_->setTextFormat(Qt::PlainText);
    metaLabel_->setFont(uiFont());
    metaLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    metaLabel_->setProperty("role", QStringLiteral("muted"));
    metaLabel_->setVisible(false);
    barLayout->addWidget(metaLabel_, 0, Qt::AlignVCenter);

    detailsButton_ = new QPushButton(QStringLiteral("详情"), barWidget);
    detailsButton_->setCheckable(true);
    detailsButton_->setProperty("variant", QStringLiteral("ghost"));
    detailsButton_->setProperty("size", QStringLiteral("sm"));
    detailsButton_->setVisible(false);
    detailsButton_->setIconSize(QSize(12, 12));
    detailsButton_->setAccessibleName(QStringLiteral("展开或收起任务详情抽屉"));
    connect(detailsButton_, &QPushButton::clicked, this,
            [this](bool checked) { setDetailsExpanded(checked); });
    barLayout->addWidget(detailsButton_, 0, Qt::AlignVCenter);

    cancelButton_ = new QPushButton(QStringLiteral("取消"), barWidget);
    cancelButton_->setProperty("size", QStringLiteral("sm"));
    cancelButton_->setVisible(false);
    cancelButton_->setEnabled(false);
    cancelButton_->setAccessibleName(QStringLiteral("取消当前执行中的任务"));
    connect(cancelButton_, &QPushButton::clicked, this, &FooterBar::handleCancelClicked);
    barLayout->addWidget(cancelButton_, 0, Qt::AlignVCenter);

    drawerWidget_ = new QWidget(this);
    drawerWidget_->setObjectName(QStringLiteral("FooterDrawer"));
    drawerWidget_->setAttribute(Qt::WA_StyledBackground, true);

    auto *drawerLayout = new QVBoxLayout(drawerWidget_);
    drawerLayout->setContentsMargins(12, 6, 12, 8);
    drawerLayout->setSpacing(0);

    detailEdit_ = new QPlainTextEdit(drawerWidget_);
    detailEdit_->setReadOnly(true);
    detailEdit_->setFrameShape(QFrame::NoFrame);
    detailEdit_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    detailEdit_->setFont(kMono);
    detailEdit_->setAccessibleName(QStringLiteral("任务详情输出"));
    detailEdit_->setMinimumHeight(kDrawerMinHeight);
    detailEdit_->setMaximumHeight(kDrawerMaxHeight);
    drawerLayout->addWidget(detailEdit_);

    drawerSection_ = new CollapsibleSection(drawerWidget_, this);
    drawerSection_->setExpandedImmediate(false);
    connect(drawerSection_, &CollapsibleSection::progressChanged, this, [this](qreal progress) {
        drawerChevronProgress_ = std::clamp(progress, 0.0, 1.0);
        if (detailsButton_ != nullptr) {
            detailsButton_->setIcon(
                makeRotatedChevronIcon(drawerChevronProgress_, tokens_.iconMuted, 12));
        }
    });

    rootLayout->addWidget(barWidget);
    rootLayout->addWidget(drawerSection_);

    applyThemeColors(tokens_);
}

void FooterBar::setIdleSummary(const QString &leftText, const QString &rightMetaText) {
    idleLeftText_ = leftText;
    rightMetaText_ = rightMetaText;
    metaLabel_->setText(rightMetaText_);

    if (running_) {
        return;
    }

    tone_ = StatusTone::Idle;
    hasElapsed_ = false;
    metricsVisible_ = false;
    statusLabel_->setText(QStringLiteral("就绪"));
    messageLabel_->setFullText(idleLeftText_);
    progressBar_->setVisible(false);
    animateProgressBar(progressBar_, 0, 0);
    cancelButton_->setVisible(false);
    cancelButton_->setEnabled(false);
    updateMetaVisibility();

    detailEdit_->clear();
    detailsButton_->setVisible(false);
    detailsExpanded_ = false;
    if (drawerSection_ != nullptr) {
        drawerSection_->setExpandedImmediate(false);
    }
    detailsButton_->setChecked(false);
    updateDetailsToggleVisual();

    updateStatusDotColor();
    updateDrawerSeverity();
}

void FooterBar::setMetaVisible(bool visible) {
    if (metaVisible_ == visible) {
        return;
    }
    metaVisible_ = visible;
    updateMetaVisibility();
}

void FooterBar::setRunningState(OperationKind kind, const QString &phaseText) {
    running_ = true;
    cancelling_ = false;
    tone_ = StatusTone::Running;
    hasDeterminateProgress_ = false;
    hasElapsed_ = true;
    progressDone_ = 0;
    progressTotal_ = 0;
    elapsedMs_ = 0;

    const QString labelText =
        phaseText.trimmed().isEmpty() ? defaultRunningPhaseText(kind) : phaseText.trimmed();
    statusLabel_->setText(labelText);
    messageLabel_->setFullText(kind == OperationKind::Consolidate
                                   ? QStringLiteral("正在解压原归档，随后进入重压进度")
                                   : QString());

    progressBar_->setRange(0, 0);
    animateProgressBar(progressBar_, 0, 0);
    progressBar_->setVisible(true);

    metricsVisible_ = true;
    updateMetaVisibility();
    updateMetricsLabel();

    detailEdit_->clear();
    detailsButton_->setVisible(false);
    detailsExpanded_ = false;
    if (drawerSection_ != nullptr) {
        drawerSection_->setExpandedImmediate(false);
    }
    detailsButton_->setChecked(false);
    updateDetailsToggleVisual();

    cancelButton_->setText(QStringLiteral("取消"));
    cancelButton_->setEnabled(true);
    cancelButton_->setVisible(true);

    updateStatusDotColor();
    updateDrawerSeverity();
}

void FooterBar::updateProgress(seedarc::experimental::ProgressPhase phase, OperationKind kind,
                               quint64 done, quint64 total) {
    if (!running_) {
        return;
    }

    statusLabel_->setText(progressPhaseText(phase, kind));
    messageLabel_->setFullText(QString());

    if (total == 0) {
        hasDeterminateProgress_ = false;
        progressDone_ = done;
        progressTotal_ = 0;
        if (progressBar_->minimum() != 0 || progressBar_->maximum() != 0) {
            progressBar_->setRange(0, 0);
        }
        animateProgressBar(progressBar_, 0, 0);
    } else {
        const quint64 clampedDone = std::min(done, total);
        hasDeterminateProgress_ = true;
        progressDone_ = clampedDone;
        progressTotal_ = total;

        int scaled = kProgressScale;
        if (clampedDone < total) {
            const double ratio = static_cast<double>(clampedDone) / static_cast<double>(total);
            scaled = std::clamp(
                static_cast<int>(std::floor(ratio * static_cast<double>(kProgressScale))), 0,
                kProgressScale - 1);
        }

        if (progressBar_->minimum() != 0 || progressBar_->maximum() != kProgressScale) {
            progressBar_->setRange(0, kProgressScale);
            progressBar_->setValue(0);
        }
        animateProgressBar(progressBar_, scaled, kProgressAnimDurationMs);
    }

    updateMetricsLabel();
}

void FooterBar::setCompletedState(StatusTone tone, const QString &headline,
                                  const QString &detailText, bool autoExpandDrawer,
                                  bool showElapsed) {
    running_ = false;
    cancelling_ = false;
    tone_ = tone;

    statusLabel_->setText(completedToneLabel(tone));
    messageLabel_->setFullText(headline);

    progressBar_->setVisible(false);
    animateProgressBar(progressBar_, 0, 0);
    if (showElapsed && hasElapsed_) {
        metricsLabel_->setText(QStringLiteral("用时 %1").arg(formatElapsedMs(elapsedMs_)));
        metricsVisible_ = true;
    } else {
        metricsVisible_ = false;
    }
    cancelButton_->setVisible(false);
    cancelButton_->setEnabled(false);
    updateMetaVisibility();

    const QString trimmedDetail = detailText.trimmed();
    detailEdit_->setPlainText(detailText);
    const bool hasDetails = !trimmedDetail.isEmpty();
    detailsButton_->setVisible(hasDetails);
    setDetailsExpanded(hasDetails && autoExpandDrawer);

    updateStatusDotColor();
    updateDrawerSeverity();
}

void FooterBar::setElapsedMs(qint64 elapsedMs) {
    elapsedMs_ = std::max<qint64>(0, elapsedMs);
    hasElapsed_ = true;
    if (running_) {
        updateMetricsLabel();
    } else if (tone_ != StatusTone::Idle) {
        metricsLabel_->setText(QStringLiteral("用时 %1").arg(formatElapsedMs(elapsedMs_)));
        metricsVisible_ = true;
        updateMetaVisibility();
    }
}

void FooterBar::setDetailsExpanded(bool expanded) {
    const bool canExpand = !detailEdit_->toPlainText().trimmed().isEmpty();
    detailsExpanded_ = expanded && canExpand;
    if (drawerSection_ != nullptr) {
        if (isVisible()) {
            drawerSection_->setExpanded(detailsExpanded_);
        } else {
            drawerSection_->setExpandedImmediate(detailsExpanded_);
        }
    }
    detailsButton_->setChecked(detailsExpanded_);
    updateDetailsToggleVisual();
}

void FooterBar::applyThemeColors(const ThemeTokens &tokens) {
    tokens_ = tokens;
    updateStatusDotColor();
    updateDetailsToggleVisual();
}

void FooterBar::updateStatusDotColor() {
    QColor dotColor = tokens_.ok;
    switch (tone_) {
    case StatusTone::Idle:
    case StatusTone::Success:
        dotColor = tokens_.ok;
        break;
    case StatusTone::Running:
        dotColor = tokens_.darkMode ? tokens_.accentFg : tokens_.accent;
        break;
    case StatusTone::Warning:
    case StatusTone::Cancelled:
        dotColor = tokens_.warn;
        break;
    case StatusTone::Error:
        dotColor = tokens_.err;
        break;
    }
    statusDot_->setColor(dotColor);
    statusDot_->setRunning(running_);
}

void FooterBar::updateMetricsLabel() {
    const QString elapsed = formatElapsedMs(elapsedMs_);
    if (hasDeterminateProgress_ && progressTotal_ > 0) {
        int percent = 100;
        if (progressDone_ < progressTotal_) {
            const double ratio =
                static_cast<double>(progressDone_) / static_cast<double>(progressTotal_);
            percent = std::clamp(static_cast<int>(std::floor(ratio * 100.0)), 0, 99);
        }
        metricsLabel_->setText(
            QStringLiteral("%1% · %2 / %3 · %4")
                .arg(percent)
                .arg(formatBytes(progressDone_), formatBytes(progressTotal_), elapsed));
        return;
    }

    if (progressDone_ > 0) {
        metricsLabel_->setText(QStringLiteral("%1 · %2").arg(formatBytes(progressDone_), elapsed));
        return;
    }

    metricsLabel_->setText(elapsed);
}

void FooterBar::updateMetaVisibility() {
    if (metricsLabel_ != nullptr) {
        metricsLabel_->setVisible(metricsVisible_);
    }
    const bool showMeta = metaVisible_ && !running_ && !rightMetaText_.isEmpty();
    if (metaLabel_ != nullptr) {
        metaLabel_->setVisible(showMeta);
    }
    if (metaSeparator_ != nullptr) {
        metaSeparator_->setVisible(showMeta && metricsVisible_);
    }
}

void FooterBar::updateDrawerSeverity() {
    if (drawerWidget_ == nullptr) {
        return;
    }
    QString severity;
    if (tone_ == StatusTone::Error) {
        severity = QStringLiteral("error");
    } else if (tone_ == StatusTone::Warning || tone_ == StatusTone::Cancelled) {
        severity = QStringLiteral("warn");
    }
    if (drawerWidget_->property("severity").toString() != severity) {
        drawerWidget_->setProperty("severity", severity);
        repolish(drawerWidget_);
    }
}

void FooterBar::updateDetailsToggleVisual() {
    detailsButton_->setText(detailsExpanded_ ? QStringLiteral("收起") : QStringLiteral("详情"));
    detailsButton_->setIcon(makeRotatedChevronIcon(drawerChevronProgress_, tokens_.iconMuted, 12));
}

void FooterBar::handleCancelClicked() {
    if (!running_ || cancelling_) {
        return;
    }
    cancelling_ = true;
    cancelButton_->setEnabled(false);
    cancelButton_->setText(QStringLiteral("正在取消…"));
    emit cancelRequested();
}

} // namespace seedarc::gui
