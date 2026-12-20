// SPDX-License-Identifier: GPL-3.0-or-later
// Reading foreign archives through the 7-Zip subset (ADR-0023); see seedarc/foreign_archive.hpp.
//
// Two shapes:
// - zip, 7z and tar are opened on the archive file itself and extracted in one pass.
// - gzip, bzip2, xz and zstd are single streams. One thread decompresses the stream into a
//   CStreamBinder (7-Zip's pipe between two threads); this thread reads the other end. If the
//   first bytes are a tar header, the tar handler reads the pipe in its sequential mode and the
//   tree is extracted as it arrives; otherwise the bytes become one file. The rest of the stream
//   is then read to its end, so that the stream's own checksum is checked.
// Either way entries are checked one by one as they come and written below a staging directory
// (OutputTree); the tree is published only after the archive ended without any error.
#include "seedarc/foreign_archive.hpp"
#include "filesystem/unicode_profile.hpp"
#include "foreign/decoder_alloc.hpp"
#include "foreign/name_encoding.hpp"
#include "foreign/output_tree.hpp"
#include "foreign/rar.hpp"
#include "foreign/run.hpp"
#include "foreign/sevenzip.hpp"
#include "seedarc/archive_path.hpp"
#include "seedarc/safe_output.hpp"

#include "7zip/Common/StreamBinder.h"
#include "7zip/IPassword.h"
#include "7zip/PropID.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <memory>
#include <new>
#include <system_error>
#include <thread>
#include <utility>

namespace seedarc::experimental {
std::string_view foreign_format_name(ForeignFormat format) noexcept {
    switch (format) {
    case ForeignFormat::seven_zip:
        return "7z";
    case ForeignFormat::zip:
        return "zip";
    case ForeignFormat::tar:
        return "tar";
    case ForeignFormat::gzip:
        return "gzip";
    case ForeignFormat::bzip2:
        return "bzip2";
    case ForeignFormat::xz:
        return "xz";
    case ForeignFormat::zstd:
        return "zstd";
    case ForeignFormat::rar:
        return "rar";
    }
    return "unknown";
}

namespace foreign {
namespace {
constexpr std::size_t peek_size = 64 * 1024; // enough for every signature check, tar's 512 bytes
constexpr std::size_t copy_chunk = 1 << 20;
constexpr std::array all_formats{
    ForeignFormat::seven_zip, ForeignFormat::zip,   ForeignFormat::xz, ForeignFormat::zstd,
    ForeignFormat::gzip,      ForeignFormat::bzip2, ForeignFormat::tar};
constexpr std::array tar_only{ForeignFormat::tar};
constexpr auto all_items = static_cast<UInt32>(static_cast<Int32>(-1));

bool is_stream(ForeignFormat f) {
    return f == ForeignFormat::gzip || f == ForeignFormat::bzip2 || f == ForeignFormat::xz ||
           f == ForeignFormat::zstd;
}

Error operation_error(Int32 result, bool encrypted) {
    using namespace NArchive::NExtract::NOperationResult;
    switch (result) {
    case kUnsupportedMethod:
        return {ErrorCode::unsupported_feature, "compression method not supported"};
    case kCRCError:
        return {ErrorCode::integrity_error,
                encrypted ? "checksum mismatch in an encrypted file (wrong password?)"
                          : "checksum mismatch (damaged archive)"};
    case kWrongPassword:
        return {ErrorCode::invalid_argument, std::string{foreign_wrong_password}};
    case kDataError:
        return malformed(encrypted ? "data error in an encrypted file (wrong password?)"
                                   : "data error (damaged archive)");
    case kUnavailable:
    case kUnexpectedEnd:
        return malformed("unexpected end of data (truncated archive)");
    case kDataAfterEnd:
        return malformed("data after the end of an entry");
    case kIsNotArc:
    case kHeadersError:
        return malformed("damaged archive headers");
    default:
        return malformed("extraction error " + std::to_string(result));
    }
}

class FileOutStream final : public ISequentialOutStream, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_1(ISequentialOutStream)
    Z7_IFACE_COM7_IMP(ISequentialOutStream)

  public:
    FileOutStream(Run &run, std::shared_ptr<Writing> writing)
        : run_(run), writing_(std::move(writing)) {}

