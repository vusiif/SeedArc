// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview_pane.hpp"

#include "motion.hpp"
#include "path_utils.hpp"
#include "ui_helpers.hpp"

#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QStringDecoder>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace seedarc::gui {

namespace {

constexpr int kAskDelayMs = 150;  // moving through the list does not start one after another
constexpr int kSlowDelayMs = 400; // quicker than this, no "being taken out" is shown
constexpr int kFadeMs = 120;
constexpr int kBigIcon = 56;
constexpr qint64 kTextBytes = 64 * 1024;
constexpr qint64 kImageFileBytes = qint64{256} << 20;
constexpr qint64 kImagePixels = 200'000'000;
constexpr int kImageSide = 1024; // enough for the pane on a dense screen

const QStringList &imageExtensions() {
    static const QStringList list{"png", "jpg", "jpeg", "gif",  "bmp", "webp", "tif", "tiff",
                                  "svg", "ico", "heic", "avif", "psd", "raw",  "cr2", "nef"};
    return list;
}

// Pixel formats only: a vector format such as SVG is a program of sorts, and slow at will.
const QStringList &readableImages() {
    static const QStringList list{"png", "jpg", "jpeg", "gif", "bmp", "webp", "tif", "tiff", "ico"};
    return list;
}

QString decodeText(const QByteArray &bytes) {
    if (const auto marked = QStringConverter::encodingForData(bytes)) {
        return QStringDecoder(*marked)(bytes);
    }
    QStringDecoder utf8(QStringConverter::Utf8); // keeps a character cut off at the end to itself
    QString text = utf8(bytes);
    if (!utf8.hasError()) {
        return text;
    }
    return QStringDecoder(QStringConverter::System)(bytes);
}

// Null, and `problem` says why, when there is nothing to show.
QImage readImage(QFile &file, int side, QString &problem) {
    QImageReader reader(&file);
    reader.setDecideFormatFromContent(true); // names lie
    reader.setAutoTransform(true);
    const QString format = QString::fromLatin1(reader.format());
    const QSize size = reader.size();
    const auto exceedsAllocationLimit = [&]() {
        const int mbLimit = QImageReader::allocationLimit();
        if (mbLimit <= 0 || reader.supportsOption(QImageIOHandler::ScaledSize)) {
            return false;
        }
        const QImage::Format imageFmt = reader.imageFormat();
        const int bits = imageFmt == QImage::Format_Invalid
                             ? 32
                             : QImage::toPixelFormat(imageFmt).bitsPerPixel();
        const qint64 bytesPerPixel = std::max<qint64>(4, (bits + 7) / 8);
        const qint64 pixels = qint64{size.width()} * size.height();
        const qint64 limitBytes = qint64{mbLimit} << 20;
        return pixels > limitBytes / bytesPerPixel;
    };
    QImage image;
    if (!readableImages().contains(format)) {
        problem = QStringLiteral("这种图片暂时不能预览，可以用默认程序打开。");
    } else if (!size.isValid() || size.isEmpty()) {
        problem = QStringLiteral("图片读不出来，可能已损坏。");
    } else if (file.size() > kImageFileBytes ||
               qint64{size.width()} * size.height() > kImagePixels || exceedsAllocationLimit()) {
        problem = QStringLiteral("图片太大，不在这里预览。");
    } else {
        if (size.width() > side || size.height() > side) {
            // Never to nothing: a very long image keeps at least one pixel across.
            reader.setScaledSize(
                size.scaled(side, side, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
        }
        if (!reader.read(&image) || image.isNull()) {
            image = {};
            const bool overLimit = reader.error() == QImageReader::InvalidDataError &&
                                   reader.errorString().contains(QStringLiteral("allocation limit"),
                                                                 Qt::CaseInsensitive);
            problem = overLimit ? QStringLiteral("图片太大，不在这里预览。")
                                : QStringLiteral("图片读不出来，可能已损坏。");
        }
    }
    return image;
}

// A label breaks lines at spaces only; a long run without any gets places to break.
QString breakable(QString name) {
    constexpr qsizetype longest = 120;
    constexpr int run = 16;
    if (name.size() > longest) {
        name = name.first(longest / 2) + QStringLiteral("…") + name.last(longest / 2);
    }
    QString out;
    int since = 0;
    for (qsizetype i = 0; i < name.size(); ++i) {
        out += name[i];
        since = name[i].isSpace() ? 0 : since + 1;
        if (since >= run && !name[i].isHighSurrogate()) {
            out += QChar(0x200B);
            since = 0;
        }
    }
    return out;
}

} // namespace

QColor folderIconColor(const ThemeTokens &tokens) {
    return QColor(tokens.darkMode ? 0xe9b550 : 0xb67a10);
}

PreviewKind previewKind(const QString &name) {
    static const QStringList text{"txt",  "md",    "log",        "csv",       "tsv",
                                  "json", "xml",   "html",       "htm",       "css",
                                  "js",   "ts",    "c",          "cc",        "cpp",
                                  "cxx",  "h",     "hpp",        "py",        "ini",
                                  "cfg",  "conf",  "toml",       "yaml",      "yml",
                                  "sh",   "bat",   "cmd",        "ps1",       "cs",
                                  "java", "kt",    "go",         "rs",        "sql",
                                  "srt",  "ass",   "nfo",        "tex",       "cue",
                                  "m3u",  "lua",   "rb",         "php",       "cmake",
                                  "diff", "patch", "properties", "gitignore", "gitattributes",
                                  "reg",  "vbs"};
    const QString ext = QFileInfo(name).suffix().toLower();
    if (readableImages().contains(ext)) {
        return PreviewKind::image;
    }
    // README, LICENSE and the like have no extension.
    return ext.isEmpty() || text.contains(ext) ? PreviewKind::text : PreviewKind::none;
}

IconKind fileIcon(const QString &name) {
    static const QStringList audio{"mp3", "flac", "wav", "ogg", "opus", "m4a", "aac", "ape", "wma"};
    static const QStringList video{"mp4", "mkv", "avi", "mov", "webm", "wmv", "flv", "m4v", "ts"};
    static const QStringList text{"txt",  "md",  "pdf",  "doc",  "docx", "odt",
                                  "rtf",  "xls", "xlsx", "csv",  "ppt",  "pptx",
                                  "html", "htm", "xml",  "json", "log",  "epub"};
    const QString ext = QFileInfo(name).suffix().toLower();
    if (imageExtensions().contains(ext)) {
        return IconKind::Image;
    }
    if (audio.contains(ext)) {
        return IconKind::Audio;
    }
    if (video.contains(ext)) {
        return IconKind::Video;
    }
    if (text.contains(ext)) {
        return IconKind::Document;
    }
    if (stripArchiveExtension(name) != name || ext == QStringLiteral("rar")) {
        return IconKind::Archive;
    }
    return IconKind::File;
}

Preview loadPreview(const QString &localPath, PreviewKind kind) {
    Preview preview;
    QFile file(localPath);
    if (!file.open(QIODevice::ReadOnly)) {
        preview.problem = QStringLiteral("读不了这个文件。");
        return preview;
    }
    if (kind == PreviewKind::text) {
        const QByteArray bytes = file.read(kTextBytes);
        if (!QStringConverter::encodingForData(bytes) && bytes.contains('\0')) {
            preview.problem = QStringLiteral("内容不是文字。");
            return preview;
        }
        preview.text = decodeText(bytes);
        preview.textCut = file.size() > bytes.size();
        if (bytes.isEmpty()) {
            preview.problem = QStringLiteral("这个文件是空的。");
        }
        return preview;
    }

    preview.image = readImage(file, kImageSide, preview.problem);
    return preview;
}

QImage loadThumbnail(const QString &localPath, int side) {
    QFile file(localPath);
    QString problem;
    return file.open(QIODevice::ReadOnly) ? readImage(file, side, problem) : QImage();
}

// Draws the image as large as fits, never larger than it is.
class PreviewPane::ImageView final : public QWidget {
  public:
    explicit ImageView(QWidget *parent) : QWidget(parent) {}
    void setImage(const QImage &image) {
        image_ = image;
        update();
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        if (image_.isNull()) {
            return;
        }
        QSizeF size = QSizeF(image_.size()) / devicePixelRatioF();
        if (size.width() > width() || size.height() > height()) {
            size.scale(QSizeF(this->size()), Qt::KeepAspectRatio);
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(
            QRectF(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size),
            image_);
    }

  private:
    QImage image_;
};

PreviewPane::PreviewPane(QWidget *parent)
    : QFrame(parent), askTimer_(new QTimer(this)), slowTimer_(new QTimer(this)) {
    setObjectName(QStringLiteral("PreviewPane"));
    setFixedWidth(kWidth);
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(metrics::kSpace4, metrics::kSpace4, metrics::kSpace4,
                               metrics::kSpace4);
    column->setSpacing(metrics::kSpace2);

    body_ = new QStackedWidget(this);
    icon_ = new QLabel(body_);
    icon_->setAlignment(Qt::AlignCenter);
    image_ = new ImageView(body_);
    text_ = new QPlainTextEdit(body_);
    text_->setReadOnly(true);
    text_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    text_->setAccessibleName(QStringLiteral("文件内容预览"));
    body_->addWidget(icon_);
    body_->addWidget(image_);
    body_->addWidget(text_);
    column->addWidget(body_, 1);

    const auto addLabel = [this, column](const char *role) {
        auto *label = new QLabel(this);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setProperty("role", QString::fromLatin1(role));
        column->addWidget(label);
        return label;
    };
    name_ = addLabel("archiveName");
    details_ = addLabel("muted");
    hint_ = addLabel("muted");
    loadButton_ = new QPushButton(QStringLiteral("预览"), this);
    openButton_ = new QPushButton(QStringLiteral("打开"), this);
    auto *buttons = new QHBoxLayout();
    buttons->setSpacing(metrics::kSpace2);
    buttons->addWidget(openButton_);
    buttons->addWidget(loadButton_);
    buttons->addStretch(1);
    column->addLayout(buttons);

    askTimer_->setSingleShot(true);
    askTimer_->setInterval(kAskDelayMs);
    slowTimer_->setSingleShot(true);
    slowTimer_->setInterval(kSlowDelayMs);
    connect(askTimer_, &QTimer::timeout, this, &PreviewPane::ask);
    connect(slowTimer_, &QTimer::timeout, this, [this]() { setHint(QStringLiteral("正在取出…")); });
    connect(loadButton_, &QPushButton::clicked, this, &PreviewPane::ask);
    connect(openButton_, &QPushButton::clicked, this, [this]() { emit openRequested(item_.path); });
    showMessage({});
}

void PreviewPane::setHint(const QString &text) {
    hint_->setText(text);
    hint_->setVisible(!text.isEmpty());
}

void PreviewPane::drop() {
    askTimer_->stop();
    slowTimer_->stop();
    if (std::exchange(asked_, false)) {
        emit contentDropped();
    }
}

void PreviewPane::change(const std::function<void()> &what) {
    crossfade(this, rect().adjusted(1, 0, 0, 0), what, kFadeMs); // not the line on its left
}

void PreviewPane::showMessage(const QString &text) {
    change([&]() { clearTo(text); });
}

void PreviewPane::clearTo(const QString &text) {
    drop();
    item_ = {};
    done_ = false;
    icon_->clear();
    body_->setCurrentWidget(icon_);
    image_->setImage({});
    text_->clear();
    name_->clear();
    name_->hide();
    details_->hide();
    loadButton_->hide();
    openButton_->hide();
    setHint(text);
}

void PreviewPane::showItem(const Item &item) {
    if (item.path == item_.path && !item.path.isEmpty()) {
        return;
    }
    change([&]() {
        clearTo({});
        item_ = item;
        name_->setText(breakable(item.path.section(QLatin1Char('/'), -1)));
        name_->show();
        details_->setText(item.details);
        details_->show();
        openButton_->setVisible(!item.folder);
        openButton_->setToolTip(hasArchiveName(item.path)
                                    ? QStringLiteral("在这个窗口里打开，看看里面有什么")
                                    : QStringLiteral("用默认程序打开，改动不会存回压缩包"));
        updateIcon();
        askIfCheap();
    });
}

void PreviewPane::askIfCheap() {
    if (item_.path.isEmpty() || item_.folder || done_ || asked_ ||
        previewKind(item_.path) == PreviewKind::none) {
        return;
    }
    if (item_.decodeBytes <= kAutoDecodeBytes) {
        if (isVisible()) {
            askTimer_->start();
        }
    } else {
        setHint(QStringLiteral("预览要先解出 %1").arg(formatBytes(item_.decodeBytes)));
        loadButton_->show();
    }
}

void PreviewPane::ask() {
    askTimer_->stop();
    loadButton_->hide();
    setHint({});
    asked_ = true;
    slowTimer_->start();
    emit contentWanted(item_.path);
}

void PreviewPane::showContent(const QString &path, const Preview &preview) {
    if (path != item_.path || !asked_) {
        return;
    }
    if (!preview.problem.isEmpty()) {
        showProblem(path, preview.problem);
        return;
    }
    asked_ = false;
    done_ = true;
    slowTimer_->stop();
    change([&]() {
        if (!preview.image.isNull()) {
            image_->setImage(preview.image);
            body_->setCurrentWidget(image_);
            setHint({});
            return;
        }
        text_->setPlainText(preview.text);
        body_->setCurrentWidget(text_);
        setHint(preview.textCut ? QStringLiteral("只显示开头一部分") : QString());
    });
}

void PreviewPane::showProblem(const QString &path, const QString &problem) {
    if (path != item_.path || !asked_) {
        return;
    }
    asked_ = false;
    done_ = true;
    slowTimer_->stop();
    setHint(problem);
}

void PreviewPane::updateIcon() {
    if (item_.path.isEmpty()) {
        return;
    }
    const ThemeTokens &tokens = activeThemeTokens();
    icon_->setPixmap(makeIcon(item_.folder ? IconKind::Folder : fileIcon(item_.path),
                              item_.folder ? folderIconColor(tokens) : tokens.iconMuted, kBigIcon)
                         .pixmap(QSize(kBigIcon, kBigIcon), devicePixelRatioF()));
}

void PreviewPane::applyColors() { updateIcon(); }

// Hidden, it takes nothing out; shown again, it catches up.
void PreviewPane::hideEvent(QHideEvent *event) {
    drop();
    QFrame::hideEvent(event);
}

void PreviewPane::showEvent(QShowEvent *event) {
    QFrame::showEvent(event);
    askIfCheap();
}

} // namespace seedarc::gui
