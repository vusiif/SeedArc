// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "path_utils.hpp"
#include "seedarc/solid_archive.hpp"
#include "theme.hpp"

#include <QString>
#include <QWidget>

#include <cstdint>

class QFrame;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;

namespace seedarc::gui {

class CollapsibleSection;

class FooterBar : public QWidget {
    Q_OBJECT

  public:
    enum class StatusTone : std::uint8_t {
        Idle,
        Running,
        Success,
        Warning,
        Error,
    };

    explicit FooterBar(QWidget *parent = nullptr);

    void setIdleSummary(const QString &leftText, const QString &rightMetaText);
    void setMetaVisible(bool visible);
    void setRunningState(OperationKind kind, const QString &phaseText);
    void updateProgress(seedarc::experimental::ProgressPhase phase, OperationKind kind,
                        quint64 done, quint64 total);
    void setCompletedState(StatusTone tone, const QString &headline, const QString &detailText,
                           bool autoExpandDrawer = false);
    void setElapsedMs(qint64 elapsedMs);
    void setDetailsExpanded(bool expanded);
    void applyThemeColors(const ThemeTokens &tokens);

    [[nodiscard]] StatusTone statusTone() const noexcept { return tone_; }
    [[nodiscard]] bool isDetailsExpanded() const noexcept { return detailsExpanded_; }

  signals:
    void cancelRequested();

  private:
    class StatusDotWidget;
    class ElidedLabel;

    void updateStatusDotColor();
    void updateMetricsLabel();
    void updateMetaVisibility();
    void updateDrawerSeverity();
    void updateDetailsToggleVisual();
    void handleCancelClicked();

    ThemeTokens tokens_;
    StatusTone tone_ = StatusTone::Idle;
    bool running_ = false;
    bool cancelling_ = false;
    bool detailsExpanded_ = false;
    bool metricsVisible_ = false;
    bool metaVisible_ = true;

    bool hasDeterminateProgress_ = false;
    bool hasElapsed_ = false;
    quint64 progressDone_ = 0;
    quint64 progressTotal_ = 0;
    qint64 elapsedMs_ = 0;

    QString idleLeftText_;
    QString rightMetaText_;

    StatusDotWidget *statusDot_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    ElidedLabel *messageLabel_ = nullptr;
    QProgressBar *progressBar_ = nullptr;
    QLabel *metricsLabel_ = nullptr;
    QFrame *metaSeparator_ = nullptr;
    QLabel *metaLabel_ = nullptr;
    QPushButton *detailsButton_ = nullptr;
    QPushButton *cancelButton_ = nullptr;

    QWidget *drawerWidget_ = nullptr;
    CollapsibleSection *drawerSection_ = nullptr;
    QPlainTextEdit *detailEdit_ = nullptr;
    qreal drawerChevronProgress_ = 0.0;
};

} // namespace seedarc::gui