  private:
    ~FileOutStream() = default;
    Run &run_;
    std::shared_ptr<Writing> writing_;
};

Z7_COM7F_IMF(FileOutStream::Write(const void *data, UInt32 size, UInt32 *processedSize)) {
    if (processedSize != nullptr) {
        *processedSize = 0;
    }
    try {
        if (run_.error || run_.stopped()) {
            return E_ABORT;
        }
        if (auto r = append(run_, *writing_,
                            std::span{static_cast<const std::byte *>(data), std::size_t{size}});
            !r) {
            run_.fail(r.error());
            return E_ABORT;
        }
        if (processedSize != nullptr) {
            *processedSize = size;
        }
        return S_OK;
    } catch (const std::bad_alloc &) {
        run_.fail(Error{ErrorCode::resource_limit, "out of memory writing a file"});
        return E_ABORT;
    } catch (...) {
        run_.fail(Error{ErrorCode::io_error, "unexpected error writing a file"});
        return E_ABORT;
    }
}

HRESULT password_for(Run &run, BSTR *password) {
    *password = nullptr;
    if (run.password == nullptr || !run.password->has_value()) {
        run.fail(Error{ErrorCode::invalid_argument, std::string{foreign_password_needed}});
        return E_ABORT;
    }
    const auto wide = to_wide(**run.password);
    *password = ::SysAllocString(wide.c_str());
    if (*password == nullptr) {
        return E_OUTOFMEMORY;
    }
    run.password_given = true;
    return S_OK;
}

class OpenCallback final : public IArchiveOpenCallback,
                           public ICryptoGetTextPassword,
                           public CMyUnknownImp {
    Z7_IFACES_IMP_UNK_2(IArchiveOpenCallback, ICryptoGetTextPassword)

  public:
    explicit OpenCallback(Run &run) : run_(run) {}

  private:
    ~OpenCallback() = default;
    Run &run_;
};

Z7_COM7F_IMF(OpenCallback::SetTotal(const UInt64 *, const UInt64 *)) { return S_OK; }
Z7_COM7F_IMF(OpenCallback::SetCompleted(const UInt64 *, const UInt64 *)) {
    return run_.stopped() ? E_ABORT : S_OK;
}
Z7_COM7F_IMF(OpenCallback::CryptoGetTextPassword(BSTR *password)) {
    try {
        return password_for(run_, password);
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}

// The SeedArc property of the zip handler (third_party/7zip patch 0006): a name's bytes as stored,
// one per UTF-16 unit, when the archive does not mark it as Unicode.
constexpr PROPID kpid_raw_name = kpidUserDefined + 0x5341;

// Item `index` of `archive`, with the path decoded from its bytes when Run has one for it.
ForeignEntry entry_at(IInArchive *archive, UInt32 index, const Run &run) {
    auto e = read_entry(archive, index);
    if (index < run.legacy_paths.size() && run.legacy_paths[index]) {
        e.path = *run.legacy_paths[index];
    }
    return e;
}

// For a zip: reads the names not marked as Unicode as bytes and, when any of them is not plain
// ASCII, decodes them all in the encoding asked for or guessed (one for the whole archive).
std::expected<void, Error> decode_legacy_names(IInArchive *archive, UInt32 items, Run &run) {
    std::vector<std::optional<std::string>> raw(items);
    std::vector<std::string> wide_names;
    for (UInt32 i = 0; i < items; ++i) {
        if (run.stopped()) {
            return std::unexpected(*run.error);
        }
        const auto units = string_property(archive, i, kpid_raw_name);
        if (!units) {
            continue;
        }
        std::string bytes;
        bytes.reserve(units->size());
        bool high = false;
        for (const auto u : *units) {
            if (static_cast<std::make_unsigned_t<wchar_t>>(u) > 0xFF) {
                return std::unexpected(malformed("unexpected raw zip name"));
            }
            bytes += static_cast<char>(static_cast<unsigned char>(u));
            high = high || static_cast<unsigned char>(u) >= 0x80;
        }
        if (high) {
            wide_names.push_back(bytes);
            raw[i] = std::move(bytes);
        }
    }
    if (wide_names.empty()) {
        return {};
    }
    const auto encoding = run.name_encoding == ForeignNameEncoding::automatic
                              ? guess_name_encoding(wide_names)
                              : run.name_encoding;
    run.legacy_names = encoding;
    run.legacy_paths.assign(items, std::nullopt);
    for (UInt32 i = 0; i < items; ++i) {
        if (!raw[i]) {
            continue;
        }
        auto path = decode_name(encoding, *raw[i]).value_or(std::string{});
        if (path.empty()) {
            path = decode_name_lossy(encoding, *raw[i]); // U+FFFD: refused when extracted
        }
        // As read_entry: '\' counts as a separator; a directory's trailing '/' goes.
        std::ranges::replace(path, '\\', '/');
        while (path.size() > 1 && path.back() == '/') {
            path.pop_back();
        }
        run.legacy_paths[i] = std::move(path);
    }
    return {};
}

// The sizes the archive records for the files it writes: the total of the decoding phase.
std::uint64_t recorded_bytes(IInArchive *archive, UInt32 items) {
    std::uint64_t total = 0;
    for (UInt32 i = 0; i < items; ++i) {
        const auto e = read_entry(archive, i);
        if (e.kind != ForeignEntryKind::file) {
            continue; // directories, and links and the like, which are not written
        }
        const auto size = e.size.value_or(0);
        total = size > UINT64_MAX - total ? UINT64_MAX : total + size;
    }
    return total;
}

// Extraction (or, in list mode, the sequential tar's entries) on this thread.
class ExtractCallback final : public IArchiveExtractCallback,
                              public ICryptoGetTextPassword,
                              public CMyUnknownImp {
    Z7_IFACES_IMP_UNK_2(IArchiveExtractCallback, ICryptoGetTextPassword)
    Z7_IFACE_COM7_IMP(IProgress)

  public:
    ExtractCallback(Run &run, IInArchive *archive) : run_(run), archive_(archive) {}

  private:
    ~ExtractCallback() = default;
    HRESULT entry(UInt32 index, ISequentialOutStream **out);

    Run &run_;
    IInArchive *archive_;
    std::shared_ptr<Writing> current_;
    bool encrypted_ = false;
};

Z7_COM7F_IMF(ExtractCallback::SetTotal(UInt64)) { return S_OK; }
Z7_COM7F_IMF(ExtractCallback::SetCompleted(const UInt64 *)) {
    return run_.error || run_.stopped() ? E_ABORT : S_OK;
}
Z7_COM7F_IMF(ExtractCallback::PrepareOperation(Int32)) { return S_OK; }
Z7_COM7F_IMF(ExtractCallback::CryptoGetTextPassword(BSTR *password)) {
    try {
        return password_for(run_, password);
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}

Z7_COM7F_IMF(ExtractCallback::GetStream(UInt32 index, ISequentialOutStream **outStream,
                                        Int32 askExtractMode)) {
    *outStream = nullptr;
    current_.reset();
    if (run_.error || run_.stopped()) {
        return E_ABORT;
    }
    if (askExtractMode != NArchive::NExtract::NAskMode::kExtract &&
        askExtractMode != NArchive::NExtract::NAskMode::kTest) {
        return S_OK;
    }
    try {
        return entry(index, outStream);
    } catch (const std::bad_alloc &) {
        run_.fail(Error{ErrorCode::resource_limit, "out of memory reading an entry"});
        return E_ABORT;
    } catch (...) {
        run_.fail(Error{ErrorCode::io_error, "unexpected error reading an entry"});
        return E_ABORT;
    }
}

HRESULT ExtractCallback::entry(UInt32 index, ISequentialOutStream **out) {
    auto e = entry_at(archive_, index, run_);
    encrypted_ = e.encrypted;
    if (auto r = run_.count_entry(); !r) {
        run_.fail(r.error());
        return E_ABORT;
    }
    if (run_.mode == Run::Mode::list) {
        run_.listing->push_back(std::move(e));
        return S_OK;
    }
    switch (e.kind) {
    case ForeignEntryKind::directory: {
        auto parts = components_for(e.path, run_);
        if (!parts) {
            run_.fail(parts.error());
            return E_ABORT;
        }
        if (parts->empty()) {
            return S_OK; // the top directory itself
        }
        auto made = run_.tree->make_directory(*parts, e.modified);
        if (!made) {
            run_.fail(made.error());
            return E_ABORT;
        }
        run_.summary.directories += *made;
        return S_OK;
    }
    case ForeignEntryKind::file: {
        auto parts = components_for(e.path, run_);
        if (!parts) {
            run_.fail(parts.error());
            return E_ABORT;
        }
        if (parts->empty()) {
            run_.fail(malformed("archive has a file without a name"));
            return E_ABORT;
        }
        auto file = run_.tree->begin_file(*parts);
        if (!file) {
            run_.fail(file.error());
            return E_ABORT;
        }
        run_.summary.directories += file->directories_made;
        current_ = std::make_shared<Writing>(
            Writing{std::move(file->session), file->file, e.modified, e.size, owner_executable(e)});
        CMyComPtr<ISequentialOutStream> stream = new FileOutStream(run_, current_);
        *out = stream.Detach();
        return S_OK;
    }
    default:
        run_.summary.skipped.push_back(ForeignSkipped{e.path, e.kind});
        return S_OK; // not written; 7-Zip still reads past its data
    }
}

Z7_COM7F_IMF(ExtractCallback::SetOperationResult(Int32 opRes)) {
    auto w = std::move(current_);
    if (run_.error) {
        return E_ABORT;
    }
    if (opRes != NArchive::NExtract::NOperationResult::kOK) {
        run_.fail(operation_error(opRes, encrypted_));
        return E_ABORT; // `w` going away removes the unfinished file
    }
    if (w && run_.mode == Run::Mode::extract) {
        try {
            if (auto r = finish_file(run_, *w); !r) {
                run_.fail(r.error());
                return E_ABORT;
            }
        } catch (...) {
            run_.fail(Error{ErrorCode::io_error, "unexpected error finishing a file"});
            return E_ABORT;
        }
    }
    return S_OK;
}

// The archive's own error flags, after opening and after reading.
std::expected<void, Error> check_archive(IInArchive *archive, ForeignFormat format, Run &run) {
    const auto name = std::string{foreign_format_name(format)};
    auto flags = archive_uint_property(archive, kpidErrorFlags).value_or(0);
    const auto warnings = archive_uint_property(archive, kpidWarningFlags).value_or(0);
    if (((flags | warnings) & kpv_ErrorFlags_DataAfterEnd) != 0) {
        run.summary.warnings.push_back("data after the end of the " + name + " archive (ignored)");
        flags &= ~static_cast<std::uint64_t>(kpv_ErrorFlags_DataAfterEnd);
    }
    if (flags == 0) {
        return {};
    }
    if ((flags & kpv_ErrorFlags_CrcError) != 0) {
        return std::unexpected(
            Error{ErrorCode::integrity_error, "checksum mismatch in the " + name + " archive"});
    }
    if ((flags & (kpv_ErrorFlags_UnexpectedEnd | kpv_ErrorFlags_UnavailableStart)) != 0) {
        return std::unexpected(malformed("unexpected end of the " + name + " archive (truncated)"));
    }
    if ((flags & (kpv_ErrorFlags_UnsupportedMethod | kpv_ErrorFlags_UnsupportedFeature)) != 0) {
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "the " + name + " archive uses an unsupported feature"});
    }
    char hex[16];
    std::snprintf(hex, sizeof(hex), "0x%llX", static_cast<unsigned long long>(flags));
    return std::unexpected(malformed("damaged " + name + " archive (error flags " + hex + ")"));
}

// The error of a failed handler call: the one a callback recorded, else the HRESULT's.
Error call_error(Run &run, HRESULT hr, std::string_view what) {
    if (run.error) {
        return *run.error;
    }
    if (run.stop.stop_requested()) {
        return cancelled();
    }
    return hresult_error(hr, what);
}

std::expected<CMyComPtr<IInArchive>, Error> open_file(ForeignFormat format, FileInStream *file,
                                                      Run &run) {
    auto archive = create_handler(format);
    if (!archive) {
        return std::unexpected(archive.error());
    }
    if (const auto hr = set_read_properties(*archive, format, run.limits.max_decoder_memory_bytes);
        hr != S_OK) {
        return std::unexpected(hresult_error(hr, "set the reading properties"));
    }
    if (const auto hr = static_cast<IInStream *>(file)->Seek(0, STREAM_SEEK_SET, nullptr);
        hr != S_OK) {
        return std::unexpected(hresult_error(hr, "seek"));
    }
    CMyComPtr<IArchiveOpenCallback> callback = new OpenCallback(run);
    const UInt64 max_start = 0; // the archive starts at the first byte
    run.password_given = false;
    const auto hr = (*archive)->Open(file, &max_start, callback);
    // Encrypted headers (7z -mhe) decrypted with a wrong key fail their checksum: 7-Zip reports
    // that as a wrong password too. Only the open asks for the password, so nothing else did.
    if (hr != S_OK && !run.error && run.password_given && !run.stop.stop_requested()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument, std::string{foreign_wrong_password}});
    }
    if (hr == S_FALSE && !run.error) {
        return std::unexpected(
            malformed("not a valid " + std::string{foreign_format_name(format)} + " archive"));
    }
    if (hr != S_OK) {
        return std::unexpected(call_error(run, hr, "open archive"));
    }
    if (auto r = check_archive(*archive, format, run); !r) {
        return std::unexpected(r.error());
    }
    return archive;
}

