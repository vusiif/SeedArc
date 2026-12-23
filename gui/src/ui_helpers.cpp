// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_helpers.hpp"

#include "path_utils.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>
#include <QWidget>

#include <algorithm>
#include <array>
#include <filesystem>
#include <system_error>

namespace seedarc::gui {

namespace {

constexpr std::uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
constexpr std::array<unsigned, 5> kJobPresets{1U, 2U, 4U, 8U, 16U};
constexpr std::array<std::uint64_t, 5> kMemBudgetPresets{
    1ULL * kGiB, 2ULL * kGiB, 4ULL * kGiB, 8ULL * kGiB, 16ULL * kGiB,
};

} // namespace

void repolish(QWidget *widget) {
    if (widget == nullptr || widget->style() == nullptr) {
        return;
    }
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

QLabel *makeFieldLabel(const QString &text, QWidget *parent, QWidget *buddy) {
    auto *label = new QLabel(text, parent);
    label->setProperty("role", QStringLiteral("sectionTitle"));
    label->setFont(uiFont());
    if (buddy != nullptr) {
        label->setBuddy(buddy);
    }
    return label;
}

QVBoxLayout *makeFieldGroup(const QString &labelText, QWidget *control, QWidget *parent,
                            const QString &tooltip, int innerSpacing) {
    auto *group = new QVBoxLayout();
    group->setContentsMargins(0, 0, 0, 0);
    group->setSpacing(innerSpacing);
    auto *label = makeFieldLabel(labelText, parent, control);
    label->setWordWrap(true);
    label->setMinimumWidth(0);
    if (!tooltip.isEmpty()) {
        label->setToolTip(tooltip);
    }
    group->addWidget(label);
    if (control != nullptr) {
        group->addWidget(control);
    }
    return group;
}

ElidedPathEdit::ElidedPathEdit(QWidget *parent) : QLineEdit(parent) {}

void ElidedPathEdit::paintEvent(QPaintEvent *event) {
    // While editing (focus) or with nothing to shorten, the stock line edit draws itself.
    const QString full = text();
    if (hasFocus() || full.isEmpty()) {
        QLineEdit::paintEvent(event);
        return;
    }
    QStyleOptionFrame opt;
    initStyleOption(&opt);
    QRect textRect = style()->subElementRect(QStyle::SE_LineEditContents, &opt, this);
    const QMargins margins = textMargins();
    textRect = textRect.marginsRemoved(margins).adjusted(2, 0, -2, 0); // Qt's horizontal margin
    // Side widgets (the clear button) sit over the right end of the contents rectangle.
    for (const auto *child : findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) {
        if (child->isVisible() && child->geometry().left() > textRect.center().x()) {
            textRect.setRight(std::min(textRect.right(), child->geometry().left() - 2));
        }
    }
    const QFontMetrics fm(font());
    if (fm.horizontalAdvance(full) <= textRect.width()) {
        QLineEdit::paintEvent(event);
        return;
    }
    QPainter painter(this);
    style()->drawPrimitive(QStyle::PE_PanelLineEdit, &opt, &painter, this);
    painter.setPen(
        palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::Text));
    painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                     fm.elidedText(full, Qt::ElideMiddle, textRect.width()));
}

QString plainToolTip(const QString &plainText) {
    if (plainText.isEmpty()) {
        return {};
    }
    return Qt::convertFromPlainText(plainText);
}

QString escapeButtonMnemonic(QString text) {
    text.replace(QLatin1Char('&'), QStringLiteral("&&"));
    return text;
}

void configureLineEditClearIcon(QLineEdit *edit, const ThemeTokens &tokens) {
    if (edit == nullptr) {
        return;
    }
    edit->setClearButtonEnabled(true);
    const QIcon icon = makeIcon(IconKind::Close, tokens.iconMuted, 12);
    for (QAction *action : edit->actions()) {
        if (action != nullptr) {
            action->setIcon(icon);
        }
    }
    for (QToolButton *button : edit->findChildren<QToolButton *>()) {
        if (button != nullptr) {
            button->setIcon(icon);
            button->setIconSize(QSize(12, 12));
        }
    }
}

void styleThemedMessageBox(QMessageBox *box, QAbstractButton *primaryButton,
                           QAbstractButton *destructiveButton) {
    if (box == nullptr) {
        return;
    }
    box->setTextFormat(Qt::PlainText);
    box->setWindowIcon(makeAppIcon());
    if (primaryButton != nullptr) {
        primaryButton->setProperty("variant", QStringLiteral("primary"));
        repolish(primaryButton);
    }
    if (destructiveButton != nullptr) {
        destructiveButton->setProperty("variant", QStringLiteral("destructive"));
        repolish(destructiveButton);
    }
}

void addDetails(QMessageBox *box, const QString &details) {
    if (details.isEmpty()) {
        return;
    }
    box->setDetailedText(details);
    for (QAbstractButton *button : box->buttons()) {
        if (box->buttonRole(button) != QMessageBox::ActionRole) {
            continue;
        }
        // Qt names it in English, again after every click.
        const auto name = [button]() { button->setText(QStringLiteral("详细信息")); };
        name();
        QObject::connect(button, &QAbstractButton::clicked, button, name, Qt::QueuedConnection);
    }
}

