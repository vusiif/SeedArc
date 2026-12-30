// SPDX-License-Identifier: GPL-3.0-or-later
// Writing archives of other programs (ADR-0023 phase 4); see seedarc/foreign_archive.hpp.
//
// The input is listed by solid::list_input, as for a SeedArc archive, and every file is read
// through the input tree that listed it (identity, size and time checked on open, and again at the
// end of the file). The bytes go to one SafeOutputFile: a temporary next to the output, re-read
// against its running CRC32C and renamed without replacement only after the whole archive was
// written.
//
// - zip, 7z and tar: the 7-Zip handler writes the items straight into the output. zip gets a
//   sequential stream, so it writes data descriptors instead of seeking back to its local headers;
//   7z gets one seek: back to its 32-byte start header, which SafeOutputFile keeps as a prefix.
// - A compressed tar: the tar handler writes into a CStreamBinder pipe on its own thread; this
//   thread compresses the other end (7-Zip's gzip / bzip2 / xz handler, or libzstd).
// - One compressed file: the same compressors, reading the file.
#include "filesystem/unicode_profile.hpp"
#include "foreign/run.hpp"
#include "foreign/sevenzip.hpp"
#include "seedarc/archive_path.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/input_source.hpp"
#include "solid/pack.hpp"

#include "7zip/Common/StreamBinder.h"
#include "7zip/IPassword.h"
#include "7zip/PropID.h"

#include <zstd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <utility>

namespace seedarc::experimental {
namespace foreign {
namespace {
constexpr std::size_t chunk = std::size_t{1} << 20;
constexpr UInt64 unknown_size = std::numeric_limits<UInt64>::max();
// Unix modes as GNU tar and Info-ZIP write them; in zip and 7z they go in the high 16 bits of the
// attributes, flagged by 0x8000 (7-Zip's FILE_ATTRIBUTE_UNIX_EXTENSION).
constexpr UInt32 file_mode = 0100644;
constexpr UInt32 directory_mode = 0040755;
constexpr UInt32 unix_extension = 0x8000;
constexpr UInt32 attribute_directory = 0x10; // FILE_ATTRIBUTE_DIRECTORY
constexpr UInt32 attribute_archive = 0x20;   // FILE_ATTRIBUTE_ARCHIVE

// What one run shares between this thread, the tar thread and 7-Zip's encoder threads.
struct Create {
    explicit Create(std::stop_token s) : stop(std::move(s)) {}
    std::stop_token stop;
    // The encoding phase: input bytes read, from any of 7-Zip's threads (the reporter locks).
    solid::ProgressReporter *progress = nullptr;
    // zip and 7z: the password to encrypt with (ForeignCreateOptions), if any.
    const std::optional<std::string> *password = nullptr;
    std::mutex mutex;
    std::optional<Error> error;