// The gzip / bzip2 / xz / zstd side: decompresses on its own thread into the pipe.
class StreamCallback final : public IArchiveExtractCallback, public CMyUnknownImp {
    Z7_IFACES_IMP_UNK_1(IArchiveExtractCallback)
    Z7_IFACE_COM7_IMP(IProgress)

  public:
    StreamCallback(ISequentialOutStream *pipe, std::stop_token stop)
        : pipe_(pipe), stop_(std::move(stop)) {}
    void release() { pipe_.Release(); }
    Int32 result = NArchive::NExtract::NOperationResult::kOK;
    bool reported = false;

  private:
    ~StreamCallback() = default;
    CMyComPtr<ISequentialOutStream> pipe_;
    std::stop_token stop_;
};

Z7_COM7F_IMF(StreamCallback::SetTotal(UInt64)) { return S_OK; }
Z7_COM7F_IMF(StreamCallback::SetCompleted(const UInt64 *)) {
    return stop_.stop_requested() ? E_ABORT : S_OK;
}
Z7_COM7F_IMF(StreamCallback::PrepareOperation(Int32)) { return S_OK; }
Z7_COM7F_IMF(StreamCallback::GetStream(UInt32 index, ISequentialOutStream **outStream,
                                       Int32 askExtractMode)) {
    *outStream = nullptr;
    if (index == 0 && askExtractMode == NArchive::NExtract::NAskMode::kExtract && pipe_) {
        CMyComPtr<ISequentialOutStream> s = pipe_;
        *outStream = s.Detach();
    }
    return S_OK;
}
Z7_COM7F_IMF(StreamCallback::SetOperationResult(Int32 opRes)) {
    result = opRes;
    reported = true;
    return S_OK;
}

