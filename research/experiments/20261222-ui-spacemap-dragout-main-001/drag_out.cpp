// SPDX-License-Identifier: GPL-3.0-or-later
// GUI-006 step zero: when does a drag from Qt ask for the file? The mime data makes the file only
// when it is read. Self test: the OLE data object Qt offers is given to Explorer's own drop target
// for a folder, stepping through DragEnter, DragOver and Drop. No mouse is moved.
// drag_out ask: the file is made at the first request. late: the path is given while hovering, the
// file made at a request during Drop. virtual: a name and a stream (CFSTR_FILECONTENTS), no path.
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QMimeData>
#include <QTemporaryDir>
#include <QUrl>

#include <windows.h>

#include <ole2.h>
#include <shlobj.h>

#include <cstdio>

static const char *g_step = "setup";
static QElapsedTimer g_clock;
static bool g_late = false;
static bool g_virtual = false;
static int g_streams = 0;

class LazyFile final : public QMimeData {
  public:
    explicit LazyFile(QString path) : path_(std::move(path)) {}
    mutable int made = 0;
    QStringList formats() const override { return {QStringLiteral("text/uri-list")}; }
    bool hasFormat(const QString &type) const override {
        return type == QStringLiteral("text/uri-list");
    }

  protected:
    QVariant retrieveData(const QString &type, QMetaType) const override {
        std::printf("%6lld ms  data asked for (%s) during %s\n", g_clock.elapsed(),
                    type.toUtf8().constData(), g_step);
        if ((!g_late || qstrcmp(g_step, "Drop") == 0) && made++ == 0) {
            QFile file(path_);
            if (file.open(QIODevice::WriteOnly)) {
                file.write("made on demand\n");
            }
        }
        return QVariant::fromValue(QList<QVariant>{QUrl::fromLocalFile(path_)});
    }

  private:
    QString path_;
};

// What the drag offers. A stand-in written for this test, not the object QDrag makes.
class Offer final : public IDataObject {
  public:
    explicit Offer(const LazyFile &mime) : mime_(mime) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        *out = id == IID_IUnknown || id == IID_IDataObject ? this : nullptr;
        return *out != nullptr ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC *format, STGMEDIUM *medium) override {
        if (QueryGetData(format) != S_OK) {
            return DV_E_FORMATETC;
        }
        if (format->cfFormat == descriptor()) {
            medium->tymed = TYMED_HGLOBAL;
            medium->pUnkForRelease = nullptr;
            medium->hGlobal = GlobalAlloc(GHND, sizeof(FILEGROUPDESCRIPTORW));
            auto *group = static_cast<FILEGROUPDESCRIPTORW *>(GlobalLock(medium->hGlobal));
            group->cItems = 1;
            group->fgd[0].dwFlags = static_cast<DWORD>(FD_UNICODE);
            wcscpy_s(group->fgd[0].cFileName, L"取出的文件.txt");
            GlobalUnlock(medium->hGlobal);
            std::printf("%6lld ms  name asked for during %s\n", g_clock.elapsed(), g_step);
            return S_OK;
        }
        if (format->cfFormat == contents()) {
            ++g_streams;
            std::printf("%6lld ms  CONTENTS asked for during %s\n", g_clock.elapsed(), g_step);
            medium->tymed = TYMED_ISTREAM;
            medium->pUnkForRelease = nullptr;
            const HRESULT hr = CreateStreamOnHGlobal(nullptr, TRUE, &medium->pstm);
            if (SUCCEEDED(hr)) {
                medium->pstm->Write("made on demand\n", 15, nullptr);
                medium->pstm->Seek({}, STREAM_SEEK_SET, nullptr);
            }
            return hr;
        }
        const QList<QUrl> urls = mime_.urls();
        if (urls.isEmpty()) {
            return E_FAIL;
        }
        const std::wstring name =
            QDir::toNativeSeparators(urls.first().toLocalFile()).toStdWString();
        const SIZE_T bytes = sizeof(DROPFILES) + (name.size() + 2) * sizeof(wchar_t);
        medium->tymed = TYMED_HGLOBAL;
        medium->pUnkForRelease = nullptr;
        medium->hGlobal = GlobalAlloc(GHND, bytes);
        auto *drop = static_cast<DROPFILES *>(GlobalLock(medium->hGlobal));
        drop->pFiles = sizeof(DROPFILES);
        drop->fWide = TRUE;
        memcpy(drop + 1, name.data(), name.size() * sizeof(wchar_t));
        GlobalUnlock(medium->hGlobal);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC *format) override {
        if (g_virtual) {
            return (format->cfFormat == descriptor() && (format->tymed & TYMED_HGLOBAL) != 0) ||
                           (format->cfFormat == contents() && (format->tymed & TYMED_ISTREAM) != 0)
                       ? S_OK
                       : DV_E_FORMATETC;
        }
        return format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL) != 0
                   ? S_OK
                   : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC *, FORMATETC *) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC *, STGMEDIUM *, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC **out) override {
        FORMATETC path{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        FORMATETC parts[]{{descriptor(), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
                          {contents(), nullptr, DVASPECT_CONTENT, 0, TYMED_ISTREAM}};
        if (direction != DATADIR_GET) {
            return E_NOTIMPL;
        }
        return g_virtual ? SHCreateStdEnumFmtEtc(2, parts, out)
                         : SHCreateStdEnumFmtEtc(1, &path, out);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA **) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

  private:
    static CLIPFORMAT descriptor() {
        return static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW));
    }
    static CLIPFORMAT contents() {
        return static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILECONTENTS));
    }
    const LazyFile &mime_;
};

