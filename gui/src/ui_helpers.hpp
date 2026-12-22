// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "theme.hpp"

#include <QLineEdit>
#include <QString>

#include <cstdint>
#include <optional>

class QAbstractButton;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QMessageBox;
class QMimeData;
class QPushButton;
class QVBoxLayout;
class QWidget;

namespace seedarc::gui {

void repolish(QWidget *widget);

[[nodiscard]] QLabel *makeFieldLabel(const QString &text, QWidget *parent,
                                     QWidget *buddy = nullptr);
// Groups a field label and its control tightly (inner = 4px) so parent layouts enforce outer >
// inner (§3.6).
[[nodiscard]] QVBoxLayout *makeFieldGroup(const QString &labelText, QWidget *control,
                                          QWidget *parent, const QString &tooltip = QString(),
                                          int innerSpacing = metrics::kSpace1);
// A card's heading: its title, and under it one muted line saying what the card is about
// (in place of a coloured badge).
[[nodiscard]] QVBoxLayout *makeCardHeading(const QString &title, const QString &subtitle,
                                           QWidget *parent);

// A path field that, when not being edited, shortens a long path in the middle so the file name
// stays readable. text() is always the full path; only the painting changes.
class ElidedPathEdit : public QLineEdit {
  public:
    explicit ElidedPathEdit(QWidget *parent = nullptr);

  protected:
    void paintEvent(QPaintEvent *event) override;
};

// Renders plain multi-line text with comfortable 150% line-height (§4.5).
void setProseText(QLabel *label, const QString &plainText);
// Escapes untrusted plain text for QToolTip so Qt never interprets embedded HTML tags.
[[nodiscard]] QString plainToolTip(const QString &plainText);
// Escapes '&' as '&&' so dynamic file/folder names on QPushButton do not become mnemonics.
[[nodiscard]] QString escapeButtonMnemonic(QString text);
// Replaces Qt Fusion's heavy circular clear icon with the crisp outline IconKind::Close (§2.7.1).
void configureLineEditClearIcon(QLineEdit *edit, const ThemeTokens &tokens);
// Applies SeedArc button hierarchy (primary / destructive / secondary) to a QMessageBox (§2.8,
// §8.1).
void styleThemedMessageBox(QMessageBox *box, QAbstractButton *primaryButton = nullptr,
                           QAbstractButton *destructiveButton = nullptr);

// Asks for the password of an encrypted archive (`wrong`: the last one did not fit); nullopt when
// the user cancels. Runs its own event loop. The caller wipes the result.
[[nodiscard]] std::optional<QString> askArchivePassword(QWidget *parent, const QString &archivePath,
                                                        bool wrong);
// The question for OperationRunner::expansionConfirmationRequired, not yet shown; it deletes
// itself when closed. The answer is yes only when `continueButton` was clicked.
[[nodiscard]] QMessageBox *makeExpansionWarning(QWidget *parent, std::uint64_t outputBytes,
                                                std::uint64_t archiveBytes,
                                                QPushButton *&continueButton);

[[nodiscard]] QLabel *makeKvValue(QWidget *parent, bool mono = false);
[[nodiscard]] QHBoxLayout *makeKvRow(const QString &keyText, QLabel *valueLabel, QWidget *parent);
[[nodiscard]] QLabel *makeRecipeLineLabel(QWidget *parent);

[[nodiscard]] QString formatRatioPercent(std::uint64_t compressedBytes, std::uint64_t originalBytes,
                                         int decimals = 1);

void populateJobCombo(QComboBox *combo, const QString &autoLabel);
void selectJobCombo(QComboBox *combo, std::optional<unsigned> jobs);

void populateMemBudgetCombo(QComboBox *combo);
void selectMemBudgetCombo(QComboBox *combo, std::optional<std::uint64_t> bytes);

[[nodiscard]] bool fsPathExists(const QString &path);
[[nodiscard]] bool fsPathIsDirectory(const QString &path);

[[nodiscard]] QString ensureSarcExtension(QString path);
[[nodiscard]] QString archiveStemFromPath(const QString &archivePath);
[[nodiscard]] QString suggestDerivedArchivePath(const QString &sourcePath, const QString &suffix);
[[nodiscard]] bool normalizedArchivePathsEqual(const QString &lhs, const QString &rhs);
[[nodiscard]] bool pathsReferToSameFile(const QString &lhs, const QString &rhs);
[[nodiscard]] std::optional<QString> extractSingleDroppedSarc(const QMimeData *mimeData);

} // namespace seedarc::gui