// Runs `body` on the decompressed contents of the single-stream archive `format`. With `to_end`,
// what `body` leaves unread is read and dropped, and the stream's own result (checksum) must be
// clean; without it (detection), the decompression is just stopped.
using StreamBody = std::function<std::expected<void, Error>(PeekInStream &, const ForeignEntry &)>;

std::expected<void, Error> with_stream(ForeignFormat format, FileInStream *file, Run &run,
                                       bool to_end, const StreamBody &body) {
    auto archive = open_file(format, file, run);
    if (!archive) {
        return std::unexpected(archive.error());
    }
    UInt32 items = 0;
    if ((*archive)->GetNumberOfItems(&items) != S_OK || items != 1) {
        return std::unexpected(malformed("expected one stream in the " +
                                         std::string{foreign_format_name(format)} + " file"));
    }
    const auto outer = read_entry(*archive, 0);

    CStreamBinder binder;
    if (const auto hr = binder.Create_ReInit(); hr != S_OK) {
        return std::unexpected(hresult_error(hr, "create the decompression pipe"));
    }
    std::expected<void, Error> result;
    HRESULT outer_hr = S_OK;
    ComRef<IArchiveExtractCallback, StreamCallback> callback;
    {
        CMyComPtr<ISequentialInStream> pipe_in;
        CMyComPtr<ISequentialOutStream> pipe_out;
        binder.CreateStreams2(pipe_in, pipe_out);
        callback =
            ComRef<IArchiveExtractCallback, StreamCallback>(new StreamCallback(pipe_out, run.stop));
        pipe_out.Release();
        std::thread writer;
        try {
            writer = std::thread([&] {
                const UInt32 index = 0;
                outer_hr = (*archive)->Extract(&index, 1, 0, callback.get());
                // Drops the last reference to the pipe's out-stream, whose destructor closes the
                // writing side once (CBinderOutStream). A second CloseWrite here raced with the
                // reader (TSan, 2026-12-19).
                callback->release();
            });
        } catch (const std::system_error &) {
            callback->release();
            return std::unexpected(
                Error{ErrorCode::resource_limit, "cannot start the decompression thread"});
        }
        {
            ComRef<ISequentialInStream, PeekInStream> peek(new PeekInStream(pipe_in));
            result = body(*peek, outer);
            if (result && to_end) {
                std::vector<std::byte> sink(copy_chunk);
                for (;;) {
                    if (run.stop.stop_requested()) {
                        result = std::unexpected(cancelled());
                        break;
                    }
                    UInt32 got = 0;
                    if (const auto hr =
                            peek.get()->Read(sink.data(), static_cast<UInt32>(sink.size()), &got);
                        hr != S_OK) {
                        result = std::unexpected(hresult_error(hr, "read the decompressed data"));
                        break;
                    }
                    if (got == 0) {
                        break;
                    }
                }
            }
        }
        // The last reference to the pipe's in-stream: its destructor calls CloseRead_CallOnce,
        // which lets the writer finish if the reading stopped early. It must run only once.
        pipe_in.Release();
        writer.join();
    }
    auto checked = to_end ? check_archive(*archive, format, run) : std::expected<void, Error>{};
    (*archive)->Close();
    if (!to_end) {
        return result;
    }
    // A damaged stream is the cause even when what read it failed too (it saw the data end).
    if (callback->reported && callback->result != NArchive::NExtract::NOperationResult::kOK) {
        return std::unexpected(operation_error(callback->result, false));
    }
    if (!result) {
        return result;
    }
    if (outer_hr != S_OK) {
        return std::unexpected(call_error(run, outer_hr, "decompress"));
    }
    return checked;
}

