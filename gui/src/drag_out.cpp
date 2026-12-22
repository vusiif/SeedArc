// SPDX-License-Identifier: GPL-3.0-or-later
#include "drag_out.hpp"

#include "path_utils.hpp"
#include "seedarc/archive_path.hpp"

#include <QFile>

#include <algorithm>
#include <exception>
#include <string>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <ole2.h>
#include <shldisp.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#endif

namespace seedarc::gui {

// ---- the extraction behind a drag ---------------------------------------------------------------

DragOut::DragOut(TakeRequest request, std::vector<SubtreeItem> items, QString directory,
                 Callbacks callbacks)
    : request_(std::move(request)), items_(std::move(items)), directory_(std::move(directory)),
      zone_(markedZone(request_.archive)), callbacks_(std::move(callbacks)) {}

DragOut::~DragOut() {
    close();
    (void)removeTree(directory_);
}

QString DragOut::refusal(const std::vector<SubtreeItem> &items) {
    constexpr qsizetype kMaxName = 259; // of FILEDESCRIPTORW, without the terminator
    if (items.empty()) {
        return QStringLiteral("没有可以拖出的文件");
    }
    if (items.size() > kMaxItems) {
        return QStringLiteral("文件太多，拖不出去，请用“解压到…”");
    }
    for (const SubtreeItem &item : items) {
        if (item.name.size() > kMaxName) {
            return QStringLiteral("有的文件路径太长，拖不出去，请用“解压到…”");
        }
        if (!seedarc::experimental::validate_archive_path(item.name.toStdString())) {
            return QStringLiteral("有的文件名在 Windows 上不能用，拖不出去");
        }
    }
    return {};
}

void DragOut::start() {
    const std::scoped_lock lock(mutex_);
    if (state_ != State::idle) {
        return;
    }
    try {
        worker_ = std::thread([this]() { run(); });
        state_ = State::running;
    } catch (const std::exception &) {
        state_ = State::failed;
    }
}

void DragOut::run() {
    Taken taken;
    try {
        callbacks_.started();
        taken = takeOut(request_, directory_, stop_, callbacks_.progress);
    } catch (const std::exception &e) {
        taken.problem = QString::fromUtf8(e.what());
    }
    wipePassword(request_.password);
    {
        const std::scoped_lock lock(mutex_);
        state_ = taken.problem.isEmpty() ? State::done : State::failed;
    }
    changed_.notify_all();
    callbacks_.finished(taken, cancelled_);
}

std::optional<QString> DragOut::waitFor(std::size_t item) {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this]() { return state_ != State::running; });
    if (state_ != State::done || item >= items_.size()) {
        return std::nullopt;
    }
    return directory_ + QLatin1Char('/') + items_[item].path;
}

void DragOut::cancel() {
    cancelled_ = true;
    stop_.request_stop();
    const std::scoped_lock lock(mutex_);
    if (state_ == State::idle) {
        state_ = State::failed;
    }
}

void DragOut::close() {
    cancel();
    if (worker_.joinable()) {
        worker_.join();
    }
    wipePassword(request_.password);
}

bool DragOut::isBusy() const {
    const std::scoped_lock lock(mutex_);
    return state_ == State::running || copying_;
}

#ifdef _WIN32

// ---- what the other program sees ----------------------------------------------------------------

