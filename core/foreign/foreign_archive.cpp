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
#include "foreign/output_tree.hpp"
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

Error cancelled() { return {ErrorCode::cancelled, "extraction cancelled"}; }

Error malformed(std::string message) { return {ErrorCode::malformed_archive, std::move(message)}; }

std::string utf8(const std::filesystem::path &p) {
    const auto s = p.u8string();
    return {s.begin(), s.end()};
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
        return {ErrorCode::invalid_argument, "wrong password"};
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

// What one run collects; shared by the callbacks of this thread.
struct Run {
    enum class Mode { list, extract };
    Run(Mode m, const ForeignLimits &l, std::stop_token s)
        : mode(m), limits(l), stop(std::move(s)) {}

    Mode mode = Mode::extract;
    const ForeignLimits &limits;
    std::stop_token stop;
    const std::optional<std::string> *password = nullptr;
    OutputTree *tree = nullptr;                   // extract
    ForeignExtractSummary summary;                // extract
    std::vector<ForeignEntry> *listing = nullptr; // list
    std::uint64_t entries = 0;
    std::uint64_t written = 0;
    std::optional<Error> error;
    bool stripped_root = false;

    void fail(Error e) {
        if (!error) {
            error = std::move(e);
        }
    }
    bool stopped() {
        if (stop.stop_requested()) {
            fail(cancelled());
            return true;
        }
        return false;
    }
    std::expected<void, Error> count_entry() {
        if (++entries > limits.max_entries) {
            return std::unexpected(
                Error{ErrorCode::resource_limit,
                      "archive has more than " + std::to_string(limits.max_entries) + " entries"});
        }
        return {};
    }
    std::expected<void, Error> count_bytes(std::uint64_t n) {
        if (limits.max_output_bytes &&
            n > *limits.max_output_bytes - std::min(written, *limits.max_output_bytes)) {
            return std::unexpected(Error{ErrorCode::resource_limit,
                                         "extraction would write more than " +
                                             std::to_string(*limits.max_output_bytes) + " bytes"});
        }
        written += n;
        return {};
    }
};

// An entry's path as output components: the name conversions of foreign_archive.hpp, then the
// archive path profile. Empty: the entry names the top directory itself.
std::expected<std::vector<std::string>, Error> components_for(const std::string &path, Run &run) {
    const auto shown = [&] { return path.empty() ? std::string{"(no name)"} : path; };
    const auto decoded = internal::unicode::decode_utf8(path);
    if (!decoded) {
        return std::unexpected(
            Error{ErrorCode::unsafe_path, "file name does not decode: " + shown()});
    }
    for (const auto c : *decoded) {
        // U+FFFD: a code unit that did not convert; U+EF80..U+EFFF: 7-Zip's escapes for bytes
        // that are not UTF-8 (names in a legacy code page).
        if (c == 0xFFFD || (c >= 0xEF80 && c <= 0xEFFF)) {
            return std::unexpected(Error{ErrorCode::unsafe_path,
                                         "file name is not UTF-8 (names in legacy code pages are "
                                         "not supported yet): " +
                                             shown()});
        }
    }
    if (!path.empty() && path.front() == '/') {
        run.stripped_root = true;
    }
    std::vector<std::string> out;
    std::u32string_view rest{*decoded};
    while (!rest.empty()) {
        const auto slash = rest.find(U'/');
        const auto part = rest.substr(0, slash);
        rest = slash == std::u32string_view::npos ? std::u32string_view{} : rest.substr(slash + 1);
        if (part.empty() || part == U".") {
            continue;
        }
        if (part == U"..") {
            return std::unexpected(
                Error{ErrorCode::unsafe_path, "archive path leaves the target: " + shown()});
        }
        out.push_back(internal::unicode::encode_utf8(internal::unicode::to_nfc(part)));
    }
    if (out.empty()) {
        return out;
    }
    std::string joined;
    for (const auto &c : out) {
        joined += joined.empty() ? "" : "/";
        joined += c;
    }
    PathLimits limits;
    limits.max_entries = std::max<std::size_t>(run.limits.max_entries, 1);
    if (auto r = validate_archive_path(joined, limits); !r) {
        return std::unexpected(Error{r.error().code, r.error().message + ": " + shown()});
    }
    return out;
}

// A file being written: shared by the extract callback and the stream 7-Zip writes into.
struct Writing {
    SafeOutputFile session;
    std::size_t node = 0;
    std::optional<std::int64_t> modified;
    // The size the archive records for the entry, if any: writing past it is an error (ADR-0023
    // D5), whatever the handler itself checks.
    std::optional<std::uint64_t> declared;
};

std::expected<void, Error> finish_file(Run &run, Writing &w) {
    if (w.modified) {
        if (auto r = w.session.set_modified_time(*w.modified); !r) {
            return r;
        }
    }
    const auto id = w.session.identity();
    const auto size = w.session.bytes_written();
    const auto crc = w.session.checksum();
    if (auto r = w.session.commit(size, run.stop); !r) {
        return r;
    }
    run.tree->committed(w.node, id, size, crc);
    ++run.summary.files;
    run.summary.bytes += size;
    return {};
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
        if (const auto &d = writing_->declared;
            d && size > *d - std::min(writing_->session.bytes_written(), *d)) {
            run_.fail(Error{ErrorCode::malformed_archive,
                            "an entry holds more data than its recorded size"});
            return E_ABORT;
        }
        if (auto r = run_.count_bytes(size); !r) {
            run_.fail(r.error());
            return E_ABORT;
        }
        if (auto r = writing_->session.append(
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
        run.fail(Error{ErrorCode::invalid_argument, "archive is encrypted: a password is needed"});
        return E_ABORT;
    }
    const auto wide = to_wide(**run.password);
    *password = ::SysAllocString(wide.c_str());
    return *password != nullptr ? S_OK : E_OUTOFMEMORY;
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
    auto e = read_entry(archive_, index);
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
        auto made = run_.tree->make_directory(*parts);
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
            Writing{std::move(file->session), file->file, e.modified, e.size});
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
    if (const auto hr = force_utf8_names(*archive, format); hr != S_OK) {
        return std::unexpected(hresult_error(hr, "set the name encoding"));
    }
    if (const auto hr = static_cast<IInStream *>(file)->Seek(0, STREAM_SEEK_SET, nullptr);
        hr != S_OK) {
        return std::unexpected(hresult_error(hr, "seek"));
    }
    CMyComPtr<IArchiveOpenCallback> callback = new OpenCallback(run);
    const UInt64 max_start = 0; // the archive starts at the first byte
    const auto hr = (*archive)->Open(file, &max_start, callback);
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
    if (const auto hr = force_utf8_names(*tar, ForeignFormat::tar); hr != S_OK) {
        return std::unexpected(hresult_error(hr, "set the name encoding"));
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
std::expected<ForeignLayers, Error> read_all(const std::filesystem::path &path, Run &run) {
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
    const auto format = sniff(head, all_formats);
    if (!format) {
        return std::unexpected(Error{ErrorCode::unsupported_feature,
                                     "not an archive SeedArc can read (zip, 7z, tar, gzip, bzip2, "
                                     "xz, zstd)"});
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
        if (run.mode == Run::Mode::list) {
            for (UInt32 i = 0; i < items; ++i) {
                if (run.stopped()) {
                    return std::unexpected(*run.error);
                }
                if (auto r = run.count_entry(); !r) {
                    return std::unexpected(r.error());
                }
                run.listing->push_back(read_entry(*archive, i));
            }
        } else {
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
        }
        (*archive)->Close();
        return layers;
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
                if (auto r = run.count_bytes(n); !r) {
                    return r;
                }
                if (auto r = w.session.append(std::span{buffer.data(), std::size_t{n}}); !r) {
                    return r;
                }
            }
            return finish_file(run, w);
        });
    if (!streamed) {
        return std::unexpected(streamed.error());
    }
    return layers;
}

Error out_of_memory() { return {ErrorCode::resource_limit, "out of memory"}; }
} // namespace
} // namespace foreign

using foreign::Run;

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
    try {
        ForeignListing listing;
        Run run{Run::Mode::list, limits, stop};
        run.listing = &listing.entries;
        auto layers = foreign::read_all(archive, run);
        if (!layers) {
            return std::unexpected(layers.error());
        }
        listing.layers = *layers;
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
        Run run{Run::Mode::extract, options.limits, stop};
        run.password = &options.password;
        run.tree = &tree;
        auto layers = foreign::read_all(archive, run);
        std::expected<void, Error> r;
        if (!layers) {
            r = std::unexpected(layers.error());
        } else {
            r = tree.publish(options.recheck_contents);
        }
        if (!r) {
            auto e = r.error();
            if (const auto left = tree.rollback(); !left.empty()) {
                e.message += "; " + left;
            }
            return std::unexpected(std::move(e));
        }
        run.summary.layers = *layers;
        if (run.stripped_root) {
            run.summary.warnings.emplace_back("leading '/' removed from names");
        }
        return std::move(run.summary);
    } catch (const std::bad_alloc &) {
        return std::unexpected(foreign::out_of_memory());
    }
}
} // namespace seedarc::experimental