    void fail(Error e) {
        std::lock_guard lock(mutex);
        if (!error) {
            error = std::move(e);
        }
    }
    [[nodiscard]] bool failed() {
        if (stop.stop_requested()) {
            fail(cancelled());
        }
        std::lock_guard lock(mutex);
        return error.has_value();
    }
    // The error of a failed handler call: the one recorded, else the HRESULT's.
    [[nodiscard]] Error call_error(HRESULT hr, std::string_view what) {
        if (stop.stop_requested()) {
            fail(cancelled());
        }
        std::lock_guard lock(mutex);
        return error ? *error : hresult_error(hr, what);
    }
};

Error input_changed(const std::string &path) {
    return {ErrorCode::io_error, "input changed while packing: " + path};
}

// Nanoseconds since 1970 to FILETIME (100 ns ticks since 1601); before 1601 becomes 1601.
FILETIME to_filetime(std::int64_t ns) {
    constexpr std::int64_t epoch_ticks = 116'444'736'000'000'000;
    std::int64_t ticks = ns / 100;
    if (ns % 100 < 0) {
        --ticks; // floor
    }
    const std::uint64_t value =
        ticks < -epoch_ticks ? 0 : static_cast<std::uint64_t>(ticks + epoch_ticks);
    FILETIME ft;
    ft.dwLowDateTime = static_cast<DWORD>(value & 0xffff'ffffU);
    ft.dwHighDateTime = static_cast<DWORD>(value >> 32);
    return ft;
}

// ---- input ----

// One input file, read to exactly its enumerated size; at its end the file must be unchanged.
class InputFileStream final : public ISequentialInStream, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_1(ISequentialInStream)
    Z7_IFACE_COM7_IMP(ISequentialInStream)

  public:
    InputFileStream(Create &run, internal::InputFile file, const internal::InputEntry &entry)
        : run_(run), file_(std::move(file)), path_(entry.path), size_(entry.size),
          left_(entry.size) {}

  private:
    ~InputFileStream() {
        if (run_.progress != nullptr) {
            run_.progress->finished(this);
        }
    }
    Create &run_;
    internal::InputFile file_;
    std::string path_;
    std::uint64_t size_;
    std::uint64_t left_;
    bool confirmed_ = false;
};

Z7_COM7F_IMF(InputFileStream::Read(void *data, UInt32 size, UInt32 *processedSize)) {
    if (processedSize != nullptr) {
        *processedSize = 0;
    }
    try {
        if (run_.failed()) {
            return E_ABORT;
        }
        if (left_ > 0 && size > 0) {
            const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(left_, size));
            const auto got = file_.read(std::span{static_cast<std::byte *>(data), n});
            if (!got) {
                run_.fail(got.error());
                return E_ABORT;
            }
            if (*got != n) {
                run_.fail(input_changed(path_));
                return E_ABORT;
            }
            left_ -= n;
            if (run_.progress != nullptr) {
                run_.progress->working(this, path_, size_ - left_, size_);
                run_.progress->add(n);
            }
            if (processedSize != nullptr) {
                *processedSize = static_cast<UInt32>(n);
            }
        }
        if (left_ == 0 && !confirmed_) {
            confirmed_ = true;
            if (auto ok = file_.confirm_unchanged(); !ok) {
                run_.fail(ok.error());
                return E_ABORT;
            }
            if (run_.progress != nullptr) {
                run_.progress->add(0, 1);
            }
        }
        return S_OK;
    } catch (const std::bad_alloc &) {
        run_.fail(Error{ErrorCode::resource_limit, "out of memory reading an input file"});
        return E_ABORT;
    } catch (...) {
        run_.fail(Error{ErrorCode::io_error, "unexpected error reading an input file"});
        return E_ABORT;
    }
}

// An archive item: a file of the listing, or a directory.
struct Item {
    std::string path;
    bool directory = false;
    std::uint64_t size = 0;
    std::int64_t modified = 0; // nanoseconds since 1970
    std::size_t file = 0;      // into Listing::files, for a file
};

// The items of zip, 7z and tar; for zip and 7z also the password, when there is one.
class ItemsCallback final : public IArchiveUpdateCallback,
                            public ICryptoGetTextPassword2,
                            public CMyUnknownImp {
    Z7_IFACES_IMP_UNK_2(IArchiveUpdateCallback, ICryptoGetTextPassword2)
    Z7_IFACE_COM7_IMP(IProgress)

  public:
    ItemsCallback(Create &run, const solid::Listing &listing, const std::vector<Item> &items)
        : run_(run), listing_(listing), items_(items), caches_(listing.trees.size()) {}

  private:
    ~ItemsCallback() = default;
    Create &run_;
    const solid::Listing &listing_;
    const std::vector<Item> &items_;
    std::mutex open_mutex_; // the directory caches serve one open at a time
    std::vector<internal::DirectoryCache> caches_;
};

Z7_COM7F_IMF(ItemsCallback::SetTotal(UInt64)) { return S_OK; }
Z7_COM7F_IMF(ItemsCallback::SetCompleted(const UInt64 *)) { return run_.failed() ? E_ABORT : S_OK; }
Z7_COM7F_IMF(ItemsCallback::CryptoGetTextPassword2(Int32 *passwordIsDefined, BSTR *password)) {
    *passwordIsDefined = 0;
    *password = nullptr;
    if (run_.password == nullptr || !run_.password->has_value()) {
        return S_OK;
    }
    try {
        auto wide = to_wide(**run_.password);
        *password = ::SysAllocString(wide.c_str());
        std::fill(wide.begin(), wide.end(), L'\0'); // the handler wipes its own copy
        if (*password == nullptr) {
            return E_OUTOFMEMORY;
        }
        *passwordIsDefined = 1;
        return S_OK;
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}
Z7_COM7F_IMF(ItemsCallback::GetUpdateItemInfo(UInt32 index, Int32 *newData, Int32 *newProps,
                                              UInt32 *indexInArchive)) {
    if (index >= items_.size()) {
        return E_INVALIDARG;
    }
    if (newData != nullptr) {
        *newData = 1;
    }
    if (newProps != nullptr) {
        *newProps = 1;
    }
    if (indexInArchive != nullptr) {
        *indexInArchive = static_cast<UInt32>(static_cast<Int32>(-1));
    }
    return S_OK;
}
Z7_COM7F_IMF(ItemsCallback::GetProperty(UInt32 index, PROPID propID, PROPVARIANT *value)) {
    if (index >= items_.size()) {
        return E_INVALIDARG;
    }
    try {
        const auto &item = items_[index];
        NWindows::NCOM::CPropVariant prop;
        switch (propID) {
        case kpidPath:
            prop = to_wide(item.path).c_str();
            break;
        case kpidIsDir:
            prop = item.directory;
            break;
        case kpidSize:
            prop = static_cast<UInt64>(item.size);
            break;
        case kpidMTime:
            prop = to_filetime(item.modified);
            break;
        case kpidAttrib: {
            const UInt32 mode = item.directory ? directory_mode : file_mode;
            prop = (item.directory ? attribute_directory : attribute_archive) | unix_extension |
                   (mode << 16);
            break;
        }
        case kpidPosixAttrib:
            prop = item.directory ? directory_mode : file_mode;
            break;
        default:
            break;
        }
        return prop.Detach(value);
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}
Z7_COM7F_IMF(ItemsCallback::GetStream(UInt32 index, ISequentialInStream **inStream)) {
    *inStream = nullptr;
    if (index >= items_.size()) {
        return E_INVALIDARG;
    }
    const auto &item = items_[index];
    if (item.directory) {
        return S_OK;
    }
    try {
        if (run_.failed()) {
            return E_ABORT;
        }
        const auto &entry = listing_.files[item.file];
        std::expected<internal::InputFile, Error> file =
            std::unexpected(Error{ErrorCode::io_error, "not opened"});
        {
            std::lock_guard lock(open_mutex_);
            const auto owner = listing_.owner[item.file];
            file = listing_.trees[owner].open_file(entry, &caches_[owner]);
        }
        if (!file) {
            run_.fail(file.error());
            return E_ABORT;
        }
        CMyComPtr<ISequentialInStream> stream = new InputFileStream(run_, std::move(*file), entry);
        *inStream = stream.Detach();
        return S_OK;
    } catch (const std::bad_alloc &) {
        try {
            run_.fail(Error{ErrorCode::resource_limit, "out of memory"});
        } catch (...) {
        }
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_ABORT;
    }
}
Z7_COM7F_IMF(ItemsCallback::SetOperationResult(Int32)) { return S_OK; }

// The one item of a gzip / bzip2 / xz file: `source`, of `size` bytes if known.
class StreamCallback final : public IArchiveUpdateCallback, public CMyUnknownImp {
    Z7_IFACES_IMP_UNK_1(IArchiveUpdateCallback)
    Z7_IFACE_COM7_IMP(IProgress)

  public:
    StreamCallback(Create &run, ISequentialInStream *source, UInt64 size,
                   std::optional<std::int64_t> modified)
        : run_(run), source_(source), size_(size), modified_(modified) {}

  private:
    ~StreamCallback() = default;
    Create &run_;
    CMyComPtr<ISequentialInStream> source_;
    UInt64 size_;
    std::optional<std::int64_t> modified_;
};

Z7_COM7F_IMF(StreamCallback::SetTotal(UInt64)) { return S_OK; }
Z7_COM7F_IMF(StreamCallback::SetCompleted(const UInt64 *)) {
    return run_.failed() ? E_ABORT : S_OK;
}
Z7_COM7F_IMF(StreamCallback::GetUpdateItemInfo(UInt32 index, Int32 *newData, Int32 *newProps,
                                               UInt32 *indexInArchive)) {
    if (index != 0) {
        return E_INVALIDARG;
    }
    if (newData != nullptr) {
        *newData = 1;
    }
    if (newProps != nullptr) {
        *newProps = 1;
    }
    if (indexInArchive != nullptr) {
        *indexInArchive = static_cast<UInt32>(static_cast<Int32>(-1));
    }
    return S_OK;
}
Z7_COM7F_IMF(StreamCallback::GetProperty(UInt32 index, PROPID propID, PROPVARIANT *value)) {
    if (index != 0) {
        return E_INVALIDARG;
    }
    NWindows::NCOM::CPropVariant prop;
    switch (propID) {
    case kpidIsDir:
        prop = false;
        break;
    case kpidSize:
        prop = size_;
        break;
    case kpidMTime:
        if (modified_) {
            prop = to_filetime(*modified_);
        }
        break;
    default: // no name: gunzip names the file after the archive anyway
        break;
    }
    return prop.Detach(value);
}
Z7_COM7F_IMF(StreamCallback::GetStream(UInt32 index, ISequentialInStream **inStream)) {
    *inStream = nullptr;
    if (index != 0) {
        return E_INVALIDARG;
    }
    CMyComPtr<ISequentialInStream> s = source_;
    *inStream = s.Detach();
    return S_OK;
}
Z7_COM7F_IMF(StreamCallback::SetOperationResult(Int32)) { return S_OK; }

// ---- output ----

std::expected<void, Error> append(SafeOutputFile &out, Create &run, const void *data,
                                  std::size_t size) {
    if (run.failed()) {
        return std::unexpected(*run.error);
    }
    return out.append(std::span{static_cast<const std::byte *>(data), size});
}

// The output as a plain sequence of bytes.
class SequentialOut final : public ISequentialOutStream, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_1(ISequentialOutStream)
    Z7_IFACE_COM7_IMP(ISequentialOutStream)

  public:
    SequentialOut(SafeOutputFile &out, Create &run) : out_(out), run_(run) {}

  private:
    ~SequentialOut() = default;
    SafeOutputFile &out_;
    Create &run_;
};

Z7_COM7F_IMF(SequentialOut::Write(const void *data, UInt32 size, UInt32 *processedSize)) {
    if (processedSize != nullptr) {
        *processedSize = 0;
    }
    try {
        if (auto r = append(out_, run_, data, size); !r) {
            run_.fail(r.error());
            return E_ABORT;
        }
    } catch (const std::bad_alloc &) {
        try {
            run_.fail(Error{ErrorCode::resource_limit, "out of memory"});
        } catch (...) {
        }
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_ABORT;
    }
    if (processedSize != nullptr) {
        *processedSize = size;
    }
    return S_OK;
}

// The output for 7z: appends, except that the first `prefix` bytes are held here and written
// once at the end (7-Zip seeks back to them for the start header, after everything else).
class SevenZipOut final : public IOutStream, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_1(IOutStream)
    Z7_IFACE_COM7_IMP(ISequentialOutStream)
    Z7_IFACE_COM7_IMP(IOutStream)

  public:
    static constexpr std::size_t prefix = 32;
    SevenZipOut(SafeOutputFile &out, Create &run) : out_(out), run_(run) {}
    [[nodiscard]] std::expected<void, Error> finish() {
        if (!started_) {
            return std::unexpected(Error{ErrorCode::io_error, "7z archive not written"});
        }
        return out_.write_prefix(head_);
    }

  private:
    ~SevenZipOut() = default;
    SafeOutputFile &out_;
    Create &run_;
    std::array<std::byte, prefix> head_{};
    bool started_ = false;  // the prefix is reserved in the file
    std::uint64_t end_ = 0; // bytes in the file, the prefix included
    std::uint64_t position_ = 0;
};

Z7_COM7F_IMF(SevenZipOut::Write(const void *data, UInt32 size, UInt32 *processedSize)) {
    if (processedSize != nullptr) {
        *processedSize = 0;
    }
    try {
        if (run_.failed()) {
            return E_ABORT;
        }
        if (!started_) {
            if (position_ != 0) {
                return E_FAIL;
            }
            if (auto r = out_.reserve_prefix(prefix); !r) {
                run_.fail(r.error());
                return E_ABORT;
            }
            started_ = true;
            end_ = prefix;
        }
        const auto *bytes = static_cast<const std::byte *>(data);
        std::size_t left = size;
        if (position_ < prefix) {
            const auto n =
                std::min<std::size_t>(left, prefix - static_cast<std::size_t>(position_));
            std::memcpy(head_.data() + position_, bytes, n);
            bytes += n;
            left -= n;
            position_ += n;
        }
        if (left > 0) {
            if (position_ != end_) {
                return E_FAIL; // only the start header is ever rewritten
            }
            if (auto r = append(out_, run_, bytes, left); !r) {
                run_.fail(r.error());
                return E_ABORT;
            }
            position_ += left;
            end_ = position_;
        }
    } catch (const std::bad_alloc &) {
        run_.fail(Error{ErrorCode::resource_limit, "out of memory writing the archive"});
        return E_ABORT;
    }
    if (processedSize != nullptr) {
        *processedSize = size;
    }
    return S_OK;
}

Z7_COM7F_IMF(SevenZipOut::Seek(Int64 offset, UInt32 seekOrigin, UInt64 *newPosition)) {
    std::uint64_t base = 0;
    switch (seekOrigin) {
    case STREAM_SEEK_SET:
        break;
    case STREAM_SEEK_CUR:
        base = position_;
        break;
    case STREAM_SEEK_END:
        base = end_;
        break;
    default:
        return STG_E_INVALIDFUNCTION;
    }
    std::uint64_t target = 0;
    if (offset < 0) {
        const auto back = static_cast<std::uint64_t>(-(offset + 1)) + 1;
        if (back > base) {
            return HRESULT_WIN32_ERROR_NEGATIVE_SEEK;
        }
        target = base - back;
    } else {
        target = base + static_cast<std::uint64_t>(offset);
        if (target < base) {
            return E_INVALIDARG;
        }
    }
    if (target > end_) {
        return E_INVALIDARG; // no holes: only what was written can be reached
    }
    position_ = target;
    if (newPosition != nullptr) {
        *newPosition = position_;
    }
    return S_OK;
}

Z7_COM7F_IMF(SevenZipOut::SetSize(UInt64)) { return E_NOTIMPL; }

// ---- formats ----

struct Level {
    int sevenzip; // 7z, zip, gzip, bzip2, xz
    int zstd;
};
constexpr std::array<Level, 5> levels{{{9, 19}, {7, 15}, {5, 9}, {3, 6}, {1, 3}}};

bool is_stream(ForeignFormat f) {
    return f == ForeignFormat::gzip || f == ForeignFormat::bzip2 || f == ForeignFormat::xz ||
           f == ForeignFormat::zstd;
}

std::expected<void, Error> check_format(const ForeignLayers &format) {
    if (format.outer == ForeignFormat::rar || format.inner == ForeignFormat::rar) {
        return std::unexpected(
            Error{ErrorCode::unsupported_feature, "RAR archives are never written"});
    }
    const bool container = format.outer == ForeignFormat::zip ||
                           format.outer == ForeignFormat::seven_zip ||
                           format.outer == ForeignFormat::tar;
    if ((container && !format.inner) ||
        (is_stream(format.outer) && (!format.inner || *format.inner == ForeignFormat::tar))) {
        return {};
    }
    return std::unexpected(Error{ErrorCode::invalid_argument, "not a format that can be written"});
}

std::expected<CMyComPtr<IOutArchive>, Error>
writer(ForeignFormat format, std::span<const wchar_t *const> names,
       std::span<NWindows::NCOM::CPropVariant> values) {
    auto handler = create_handler(format);
    if (!handler) {
        return std::unexpected(handler.error());
    }
    CMyComPtr<IOutArchive> out;
    (*handler)->QueryInterface(IID_IOutArchive, reinterpret_cast<void **>(&out));
    if (!out) {
        return std::unexpected(
            Error{ErrorCode::not_implemented,
                  "7-Zip cannot write " + std::string{foreign_format_name(format)}});
    }
    if (!names.empty()) {
        CMyComPtr<ISetProperties> set;
        (*handler)->QueryInterface(IID_ISetProperties, reinterpret_cast<void **>(&set));
        if (!set) {
            return std::unexpected(hresult_error(E_NOINTERFACE, "set the archive properties"));
        }
        if (const auto hr =
                set->SetProperties(names.data(), values.data(), static_cast<UInt32>(names.size()));
            hr != S_OK) {
            return std::unexpected(hresult_error(hr, "set the archive properties"));
        }
    }
    return out;
}

// The handler of `format` with the level, threads and name encoding the options ask for; with
// `encrypted`, zip uses AES-256 (not ZipCrypto) and 7z, with `encrypt_names`, its header too.
// The password itself comes from the items callback (ICryptoGetTextPassword2).
std::expected<CMyComPtr<IOutArchive>, Error>
configured_writer(ForeignFormat format, int level, const std::optional<unsigned> &threads,
                  bool encrypted = false, bool encrypt_names = false) {
    std::vector<const wchar_t *> names;
    std::vector<NWindows::NCOM::CPropVariant> values;
    try {
        if (format == ForeignFormat::tar) {
            // pax (POSIX.1-2001): names that are not ASCII, or too long for the header, go in
            // UTF-8 pax records, which every reader decodes the same way (a GNU header's bytes
            // are read in the reader's locale: Windows tar.exe garbled them).
            names.push_back(L"cp");
            values.emplace_back(static_cast<UInt32>(CP_UTF8));
            names.push_back(L"m");
            values.emplace_back(L"pax");
        } else {
            names.push_back(L"x");
            values.emplace_back(static_cast<UInt32>(level));
            if (format == ForeignFormat::zip) {
                names.push_back(L"cu"); // UTF-8 names, flagged as such
                values.emplace_back(true);
                if (encrypted) {
                    names.push_back(L"em");
                    values.emplace_back(L"AES256");
                }
            }
            if (format == ForeignFormat::seven_zip && encrypted) {
                names.push_back(L"he");
                values.emplace_back(encrypt_names);
            }
            if (threads && format != ForeignFormat::gzip) {
                names.push_back(L"mt");
                values.emplace_back(static_cast<UInt32>(*threads));
            }
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
    }
    return writer(format, names, values);
}

// Compresses all of `source` (of `size` bytes, or unknown_size) into the output as `format`.
std::expected<void, Error> compress_stream(ForeignFormat format, int level,
                                           const std::optional<unsigned> &threads,
                                           ISequentialInStream *source, UInt64 size,
                                           std::optional<std::int64_t> modified,
                                           SafeOutputFile &out, Create &run) {
    if (format != ForeignFormat::zstd) {
        auto handler = configured_writer(format, level, threads);
        if (!handler) {
            return std::unexpected(handler.error());
        }
        ComRef<ISequentialOutStream, SequentialOut> sink(new SequentialOut(out, run));
        CMyComPtr<IArchiveUpdateCallback> callback =
            new StreamCallback(run, source, size, modified);
        if (const auto hr = (*handler)->UpdateItems(sink.get(), 1, callback); hr != S_OK) {
            return std::unexpected(run.call_error(hr, "compress"));
        }
        return {};
    }
    struct FreeContext {
        void operator()(ZSTD_CCtx *c) const noexcept { ZSTD_freeCCtx(c); }
    };
    const std::unique_ptr<ZSTD_CCtx, FreeContext> context{ZSTD_createCCtx()};
    if (!context ||
        ZSTD_isError(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel, level)) ||
        ZSTD_isError(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_checksumFlag, 1)) ||
        (size != unknown_size && ZSTD_isError(ZSTD_CCtx_setPledgedSrcSize(context.get(), size)))) {
        return std::unexpected(Error{ErrorCode::resource_limit, "cannot set up zstd"});
    }
    std::vector<std::byte> in;
    std::vector<std::byte> compressed;
    try {
        in.resize(chunk);
        compressed.resize(ZSTD_CStreamOutSize());
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
    }
    for (bool last = false; !last;) {
        std::size_t filled = 0;
        while (filled < in.size()) {
            UInt32 got = 0;
            const auto hr =
                source->Read(in.data() + filled, static_cast<UInt32>(in.size() - filled), &got);
            if (hr != S_OK) {
                return std::unexpected(run.call_error(hr, "read the data to compress"));
            }
            if (got == 0) {
                last = true;
                break;
            }
            filled += got;
        }
        ZSTD_inBuffer input{in.data(), filled, 0};
        const auto mode = last ? ZSTD_e_end : ZSTD_e_continue;
        for (;;) {
            ZSTD_outBuffer output{compressed.data(), compressed.size(), 0};
            const auto remaining = ZSTD_compressStream2(context.get(), &output, &input, mode);
            if (ZSTD_isError(remaining)) {
                return std::unexpected(Error{ErrorCode::io_error,
                                             std::string{"zstd: "} + ZSTD_getErrorName(remaining)});
            }
            if (auto r = append(out, run, compressed.data(), output.pos); !r) {
                return std::unexpected(r.error());
            }
            if (last ? remaining == 0 : input.pos == input.size) {
                break;
            }
        }
    }
    return {};
}

// The tar of `items`, compressed as `format.outer`: the tar handler writes into a pipe on its own
// thread, and this thread compresses what comes out of it.
std::expected<void, Error> write_compressed_tar(const ForeignLayers &format, int level,
                                                const std::optional<unsigned> &threads,
                                                IArchiveUpdateCallback *items, UInt32 count,
                                                SafeOutputFile &out, Create &run) {
    auto tar = configured_writer(ForeignFormat::tar, 0, std::nullopt);
    if (!tar) {
        return std::unexpected(tar.error());
    }
    CStreamBinder binder;
    if (const auto hr = binder.Create_ReInit(); hr != S_OK) {
        return std::unexpected(hresult_error(hr, "create the compression pipe"));
    }
    CMyComPtr<ISequentialInStream> pipe_in;
    CMyComPtr<ISequentialOutStream> pipe_out;
    binder.CreateStreams2(pipe_in, pipe_out);
    // The writer thread holds the only reference to the pipe's out-stream: releasing it closes
    // the writing side once (CBinderOutStream's destructor), so the reader sees the end.
    ISequentialOutStream *writer_end = pipe_out.Detach();
    HRESULT tar_hr = S_OK;
    std::thread writer;
    try {
        writer = std::thread([&, writer_end] {
            try {
                tar_hr = (*tar)->UpdateItems(writer_end, count, items);
            } catch (const std::bad_alloc &) {
                tar_hr = E_OUTOFMEMORY;
            } catch (...) {
                tar_hr = E_FAIL;
            }
            writer_end->Release();
        });
    } catch (const std::bad_alloc &) {
        writer_end->Release();
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
    } catch (...) {
        writer_end->Release();
        return std::unexpected(
            Error{ErrorCode::resource_limit, "cannot start the compression thread"});
    }
    std::expected<void, Error> compressed;
    std::exception_ptr thrown;
    try {
        compressed = compress_stream(format.outer, level, threads, pipe_in, unknown_size,
                                     std::nullopt, out, run);
    } catch (const std::bad_alloc &) {
        compressed = std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
    } catch (...) {
        thrown = std::current_exception(); // only after the thread has ended
    }
    // The last reference to the in-stream: its destructor closes the reading side once, which
    // ends the writer if the compression stopped early.
    pipe_in.Release();
    writer.join();
    if (thrown) {
        std::rethrow_exception(thrown);
    }
    // A compression failure first: closing the pipe then made the tar writer fail too. A tar
    // failure (an input that changed) records its cause, which the compressor reports as well.
    if (!compressed) {
        return compressed;
    }
    if (tar_hr != S_OK) {
        return std::unexpected(run.call_error(tar_hr, "write the tar"));
    }
    if (run.failed()) {
        return std::unexpected(*run.error);
    }
    return {};
}

std::string lower_ascii(std::string text) {
    std::ranges::transform(text, text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

struct Name {
    std::string_view label;
    ForeignLayers format;
};
// The labels foreign_format_label gives come first for each format.
constexpr std::array<Name, 17> names{{
    {"zip", {ForeignFormat::zip, std::nullopt}},
    {"7z", {ForeignFormat::seven_zip, std::nullopt}},
    {"tar", {ForeignFormat::tar, std::nullopt}},
    {"tar.gz", {ForeignFormat::gzip, ForeignFormat::tar}},
    {"tgz", {ForeignFormat::gzip, ForeignFormat::tar}},
    {"tar.bz2", {ForeignFormat::bzip2, ForeignFormat::tar}},
    {"tbz2", {ForeignFormat::bzip2, ForeignFormat::tar}},
    {"tbz", {ForeignFormat::bzip2, ForeignFormat::tar}},
    {"tar.xz", {ForeignFormat::xz, ForeignFormat::tar}},
    {"txz", {ForeignFormat::xz, ForeignFormat::tar}},
    {"tar.zst", {ForeignFormat::zstd, ForeignFormat::tar}},
    {"tzst", {ForeignFormat::zstd, ForeignFormat::tar}},
    {"gz", {ForeignFormat::gzip, std::nullopt}},
    {"bz2", {ForeignFormat::bzip2, std::nullopt}},
    {"xz", {ForeignFormat::xz, std::nullopt}},
    {"zst", {ForeignFormat::zstd, std::nullopt}},
    {"zstd", {ForeignFormat::zstd, std::nullopt}},
}};

bool same(const ForeignLayers &a, const ForeignLayers &b) {
    return a.outer == b.outer && a.inner == b.inner;
}
} // namespace
} // namespace foreign

std::string foreign_format_label(const ForeignLayers &format) {
    for (const auto &n : foreign::names) {
        if (foreign::same(n.format, format)) {
            return std::string{n.label};
        }
    }
    return std::string{foreign_format_name(format.outer)};
}

std::optional<ForeignLayers> parse_foreign_format(std::string_view name) {
    const auto lower = foreign::lower_ascii(std::string{name});
    for (const auto &n : foreign::names) {
        if (n.label == lower) {
            return n.format;
        }
    }
    return std::nullopt;
}

std::optional<ForeignLayers> foreign_format_for_name(const std::filesystem::path &output) {
    const auto name = foreign::lower_ascii(foreign::utf8(output.filename()));
    // Longest first, so that "a.tar.gz" is a .tar.gz rather than a .gz.
    std::optional<ForeignLayers> best;
    std::size_t best_length = 0;
    for (const auto &n : foreign::names) {
        const auto suffix = "." + std::string{n.label};
        if (n.label == "zstd" || name.size() <= suffix.size() || suffix.size() <= best_length) {
            continue;
        }
        if (name.ends_with(suffix)) {
            best = n.format;
            best_length = suffix.size();
        }
    }
    return best;
}

std::expected<int, Error> foreign_level(const ForeignLayers &format, std::string_view tier) {
    if (auto ok = foreign::check_format(format); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto t = find_tier(tier); !t) {
        return std::unexpected(t.error());
    }
    const auto all = tiers();
    std::size_t index = 0;
    while (index < all.size() && all[index].name != tier) {
        ++index;
    }
    if (index >= foreign::levels.size()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "unknown tier"});
    }
    if (format.outer == ForeignFormat::tar) {
        return 0;
    }
    return format.outer == ForeignFormat::zstd ? foreign::levels[index].zstd
                                               : foreign::levels[index].sevenzip;
}