namespace {

using Microsoft::WRL::ChainInterfaces;
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

constexpr ULONG kCopyChunk = 1U << 20;

CLIPFORMAT format(const wchar_t *name) {
    return static_cast<CLIPFORMAT>(RegisterClipboardFormatW(name));
}

HGLOBAL globalCopy(const void *data, std::size_t bytes) {
    HGLOBAL global = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (global == nullptr) {
        return nullptr;
    }
    void *to = GlobalLock(global);
    if (to == nullptr) {
        GlobalFree(global);
        return nullptr;
    }
    std::copy_n(static_cast<const std::byte *>(data), bytes, static_cast<std::byte *>(to));
    GlobalUnlock(global);
    return global;
}

// One dragged file. It lives in the multithreaded apartment, so waiting for the extraction holds
// up a thread of COM's and not the window's.
class ItemStream final : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
                                             ChainInterfaces<IStream, ISequentialStream>> {
  public:
    ItemStream(std::shared_ptr<DragOut> drag, std::size_t item)
        : drag_(std::move(drag)), item_(item) {}

    IFACEMETHODIMP Read(void *buffer, ULONG bytes, ULONG *got) override {
        if (got != nullptr) {
            *got = 0;
        }
        const std::scoped_lock lock(mutex_);
        if (const HRESULT hr = open(); FAILED(hr)) {
            return hr;
        }
        if (drag_->isCancelled()) {
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }
        const qint64 n = file_.seek(at_) ? file_.read(static_cast<char *>(buffer), bytes) : -1;
        if (n < 0) {
            return STG_E_READFAULT;
        }
        at_ += n;
        if (got != nullptr) {
            *got = static_cast<ULONG>(n);
        }
        return static_cast<ULONG>(n) == bytes ? S_OK : S_FALSE;
    }

    IFACEMETHODIMP Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *now) override {
        const std::scoped_lock lock(mutex_);
        qint64 base = 0;
        if (origin == STREAM_SEEK_CUR) {
            base = at_;
        } else if (origin == STREAM_SEEK_END) {
            if (const HRESULT hr = open(); FAILED(hr)) {
                return hr;
            }
            base = file_.size();
        } else if (origin != STREAM_SEEK_SET) {
            return STG_E_INVALIDFUNCTION;
        }
        if (move.QuadPart < -base || move.QuadPart > INT64_MAX - base) {
            return STG_E_INVALIDFUNCTION;
        }
        at_ = base + move.QuadPart;
        if (now != nullptr) {
            now->QuadPart = static_cast<ULONGLONG>(at_);
        }
        return S_OK;
    }

    IFACEMETHODIMP CopyTo(IStream *to, ULARGE_INTEGER bytes, ULARGE_INTEGER *read,
                          ULARGE_INTEGER *written) override {
        if (to == nullptr) {
            return STG_E_INVALIDPOINTER;
        }
        std::vector<char> buffer(kCopyChunk);
        ULARGE_INTEGER in{};
        ULARGE_INTEGER out{};
        HRESULT hr = S_OK;
        while (in.QuadPart < bytes.QuadPart) {
            ULONG got = 0;
            hr = Read(
                buffer.data(),
                static_cast<ULONG>(std::min<ULONGLONG>(kCopyChunk, bytes.QuadPart - in.QuadPart)),
                &got);
            if (FAILED(hr) || got == 0) {
                break;
            }
            in.QuadPart += got;
            ULONG put = 0;
            hr = to->Write(buffer.data(), got, &put);
            out.QuadPart += put;
            if (FAILED(hr) || put != got) {
                hr = FAILED(hr) ? hr : STG_E_MEDIUMFULL;
                break;
            }
        }
        if (read != nullptr) {
            *read = in;
        }
        if (written != nullptr) {
            *written = out;
        }
        return FAILED(hr) ? hr : S_OK;
    }

    IFACEMETHODIMP Stat(STATSTG *stat, DWORD flags) override {
        if (stat == nullptr) {
            return STG_E_INVALIDPOINTER;
        }
        *stat = {};
        const std::scoped_lock lock(mutex_);
        if (const HRESULT hr = open(); FAILED(hr)) {
            return hr;
        }
        stat->type = STGTY_STREAM;
        stat->cbSize.QuadPart = static_cast<ULONGLONG>(file_.size());
        stat->grfMode = STGM_READ;
        if ((flags & STATFLAG_NONAME) == 0) {
            const std::wstring name =
                drag_->items()[item_].name.section(QLatin1Char('/'), -1).toStdWString();
            return SHStrDupW(name.c_str(), &stat->pwcsName);
        }
        return S_OK;
    }

    IFACEMETHODIMP Write(const void *, ULONG, ULONG *) override { return STG_E_ACCESSDENIED; }
    IFACEMETHODIMP SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    IFACEMETHODIMP Commit(DWORD) override { return S_OK; }
    IFACEMETHODIMP Revert() override { return S_OK; }
    IFACEMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override {
        return STG_E_INVALIDFUNCTION;
    }
    IFACEMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override {
        return STG_E_INVALIDFUNCTION;
    }
    IFACEMETHODIMP Clone(IStream **) override { return E_NOTIMPL; }

  private:
    HRESULT open() {
        if (file_.isOpen()) {
            return S_OK;
        }
        const auto path = drag_->waitFor(item_);
        if (!path) {
            return drag_->isCancelled() ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : STG_E_READFAULT;
        }
        file_.setFileName(*path);
        return file_.open(QIODevice::ReadOnly | QIODevice::Unbuffered) ? S_OK : STG_E_FILENOTFOUND;
    }