// A stream that holds no tar is named like gunzip names it by default: the archive's file name
// without its last extension. The name a gzip header may store is not used: 7-Zip decodes it in
// the local code page on Windows and as UTF-8 elsewhere, so it would differ between platforms.
std::expected<std::string, Error> single_name(const std::filesystem::path &archive, Run &run) {
    const auto stem = utf8(archive.filename().stem());
    if (!stem.empty()) {
        auto parts = components_for(stem, run);
        if (parts && parts->size() == 1) {
            return parts->front();
        }
    }
    return std::unexpected(
        Error{ErrorCode::unsafe_path, "no usable name for the decompressed file: " + stem});
}

// Opens the tar in `peek` sequentially and runs the extract callback (list mode: test mode).
std::expected<void, Error> read_tar(PeekInStream &peek, Run &run) {
    auto tar = create_handler(ForeignFormat::tar);
    if (!tar) {
        return std::unexpected(tar.error());
    }
    if (const auto hr =
            set_read_properties(*tar, ForeignFormat::tar, run.limits.max_decoder_memory_bytes);
        hr != S_OK) {
        return std::unexpected(hresult_error(hr, "set the reading properties"));
    }
    CMyComPtr<IArchiveOpenSeq> sequential;
    (*tar)->QueryInterface(IID_IArchiveOpenSeq, reinterpret_cast<void **>(&sequential));
    if (!sequential) {
        return std::unexpected(
            Error{ErrorCode::not_implemented, "tar handler cannot read a stream"});
    }
    if (const auto hr = sequential->OpenSeq(&peek); hr != S_OK) {
        return std::unexpected(hr == S_FALSE ? malformed("not a valid tar archive")
                                             : call_error(run, hr, "open tar"));
    }
    CMyComPtr<IArchiveExtractCallback> callback = new ExtractCallback(run, *tar);
    const auto hr =
        (*tar)->Extract(nullptr, all_items, run.mode == Run::Mode::list ? 1 : 0, callback);
    if (run.error) {
        return std::unexpected(*run.error);
    }
    if (hr != S_OK) {
        return std::unexpected(call_error(run, hr, "read tar"));
    }
    auto checked = check_archive(*tar, ForeignFormat::tar, run);
    (*tar)->Close();
    return checked;
}