std::expected<ForeignCreateSummary, Error>
create_foreign_archive(std::span<const std::filesystem::path> inputs,
                       const std::filesystem::path &output, const ForeignCreateOptions &options,
                       std::stop_token stop) {
    using namespace foreign;
    const auto level = foreign_level(options.format, options.tier);
    if (!level) {
        return std::unexpected(level.error());
    }
    if (options.max_files == 0 || options.max_files > max_archive_files) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument,
                  "max_files must be 1 to " + std::to_string(max_archive_files)});
    }
    if (options.threads && (*options.threads == 0 || *options.threads > 256)) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "threads must be 1 to 256"});
    }
    const bool encrypted = options.password.has_value();
    if (encrypted) {
        const auto &password = *options.password;
        const bool zip = options.format == ForeignLayers{ForeignFormat::zip, std::nullopt};
        const bool seven = options.format == ForeignLayers{ForeignFormat::seven_zip, std::nullopt};
        if (!zip && !seven) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "only zip and 7z archives can be encrypted"});
        }
        if (password.empty()) {
            return std::unexpected(Error{ErrorCode::invalid_argument, "the password is empty"});
        }
        // WinZip AES takes the password as bytes; 7-Zip accepts only printable ASCII there (so
        // that every program derives the same key), at most 99 characters.
        if (zip && (password.size() > 99 ||
                    !std::ranges::all_of(password, [](char c) { return c >= 0x20 && c < 0x7F; }))) {
            return std::unexpected(Error{
                ErrorCode::invalid_argument,
                "a zip password must be printable ASCII of at most 99 characters (7z takes any)"});
        }
        if (!seven && options.encrypt_names) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "only a 7z archive can encrypt its file names"});
        }
        if (seven && password.find('\0') != std::string::npos) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "the password cannot contain a null character"});
        }
        if (seven && !internal::unicode::decode_utf8(password)) {
            return std::unexpected(
                Error{ErrorCode::invalid_argument, "the password is not valid UTF-8"});
        }
    } else if (options.encrypt_names) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, "encrypting the file names needs a password"});
    }
    // The output first: the listing leaves it out by identity when it lies inside the input.
    try {
        auto out = solid::begin_output(output);
        if (!out) {
            return std::unexpected(out.error());
        }
        solid::ProgressReporter progress(options.on_progress);
        progress.begin(ProgressPhase::preparing, 0);
        auto listing = solid::list_input(inputs, &out->identity(), options.max_files, stop);
        if (!listing) {
            return std::unexpected(listing.error());
        }
        const auto &files = listing->files;
        const auto &directories = listing->directories;
        if (files.size() + directories.size() > options.max_files) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "input has more than " +
                                                     std::to_string(options.max_files) +
                                                     " files and directories"});
        }
        if (files.empty() && directories.empty()) {
            return std::unexpected(Error{ErrorCode::invalid_argument, "the input is empty"});
        }
        ForeignCreateSummary summary;
        summary.layers = options.format;
        summary.level = *level;
        summary.encrypted = encrypted;
        summary.names_encrypted = encrypted && options.encrypt_names;
        std::vector<Item> items;
        try {
            if (listing->named) {
                // Several inputs, or one file: their merged paths, as compress checks them.
                std::vector<std::string_view> file_paths;
                file_paths.reserve(files.size());
                for (const auto &f : files) {
                    file_paths.push_back(f.path);
                }
                std::vector<PathEntry> manifest;
                manifest.reserve(files.size() + directories.size());
                for (const auto &f : files) {
                    manifest.push_back({f.path, false});
                }
                for (auto &d : solid::empty_directories(directories, file_paths)) {
                    manifest.push_back({std::move(d), true});
                }
                PathLimits limits;
                limits.max_entries = manifest.size();
                limits.max_metadata_bytes = std::numeric_limits<std::size_t>::max();
                if (auto ok = validate_manifest_paths(manifest, limits); !ok) {
                    return std::unexpected(Error{ErrorCode::invalid_argument,
                                                 "the inputs' paths clash: " + ok.error().message});
                }
            }
            items.reserve(files.size() + directories.size());
            for (std::size_t i = 0; i < directories.size(); ++i) {
                items.push_back({directories[i], true, 0, listing->directory_times[i], 0});
            }
            for (std::size_t i = 0; i < files.size(); ++i) {
                items.push_back(
                    {files[i].path, false, files[i].size, internal::unix_nanoseconds(files[i]), i});
                summary.input_bytes += files[i].size;
            }
            // A directory comes right before what it holds.
            std::ranges::sort(items, [](const Item &a, const Item &b) {
                return archive_path_less(a.path, b.path);
            });
        } catch (const std::bad_alloc &) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "out of memory listing the input"});
        }
        summary.files = files.size();
        summary.directories = directories.size();

        Create run{stop};
        run.progress = &progress;
        run.password = &options.password;
        progress.begin(ProgressPhase::encoding, summary.input_bytes, summary.files);
        const auto &format = options.format;
        std::expected<void, Error> written;
        if (is_stream(format.outer) && !format.inner) {
            // One file, compressed as it is.
            if (files.size() != 1 || !directories.empty()) {
                return std::unexpected(Error{
                    ErrorCode::invalid_argument,
                    "a ." + foreign_format_label(format) +
                        " file holds one file; give one file, or use a tar format such as tar." +
                        foreign_format_label(format) + " for a directory or several inputs"});
            }
            auto file = listing->trees[listing->owner[0]].open_file(files[0]);
            if (!file) {
                return std::unexpected(file.error());
            }
            ComRef<ISequentialInStream, InputFileStream> source(
                new InputFileStream(run, std::move(*file), files[0]));
            written =
                compress_stream(format.outer, *level, options.threads, source.get(), files[0].size,
                                internal::unix_nanoseconds(files[0]), *out, run);
        } else {
            CMyComPtr<IArchiveUpdateCallback> callback = new ItemsCallback(run, *listing, items);
            const auto count = static_cast<UInt32>(items.size());
            if (format.inner) {
                written = write_compressed_tar(format, *level, options.threads, callback, count,
                                               *out, run);
            } else if (format.outer == ForeignFormat::seven_zip) {
                auto handler = configured_writer(format.outer, *level, options.threads, encrypted,
                                                 options.encrypt_names);
                if (!handler) {
                    return std::unexpected(handler.error());
                }
                ComRef<IOutStream, SevenZipOut> sink(new SevenZipOut(*out, run));
                if (const auto hr = (*handler)->UpdateItems(sink.get(), count, callback);
                    hr != S_OK) {
                    written = std::unexpected(run.call_error(hr, "write the 7z archive"));
                } else {
                    written = sink->finish();
                }
            } else {
                auto handler = configured_writer(format.outer, *level, options.threads, encrypted);
                if (!handler) {
                    return std::unexpected(handler.error());
                }
                ComRef<ISequentialOutStream, SequentialOut> sink(new SequentialOut(*out, run));
                if (const auto hr = (*handler)->UpdateItems(sink.get(), count, callback);
                    hr != S_OK) {
                    written = std::unexpected(run.call_error(hr, "write the archive"));
                }
            }
        }
        if (!written) {
            return std::unexpected(written.error());
        }
        if (run.failed()) {
            return std::unexpected(*run.error);
        }
        progress.end();
        summary.archive_bytes = out->bytes_written();
        if (auto ok = out->commit(summary.archive_bytes, stop); !ok) {
            return std::unexpected(ok.error());
        }
        return summary;
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory"});
    }
}
} // namespace seedarc::experimental