    const std::shared_ptr<DragOut> drag_; // released after file_ is closed
    const std::size_t item_;
    std::mutex mutex_;
    QFile file_;
    qint64 at_ = 0;
};

// Makes the stream in the multithreaded apartment and returns what this thread may use of it.
// Given on to another process it leads there directly.
HRESULT makeStream(const std::shared_ptr<DragOut> &drag, std::size_t item, IStream **out) {
    static const HRESULT apartment = [] {
        CO_MTA_USAGE_COOKIE cookie = nullptr;
        return CoIncrementMTAUsage(&cookie); // for as long as the process runs
    }();
    if (FAILED(apartment)) {
        return apartment;
    }
    IStream *packet = nullptr;
    HRESULT hr = E_FAIL;
    try {
        std::thread([&]() {
            hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(hr)) {
                return;
            }
            {
                const ComPtr<ItemStream> stream = Make<ItemStream>(drag, item);
                hr = stream
                         ? CoMarshalInterThreadInterfaceInStream(IID_IStream, stream.Get(), &packet)
                         : E_OUTOFMEMORY;
            }
            CoUninitialize();
        }).join();
    } catch (const std::exception &) {
        return E_OUTOFMEMORY;
    }
    return FAILED(hr) ? hr : CoGetInterfaceAndReleaseStream(packet, IID_PPV_ARGS(out));
}

class DragData final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDataObject, IDataObjectAsyncCapability> {
  public:
    explicit DragData(std::shared_ptr<DragOut> drag) : drag_(std::move(drag)) {}
    ~DragData() override {
        drag_->setCopying(false);
        for (Stored &s : stored_) {
            ReleaseStgMedium(&s.medium);
        }
    }

    IFACEMETHODIMP GetData(FORMATETC *asked, STGMEDIUM *medium) override {
        if (asked == nullptr || medium == nullptr) {
            return E_INVALIDARG;
        }
        *medium = {};
        if (const Stored *s = find(*asked)) {
            return copy(*s, medium);
        }
        if (const HRESULT hr = QueryGetData(asked); hr != S_OK) {
            return hr;
        }
        if (asked->cfFormat == contents_) {
            return content(asked->lindex, medium);
        }
        medium->tymed = TYMED_HGLOBAL;
        if (asked->cfFormat == descriptor_) {
            const std::vector<std::byte> names = descriptor();
            medium->hGlobal = globalCopy(names.data(), names.size());
        } else {
            const DWORD zone = *drag_->zone();
            medium->hGlobal = globalCopy(&zone, sizeof(zone));
        }
        return medium->hGlobal != nullptr ? S_OK : E_OUTOFMEMORY;
    }

    IFACEMETHODIMP QueryGetData(FORMATETC *asked) override {
        if (asked == nullptr) {
            return E_INVALIDARG;
        }
        if (find(*asked) != nullptr) {
            return S_OK;
        }
        for (const FORMATETC &own : formats()) {
            if (own.cfFormat == asked->cfFormat) {
                return (own.tymed & asked->tymed) != 0 ? S_OK : DV_E_TYMED;
            }
        }
        return DV_E_FORMATETC;
    }

    // What the shell keeps here while dragging: the picture under the pointer and the like.
    IFACEMETHODIMP SetData(FORMATETC *given, STGMEDIUM *medium, BOOL release) override {
        if (given == nullptr || medium == nullptr) {
            return E_INVALIDARG;
        }
        if (release == FALSE ||
            (medium->tymed != TYMED_HGLOBAL && medium->tymed != TYMED_ISTREAM)) {
            return E_NOTIMPL;
        }
        for (const FORMATETC &own : formats()) {
            if (own.cfFormat == given->cfFormat) {
                return DV_E_FORMATETC;
            }
        }
        std::erase_if(stored_, [given](Stored &s) {
            const bool same = s.format.cfFormat == given->cfFormat;
            if (same) {
                ReleaseStgMedium(&s.medium);
            }
            return same;
        });
        Stored kept{*given, *medium};
        kept.format.ptd = nullptr;
        kept.format.tymed = medium->tymed;
        stored_.push_back(kept);
        return S_OK;
    }