std::optional<QString> askArchivePassword(QWidget *parent, const QString &archivePath, bool wrong) {
    QInputDialog dialog(parent);
    dialog.setWindowTitle(wrong ? QStringLiteral("密码不正确") : QStringLiteral("需要密码"));
    dialog.setLabelText((wrong ? QStringLiteral("密码不正确，请重新输入「%1」的密码：")
                               : QStringLiteral("「%1」已加密，请输入密码："))
                            .arg(QFileInfo(archivePath).fileName()));
    dialog.setTextEchoMode(QLineEdit::Password);
    dialog.setOkButtonText(QStringLiteral("确定"));
    dialog.setCancelButtonText(QStringLiteral("取消"));
    const bool accepted = dialog.exec() == QDialog::Accepted;
    QString typed = dialog.textValue();
    dialog.setTextValue(QString());
    if (!accepted) {
        typed.fill(QChar(u'\0'));
        return std::nullopt;
    }
    return typed;
}

QMessageBox *makeExpansionWarning(QWidget *parent, std::uint64_t outputBytes,
                                  std::uint64_t archiveBytes, QPushButton *&continueButton) {
    QString ratioText;
    if (archiveBytes > 0) {
        const double ratio = static_cast<double>(outputBytes) / static_cast<double>(archiveBytes);
        ratioText = QStringLiteral("约 %1 倍").arg(QString::number(ratio, 'f', 1));
    } else {
        ratioText = QStringLiteral("极高（归档大小为 0）");
    }

    const QString message =
        QStringLiteral("检测到可疑的高膨胀率，继续解压可能会占用大量磁盘空间：\n\n"
                       "预计写入大小：%1\n"
                       "归档文件大小：%2\n"
                       "膨胀倍数：%3\n\n"
                       "是否确认继续解压？")
            .arg(formatBytesDetailed(outputBytes), formatBytesDetailed(archiveBytes), ratioText);

    auto *box = new QMessageBox(QMessageBox::Warning, QStringLiteral("可疑解压膨胀警告"), message,
                                QMessageBox::NoButton, parent);
    box->setTextFormat(Qt::PlainText);
    continueButton = box->addButton(QStringLiteral("继续解压"), QMessageBox::DestructiveRole);
    QPushButton *cancelBtn = box->addButton(QStringLiteral("取消解压"), QMessageBox::RejectRole);
    box->setDefaultButton(cancelBtn);
    box->setEscapeButton(cancelBtn);
    styleThemedMessageBox(box, nullptr, continueButton);
    box->setAttribute(Qt::WA_DeleteOnClose, true);
    return box;
}

void populateJobCombo(QComboBox *combo, const QString &autoLabel) {
    combo->clear();
    combo->addItem(autoLabel, QVariant());
    for (const unsigned jobs : kJobPresets) {
        combo->addItem(QStringLiteral("%1 线程").arg(jobs), QVariant::fromValue(jobs));
    }
}

void selectJobCombo(QComboBox *combo, std::optional<unsigned> jobs) {
    if (!jobs.has_value()) {
        combo->setCurrentIndex(0);
        return;
    }
    for (int i = 1; i < combo->count(); ++i) {
        if (combo->itemData(i, Qt::UserRole).toUInt() == *jobs) {
            combo->setCurrentIndex(i);
            return;
        }
    }
    combo->addItem(QStringLiteral("%1 线程").arg(*jobs), QVariant::fromValue(*jobs));
    combo->setCurrentIndex(combo->count() - 1);
}

void populateMemBudgetCombo(QComboBox *combo) {
    combo->clear();
    combo->addItem(QStringLiteral("按档位默认"), QVariant());
    for (const std::uint64_t bytes : kMemBudgetPresets) {
        combo->addItem(formatCompactByteLimit(bytes),
                       QVariant::fromValue(static_cast<quint64>(bytes)));
    }
}

void selectMemBudgetCombo(QComboBox *combo, std::optional<std::uint64_t> bytes) {
    if (!bytes.has_value()) {
        combo->setCurrentIndex(0);
        return;
    }
    const quint64 target = static_cast<quint64>(*bytes);
    for (int i = 1; i < combo->count(); ++i) {
        if (combo->itemData(i, Qt::UserRole).toULongLong() == target) {
            combo->setCurrentIndex(i);
            return;
        }
    }
    combo->addItem(formatCompactByteLimit(*bytes), QVariant::fromValue(target));
    combo->setCurrentIndex(combo->count() - 1);
}

QStringList localPaths(const QMimeData *mime) {
    QStringList paths;
    for (const QUrl &url : mime->urls()) {
        if (url.isLocalFile()) {
            paths += url.toLocalFile();
        }
    }
    return paths;
}

bool fsPathExists(const QString &path) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(toFsPath(path), ec);
    return !ec && std::filesystem::exists(status);
}

bool fsPathIsDirectory(const QString &path) {
    std::error_code ec;
    const bool isDir = std::filesystem::is_directory(toFsPath(path), ec);
    return !ec && isDir;
}

bool normalizedArchivePathsEqual(const QString &lhs, const QString &rhs) {
    const QString a = lhs.trimmed();
    const QString b = rhs.trimmed();
    if (a.isEmpty() || b.isEmpty()) {
        return a.isEmpty() && b.isEmpty();
    }
    const QString cleanA = QDir::cleanPath(QDir::fromNativeSeparators(a));
    const QString cleanB = QDir::cleanPath(QDir::fromNativeSeparators(b));
#ifdef _WIN32
    return cleanA.compare(cleanB, Qt::CaseInsensitive) == 0;
#else
    return cleanA == cleanB;
#endif
}

} // namespace seedarc::gui