// Everything of `path` through `run` (list or extract); returns the layers it found.
std::expected<ForeignLayers, Error> read_layers(const std::filesystem::path &path, Run &run) {
    auto file = FileInStream::open(path);
    if (!file) {
        return std::unexpected(file.error());
    }
    std::vector<std::byte> head(peek_size);
    const auto got = (*file)->read_at(0, head);
    if (!got) {
        return std::unexpected(got.error());
    }
    head.resize(*got);
    switch (rar_signature(head)) {
    case RarSignature::rar5:
        if (auto r = read_rar(path, run); !r) {
            return std::unexpected(r.error());
        }
        return ForeignLayers{ForeignFormat::rar, std::nullopt};
    case RarSignature::old:
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "RAR 4 and older archives are not supported yet"});
    case RarSignature::none:
        break;
    }
    const auto format = sniff(head, all_formats);
    if (!format) {
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "not an archive SeedArc can read (zip, 7z, tar, gzip, bzip2, "
                                     "xz, zstd, rar)"});
    }
    ForeignLayers layers{*format, std::nullopt};
    if (!is_stream(*format)) {
        auto archive = open_file(*format, file->spec(), run);
        if (!archive) {
            return std::unexpected(archive.error());
        }
        UInt32 items = 0;
        if (const auto hr = (*archive)->GetNumberOfItems(&items); hr != S_OK) {
            return std::unexpected(call_error(run, hr, "count entries"));
        }
        if (items > run.limits.max_entries) {
            return std::unexpected(Error{ErrorCode::resource_limit,
                                         "archive has more than " +
                                             std::to_string(run.limits.max_entries) + " entries"});
        }
        if (*format == ForeignFormat::zip) {
            if (auto r = decode_legacy_names(*archive, items, run); !r) {
                return std::unexpected(r.error());
            }
        }
        if (run.mode == Run::Mode::list) {
            for (UInt32 i = 0; i < items; ++i) {
                if (run.stopped()) {
                    return std::unexpected(*run.error);
                }
                if (auto r = run.count_entry(); !r) {
                    return std::unexpected(r.error());
                }
                run.listing->push_back(entry_at(*archive, i, run));
            }
        } else {
            if (run.progress != nullptr) {
                run.progress->begin(ProgressPhase::decoding, recorded_bytes(*archive, items));
            }
            CMyComPtr<IArchiveExtractCallback> callback = new ExtractCallback(run, *archive);
            const auto hr = (*archive)->Extract(nullptr, all_items, 0, callback);
            if (run.error) {
                return std::unexpected(*run.error);
            }
            if (hr != S_OK) {
                return std::unexpected(call_error(run, hr, "extract"));
            }
            if (auto r = check_archive(*archive, *format, run); !r) {
                return std::unexpected(r.error());
            }
            if (run.progress != nullptr) {
                run.progress->end();
            }
        }
        (*archive)->Close();
        return layers;
    }
    if (run.progress != nullptr) {
        // A compressed stream records no size for what it holds: count the archive's bytes read
        // (listing one decodes it whole too).
        run.counting_output = false;
        run.progress->begin(ProgressPhase::decoding, (*file)->size());
        (*file)->report_reads(run.progress);
    }
    auto streamed = with_stream(
        *format, file->spec(), run, true,
        [&](PeekInStream &peek, const ForeignEntry &outer) -> std::expected<void, Error> {
            if (const auto hr = peek.fill(peek_size); hr != S_OK) {
                return std::unexpected(call_error(run, hr, "decompress"));
            }
            if (sniff(peek.head(), tar_only)) {
                layers.inner = ForeignFormat::tar;
                return read_tar(peek, run);
            }
            if (auto r = run.count_entry(); !r) {
                return r;
            }
            const auto name = single_name(path, run);
            std::vector<std::byte> buffer(copy_chunk);
            if (run.mode == Run::Mode::list) {
                std::uint64_t total = 0;
                for (;;) {
                    if (run.stopped()) {
                        return std::unexpected(*run.error);
                    }
                    UInt32 n = 0;
                    if (const auto hr = static_cast<ISequentialInStream &>(peek).Read(
                            buffer.data(), static_cast<UInt32>(buffer.size()), &n);
                        hr != S_OK) {
                        return std::unexpected(call_error(run, hr, "decompress"));
                    }
                    if (n == 0) {
                        break;
                    }
                    total += n;
                }
                ForeignEntry e;
                e.path = name ? *name : utf8(path.filename().stem());
                e.size = total;
                e.modified = outer.modified;
                run.listing->push_back(std::move(e));
                return {};
            }
            if (!name) {
                return std::unexpected(name.error());
            }
            const std::array parts{*name};
            auto file = run.tree->begin_file(parts);
            if (!file) {
                return std::unexpected(file.error());
            }
            Writing w{std::move(file->session), file->file, outer.modified, std::nullopt};
            for (;;) {
                if (run.stopped()) {
                    return std::unexpected(*run.error);
                }
                UInt32 n = 0;
                if (const auto hr = static_cast<ISequentialInStream &>(peek).Read(
                        buffer.data(), static_cast<UInt32>(buffer.size()), &n);
                    hr != S_OK) {
                    return std::unexpected(call_error(run, hr, "decompress"));
                }
                if (n == 0) {
                    break;
                }
                if (auto r = append(run, w, std::span{buffer.data(), std::size_t{n}}); !r) {
                    return r;
                }
            }
            return finish_file(run, w);
        });
    (*file)->report_reads(nullptr);
    if (!streamed) {
        return std::unexpected(streamed.error());
    }
    if (run.progress != nullptr) {
        run.progress->end();
    }
    return layers;
}