    IFACEMETHODIMP EnumFormatEtc(DWORD direction, IEnumFORMATETC **out) override {
        if (direction != DATADIR_GET) {
            return E_NOTIMPL;
        }
        std::vector<FORMATETC> all = formats();
        for (const Stored &s : stored_) {
            all.push_back(s.format);
        }
        return SHCreateStdEnumFmtEtc(static_cast<UINT>(all.size()), all.data(), out);
    }

    IFACEMETHODIMP GetDataHere(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetCanonicalFormatEtc(FORMATETC *, FORMATETC *out) override {
        if (out != nullptr) {
            out->ptd = nullptr;
        }
        return E_NOTIMPL;
    }
    IFACEMETHODIMP DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    IFACEMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP EnumDAdvise(IEnumSTATDATA **) override { return OLE_E_ADVISENOTSUPPORTED; }

    // Lets the other program copy in the background instead of holding up both windows.
    IFACEMETHODIMP SetAsyncMode(BOOL async) override {
        async_ = async;
        return S_OK;
    }
    IFACEMETHODIMP GetAsyncMode(BOOL *async) override {
        if (async == nullptr) {
            return E_INVALIDARG;
        }
        *async = async_;
        return S_OK;
    }
    IFACEMETHODIMP StartOperation(IBindCtx *) override {
        drag_->setCopying(true);
        return S_OK;
    }
    IFACEMETHODIMP InOperation(BOOL *running) override {
        if (running == nullptr) {
            return E_INVALIDARG;
        }
        *running = drag_->isCopying() ? TRUE : FALSE;
        return S_OK;
    }
    IFACEMETHODIMP EndOperation(HRESULT, IBindCtx *, DWORD) override {
        drag_->setCopying(false);
        return S_OK;
    }

  private:
    struct Stored {
        FORMATETC format;
        STGMEDIUM medium;
    };

    [[nodiscard]] std::vector<FORMATETC> formats() const {
        std::vector<FORMATETC> all{
            {descriptor_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
            {contents_, nullptr, DVASPECT_CONTENT, -1, TYMED_ISTREAM},
        };
        if (drag_->zone()) {
            all.push_back({zone_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL});
        }
        return all;
    }

    [[nodiscard]] const Stored *find(const FORMATETC &asked) const {
        const auto it = std::ranges::find_if(stored_, [&asked](const Stored &s) {
            return s.format.cfFormat == asked.cfFormat && (s.format.tymed & asked.tymed) != 0;
        });
        return it != stored_.end() ? &*it : nullptr;
    }

    static HRESULT copy(const Stored &s, STGMEDIUM *medium) {
        if (s.medium.tymed == TYMED_ISTREAM) {
            medium->pstm = s.medium.pstm;
            medium->pstm->AddRef();
        } else {
            const SIZE_T bytes = GlobalSize(s.medium.hGlobal);
            const void *data = GlobalLock(s.medium.hGlobal);
            medium->hGlobal = data != nullptr ? globalCopy(data, bytes) : nullptr;
            GlobalUnlock(s.medium.hGlobal);
            if (medium->hGlobal == nullptr) {
                return E_OUTOFMEMORY;
            }
        }
        medium->tymed = s.medium.tymed;
        return S_OK;
    }

    [[nodiscard]] std::vector<std::byte> descriptor() const {
        const auto &items = drag_->items();
        std::vector<std::byte> bytes(sizeof(FILEGROUPDESCRIPTORW) +
                                     (items.size() - 1) * sizeof(FILEDESCRIPTORW));
        auto *group = reinterpret_cast<FILEGROUPDESCRIPTORW *>(bytes.data());
        group->cItems = static_cast<UINT>(items.size());
        for (std::size_t i = 0; i < items.size(); ++i) {
            const SubtreeItem &item = items[i];
            FILEDESCRIPTORW &to = group->fgd[i];
            to.dwFlags = static_cast<DWORD>(FD_UNICODE) | FD_ATTRIBUTES | FD_PROGRESSUI;
            to.dwFileAttributes = item.folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            if (!item.folder && item.bytes != 0) { // 0 may mean not known
                to.dwFlags |= FD_FILESIZE;
                to.nFileSizeHigh = static_cast<DWORD>(item.bytes >> 32);
                to.nFileSizeLow = static_cast<DWORD>(item.bytes);
            }
            // FILETIME counts 100 ns from 1601.
            constexpr std::int64_t unixEpoch = 116'444'736'000'000'000;
            if (item.modified != ArchiveBrowserModel::kNoTime && item.modified / 100 > -unixEpoch) {
                const auto ticks = static_cast<std::uint64_t>(item.modified / 100 + unixEpoch);
                to.dwFlags |= FD_WRITESTIME;
                to.ftLastWriteTime = {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
            }
            const std::wstring name =
                QString(item.name).replace(QLatin1Char('/'), QLatin1Char('\\')).toStdWString();
            // DragOut::refusal checked the length; the rest is zero already.
            std::copy_n(name.begin(), std::min(name.size(), std::size(to.cFileName) - 1),
                        to.cFileName);
        }
        return bytes;
    }

    HRESULT content(LONG index, STGMEDIUM *medium) {
        const auto &items = drag_->items();
        if (index == -1 && items.size() == 1) {
            index = 0;
        }
        if (index < 0 || static_cast<std::size_t>(index) >= items.size() ||
            items[static_cast<std::size_t>(index)].folder) {
            return DV_E_LINDEX;
        }
        if (!drag_->isDropped()) {
            return E_ACCESSDENIED; // only passing over
        }
        drag_->start();
        const HRESULT hr = makeStream(drag_, static_cast<std::size_t>(index), &medium->pstm);
        if (SUCCEEDED(hr)) {
            medium->tymed = TYMED_ISTREAM;
        }
        return hr;
    }

    const std::shared_ptr<DragOut> drag_;
    const CLIPFORMAT descriptor_ = format(CFSTR_FILEDESCRIPTORW);
    const CLIPFORMAT contents_ = format(CFSTR_FILECONTENTS);
    const CLIPFORMAT zone_ = format(CFSTR_ZONEIDENTIFIER);
    std::vector<Stored> stored_;
    BOOL async_ = TRUE;
};

class DropSource final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDropSource> {
  public:
    explicit DropSource(std::shared_ptr<DragOut> drag) : drag_(std::move(drag)) {}

    IFACEMETHODIMP QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape != FALSE || (keys & MK_RBUTTON) != 0) {
            return DRAGDROP_S_CANCEL;
        }
        if ((keys & MK_LBUTTON) == 0) {
            drag_->drop();
            return DRAGDROP_S_DROP;
        }
        return S_OK;
    }
    IFACEMETHODIMP GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

  private:
    const std::shared_ptr<DragOut> drag_;
};

// Only decoration: a drag without a picture works as well.
void setDragImage(IDataObject *data, const QImage &image, const QPoint &hotSpot) {
    ComPtr<IDragSourceHelper> helper;
    if (image.isNull() || FAILED(CoCreateInstance(CLSID_DragDropHelper, nullptr,
                                                  CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&helper)))) {
        return;
    }
    SHDRAGIMAGE picture{};
    picture.sizeDragImage = {image.width(), image.height()};
    picture.ptOffset = {hotSpot.x(), hotSpot.y()};
    picture.crColorKey = CLR_NONE;
    picture.hbmpDragImage = image.convertToFormat(QImage::Format_ARGB32_Premultiplied).toHBITMAP();
    if (picture.hbmpDragImage != nullptr && FAILED(helper->InitializeFromBitmap(&picture, data))) {
        DeleteObject(picture.hbmpDragImage);
    }
}

} // namespace

IDataObject *makeDragData(const std::shared_ptr<DragOut> &drag) {
    return Make<DragData>(drag).Detach();
}

bool runDrag(const std::shared_ptr<DragOut> &drag, WId window, const QImage &image,
             const QPoint &hotSpot) {
    ComPtr<IDataObject> data;
    data.Attach(makeDragData(drag));
    const ComPtr<DropSource> source = Make<DropSource>(drag);
    if (!data || !source) {
        return false;
    }
    setDragImage(data.Get(), image, hotSpot);
    DWORD effect = DROPEFFECT_NONE;
    const HRESULT hr = DoDragDrop(data.Get(), source.Get(), DROPEFFECT_COPY, &effect);
    // The system kept the release to itself. Without it Qt goes on sending every mouse move to the
    // widget the drag began in.
    PostMessageW(reinterpret_cast<HWND>(window), WM_LBUTTONUP, 0, MAKELPARAM(-1, -1));
    return hr == DRAGDROP_S_DROP;
}

#else

IDataObject *makeDragData(const std::shared_ptr<DragOut> &) { return nullptr; }
bool runDrag(const std::shared_ptr<DragOut> &, WId, const QImage &, const QPoint &) {
    return false;
}

#endif

} // namespace seedarc::gui