int main(int argc, char **argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    g_late = argc > 1 && qstrcmp(argv[1], "late") == 0;
    g_virtual = argc > 1 && qstrcmp(argv[1], "virtual") == 0;
    std::printf("== %s\n", argc > 1 ? argv[1] : "ask");
    QApplication app(argc, argv);
    QTemporaryDir from, to;
    const QString source = from.filePath(QStringLiteral("取出的文件.txt"));
    LazyFile mime(source);
    Offer offer(mime);

    const std::wstring folder = QDir::toNativeSeparators(to.path()).toStdWString();
    IShellItem *item = nullptr;
    IDropTarget *target = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item));
    if (SUCCEEDED(hr)) {
        hr = item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&target));
    }
    if (FAILED(hr)) {
        std::printf("no drop target: %08lx\n", static_cast<unsigned long>(hr));
        return 1;
    }
    g_clock.start();
    DWORD effect = DROPEFFECT_COPY;
    g_step = "DragEnter";
    hr = target->DragEnter(&offer, MK_LBUTTON, {}, &effect);
    std::printf("%6lld ms  DragEnter %08lx effect %lu\n", g_clock.elapsed(),
                static_cast<unsigned long>(hr), effect);
    g_step = "DragOver";
    for (int i = 0; i < 20; ++i) {
        effect = DROPEFFECT_COPY;
        target->DragOver(MK_LBUTTON, {}, &effect);
    }
    std::printf("%6lld ms  20 x DragOver, asked %d times so far\n", g_clock.elapsed(), mime.made);
    g_step = "Drop";
    effect = DROPEFFECT_COPY;
    hr = target->Drop(&offer, 0, {}, &effect);
    std::printf("%6lld ms  Drop %08lx effect %lu\n", g_clock.elapsed(),
                static_cast<unsigned long>(hr), effect);
    const QString copied = to.filePath(QStringLiteral("取出的文件.txt"));
    for (int i = 0; i < 100 && !QFile::exists(copied); ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        Sleep(50);
    }
    std::printf("%6lld ms  copied: %s, asked %d times in all\n", g_clock.elapsed(),
                QFile::exists(copied) ? "yes" : "no", mime.made);
    target->Release();
    item->Release();
    return QFile::exists(copied) ? 0 : 1;
}