// The decoders' memory goes through the capped allocators of patch 0007 (decoder_alloc.hpp). When
// the cap refused a block during this read, the failure is reported as the limit: the decoders
// turn the refusal into "out of memory", and the xz decoder even into a data error.
std::expected<void, Error>
with_decoder_cap(const Run &run, const std::function<std::expected<void, Error>()> &read) {
    set_decoder_memory_limit(run.limits.max_dictionary_bytes, run.limits.max_decoder_memory_bytes);
    const auto before = decoder_refusals().count;
    auto r = read();
    if (!r && r.error().code != ErrorCode::cancelled) {
        if (const auto after = decoder_refusals(); after.count != before) {
            return std::unexpected(Error{
                ErrorCode::resource_limit,
                after.last_by_total
                    ? "the archive's decoders would hold more than " +
                          std::to_string(run.limits.max_decoder_memory_bytes) +
                          " bytes at once (the decoder memory limit; a block of " +
                          std::to_string(after.last_size) + " bytes was refused)"
                    : "the archive needs " + std::to_string(after.last_size) +
                          " bytes of decoder memory (dictionary, window or model); the limit is " +
                          std::to_string(run.limits.max_dictionary_bytes) + " bytes"});
        }
    }
    return r;
}

std::expected<ForeignLayers, Error> read_all(const std::filesystem::path &path, Run &run) {
    ForeignLayers layers{};
    if (auto r = with_decoder_cap(run,
                                  [&]() -> std::expected<void, Error> {
                                      auto l = read_layers(path, run);
                                      if (!l) {
                                          return std::unexpected(l.error());
                                      }
                                      layers = *l;
                                      return {};
                                  });
        !r) {
        return std::unexpected(r.error());
    }
    return layers;
}

Error out_of_memory() { return {ErrorCode::resource_limit, "out of memory"}; }

// The archive file's own mark of the web (ForeignExtractOptions::propagate_zone_identifier):
// empty when it has none. A stream that exists but cannot be read, or is larger than the cap,
// gives the plain internet-zone mark instead, so that the files are never left unmarked.
std::vector<std::byte> archive_zone_identifier(const std::filesystem::path &archive) {
#ifdef _WIN32
    constexpr std::string_view internet = "[ZoneTransfer]\r\nZoneId=3\r\n";
    const auto marked = [&] {
        const auto *b = reinterpret_cast<const std::byte *>(internet.data());
        return std::vector<std::byte>(b, b + internet.size());
    };
    const std::wstring stream = archive.native() + L":Zone.Identifier";
    const HANDLE h = ::CreateFileW(stream.c_str(), GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const auto code = ::GetLastError();
        // No stream (or a file system without streams): not marked. Refused access: it is there.
        return code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION
                   ? marked()
                   : std::vector<std::byte>{};
    }
    std::vector<std::byte> contents(max_zone_identifier_bytes + 1);
    std::size_t got = 0;
    bool failed = false;
    while (got < contents.size()) {
        DWORD done = 0;
        if (!::ReadFile(h, contents.data() + got, static_cast<DWORD>(contents.size() - got), &done,
                        nullptr)) {
            failed = true;
            break;
        }
        if (done == 0) {
            break;
        }
        got += done;
    }
    ::CloseHandle(h);
    if (failed || got > max_zone_identifier_bytes) {
        return marked();
    }
    contents.resize(got);
    return contents;
#else
    (void)archive;
    return {};
#endif
}
} // namespace
} // namespace foreign

using foreign::Run;

std::string_view foreign_name_encoding_label(ForeignNameEncoding encoding) noexcept {
    switch (encoding) {
    case ForeignNameEncoding::automatic:
        return "auto";
    case ForeignNameEncoding::utf8:
        return "utf-8";
    case ForeignNameEncoding::gbk:
        return "gbk";
    case ForeignNameEncoding::big5:
        return "big5";
    case ForeignNameEncoding::shift_jis:
        return "shift_jis";
    case ForeignNameEncoding::euc_kr:
        return "euc-kr";
    }
    return "auto";
}

std::optional<ForeignNameEncoding> parse_foreign_name_encoding(std::string_view name) {
    std::string key;
    for (const auto c : name) {
        key += c == '_' ? '-' : static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    }
    struct Alias {
        std::string_view name;
        ForeignNameEncoding encoding;
    };
    constexpr std::array aliases{Alias{"auto", ForeignNameEncoding::automatic},
                                 Alias{"utf-8", ForeignNameEncoding::utf8},
                                 Alias{"utf8", ForeignNameEncoding::utf8},
                                 Alias{"gbk", ForeignNameEncoding::gbk},
                                 Alias{"cp936", ForeignNameEncoding::gbk},
                                 Alias{"big5", ForeignNameEncoding::big5},
                                 Alias{"cp950", ForeignNameEncoding::big5},
                                 Alias{"shift-jis", ForeignNameEncoding::shift_jis},
                                 Alias{"sjis", ForeignNameEncoding::shift_jis},
                                 Alias{"cp932", ForeignNameEncoding::shift_jis},
                                 Alias{"euc-kr", ForeignNameEncoding::euc_kr},
                                 Alias{"cp949", ForeignNameEncoding::euc_kr}};
    for (const auto &a : aliases) {
        if (a.name == key) {
            return a.encoding;
        }
    }
    return std::nullopt;
}

std::expected<std::optional<ForeignLayers>, Error>
detect_foreign_archive(const std::filesystem::path &archive, std::stop_token stop) {
    try {
        auto file = foreign::FileInStream::open(archive);
        if (!file) {
            return std::unexpected(file.error());
        }
        std::vector<std::byte> head(foreign::peek_size);
        const auto got = (*file)->read_at(0, head);
        if (!got) {
            return std::unexpected(got.error());
        }
        head.resize(*got);
        if (foreign::rar_signature(head) != foreign::RarSignature::none) {
            return ForeignLayers{ForeignFormat::rar, std::nullopt}; // RAR 4: refused when read
        }
        const auto format = foreign::sniff(head, foreign::all_formats);
        if (!format) {
            return std::nullopt;
        }
        ForeignLayers layers{*format, std::nullopt};
        if (!foreign::is_stream(*format)) {
            return layers;
        }
        const ForeignLimits limits;
        std::vector<ForeignEntry> sink;
        Run run{Run::Mode::list, limits, stop};
        run.listing = &sink;
        foreign::set_decoder_memory_limit(limits.max_dictionary_bytes,
                                          limits.max_decoder_memory_bytes);
        auto r = foreign::with_stream(
            *format, file->spec(), run, false,
            [&](foreign::PeekInStream &peek, const ForeignEntry &) -> std::expected<void, Error> {
                if (const auto hr = peek.fill(foreign::peek_size); hr != S_OK) {
                    return std::unexpected(foreign::call_error(run, hr, "decompress"));
                }
                if (foreign::sniff(peek.head(), foreign::tar_only)) {
                    layers.inner = ForeignFormat::tar;
                }
                return {};
            });
        if (!r) {
            return std::unexpected(r.error());
        }
        return layers;
    } catch (const std::bad_alloc &) {
        return std::unexpected(foreign::out_of_memory());
    }
}

std::expected<ForeignListing, Error> list_foreign_archive(const std::filesystem::path &archive,
                                                          const ForeignLimits &limits,
                                                          std::stop_token stop) {
    return list_foreign_archive(archive, limits, std::nullopt, std::move(stop));
}

std::expected<ForeignListing, Error>
list_foreign_archive(const std::filesystem::path &archive, const ForeignLimits &limits,
                     const std::optional<std::string> &password, std::stop_token stop) {
    ForeignListOptions options;
    options.limits = limits;
    options.password = password;
    return list_foreign_archive(archive, options, std::move(stop));
}

std::expected<ForeignListing, Error> list_foreign_archive(const std::filesystem::path &archive,
                                                          const ForeignListOptions &options,
                                                          std::stop_token stop) {
    try {
        ForeignListing listing;
        solid::ProgressReporter progress(options.on_progress);
        Run run{Run::Mode::list, options.limits, stop};
        run.password = &options.password;
        run.progress = &progress;
        run.name_encoding = options.name_encoding;
        run.listing = &listing.entries;
        auto layers = foreign::read_all(archive, run);
        if (!layers) {
            return std::unexpected(layers.error());
        }
        listing.layers = *layers;
        listing.legacy_names = run.legacy_names;
        return listing;
    } catch (const std::bad_alloc &) {
        return std::unexpected(foreign::out_of_memory());
    }
}

std::expected<ForeignExtractSummary, Error>
extract_foreign_archive(const std::filesystem::path &archive,
                        const std::filesystem::path &new_directory,
                        const ForeignExtractOptions &options, std::stop_token stop) {
    try {
        std::error_code ec;
        const auto target = std::filesystem::absolute(new_directory, ec);
        if (ec || !target.has_filename()) {
            return std::unexpected(Error{ErrorCode::invalid_argument, "bad target directory"});
        }
        auto parent = SafeOutputDirectory::open_existing(target.parent_path());
        if (!parent) {
            return std::unexpected(parent.error());
        }
        auto staging = parent->create_staging_child(foreign::utf8(target.filename()));
        if (!staging) {
            return std::unexpected(staging.error());
        }
        foreign::OutputTree tree(std::move(*staging), stop);
        if (options.propagate_zone_identifier) {
            tree.set_zone_identifier(foreign::archive_zone_identifier(archive));
        }
        solid::ProgressReporter progress(options.on_progress);
        Run run{Run::Mode::extract, options.limits, stop};
        run.password = &options.password;
        run.name_encoding = options.name_encoding;
        run.tree = &tree;
        run.progress = &progress;
        auto layers = foreign::read_all(archive, run);
        std::expected<void, Error> r;
        if (!layers) {
            r = std::unexpected(layers.error());
        } else {
            r = tree.publish(options.recheck_contents, &progress);
        }
        if (!r) {
            auto e = r.error();
            if (const auto left = tree.rollback(); !left.empty()) {
                e.message += "; " + left;
            }
            return std::unexpected(std::move(e));
        }
        run.summary.layers = *layers;
        run.summary.legacy_names = run.legacy_names;
        run.summary.zone_identifier = !tree.zone_identifier().empty();
        if (run.stripped_root) {
            run.summary.warnings.emplace_back("leading '/' removed from names");
        }
        return std::move(run.summary);
    } catch (const std::bad_alloc &) {
        return std::unexpected(foreign::out_of_memory());
    }
}
} // namespace seedarc::experimental