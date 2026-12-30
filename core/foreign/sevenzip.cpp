// SPDX-License-Identifier: GPL-3.0-or-later
#include "foreign/sevenzip.hpp"

#include "7zip/PropID.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// The handler registry of 7-Zip's archive DLL (7zip/Archive/ArchiveExports.cpp, built into the
// seedarc_7zip library); 7-Zip declares these only inside that file.
STDAPI GetNumberOfFormats(UINT32 *numFormats);
STDAPI GetHandlerProperty2(UInt32 formatIndex, PROPID propID, PROPVARIANT *value);
STDAPI CreateArchiver(const GUID *clsid, const GUID *iid, void **outObject);
STDAPI GetIsArc(UInt32 formatIndex, Func_IsArc *isArc);

namespace seedarc::experimental::foreign {
namespace {
constexpr std::array all_formats{
    ForeignFormat::seven_zip, ForeignFormat::zip,   ForeignFormat::xz, ForeignFormat::zstd,
    ForeignFormat::gzip,      ForeignFormat::bzip2, ForeignFormat::tar};

struct Registered {
    bool found = false;
    UInt32 index = 0;
    GUID clsid{};
    Func_IsArc is_arc = nullptr;
    // Without an IsArc function (7z, xz): the signatures (one, or several for kMultiSignature) at
    // this offset.
    std::vector<std::string> signatures;
    std::uint32_t signature_offset = 0;
};

// The registry entry of `format`, looked up by 7-Zip's handler name.
Registered lookup(ForeignFormat format) {
    const auto wanted = foreign_format_name(format);
    UINT32 count = 0;
    if (GetNumberOfFormats(&count) != S_OK) {
        return {};
    }
    for (UInt32 i = 0; i < count; ++i) {
        NWindows::NCOM::CPropVariant name;
        if (GetHandlerProperty2(i, NArchive::NHandlerPropID::kName, &name) != S_OK ||
            name.vt != VT_BSTR) {
            continue;
        }
        const std::wstring_view n{name.bstrVal};
        if (!std::ranges::equal(
                n, wanted, [](wchar_t a, char b) { return a == static_cast<unsigned char>(b); })) {
            continue;
        }
        Registered r;
        NWindows::NCOM::CPropVariant id;
        if (GetHandlerProperty2(i, NArchive::NHandlerPropID::kClassID, &id) != S_OK ||
            id.vt != VT_BSTR || ::SysStringByteLen(id.bstrVal) != sizeof(GUID)) {
            return {};
        }
        std::memcpy(&r.clsid, id.bstrVal, sizeof(GUID));
        if (GetIsArc(i, &r.is_arc) != S_OK) {
            r.is_arc = nullptr;
        }
        NWindows::NCOM::CPropVariant sig;
        if (GetHandlerProperty2(i, NArchive::NHandlerPropID::kSignature, &sig) == S_OK &&
            sig.vt == VT_BSTR) {
            r.signatures.emplace_back(reinterpret_cast<const char *>(sig.bstrVal),
                                      ::SysStringByteLen(sig.bstrVal));
        }
        NWindows::NCOM::CPropVariant multi;
        if (GetHandlerProperty2(i, NArchive::NHandlerPropID::kMultiSignature, &multi) == S_OK &&
            multi.vt == VT_BSTR) {
            // Each signature: one length byte, then its bytes.
            const std::string_view all{reinterpret_cast<const char *>(multi.bstrVal),
                                       ::SysStringByteLen(multi.bstrVal)};
            for (std::size_t at = 0; at < all.size();) {
                const auto len = static_cast<unsigned char>(all[at]);
                if (len == 0 || at + 1 + len > all.size()) {
                    break;
                }
                r.signatures.emplace_back(all.substr(at + 1, len));
                at += 1 + std::size_t{len};
            }
        }
        NWindows::NCOM::CPropVariant offset;
        if (GetHandlerProperty2(i, NArchive::NHandlerPropID::kSignatureOffset, &offset) == S_OK &&
            offset.vt == VT_UI4) {
            r.signature_offset = offset.ulVal;
        }
        r.index = i;
        r.found = true;
        return r;
    }
    return {};
}

void append_utf8(std::string &out, char32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}
} // namespace

// ---- FileInStream ----

FileInStream::~FileInStream() {
#ifndef _WIN32
    if (fd_ >= 0) {
        ::close(fd_);
    }
#endif
}

std::expected<FileRef, Error> FileInStream::open(const std::filesystem::path &path) {
    FileRef stream;
    try {
        stream = FileRef(new FileInStream);
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory opening archive"});
    }
#ifdef _WIN32
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return std::unexpected(
            Error{ErrorCode::io_error, "cannot open the archive (not a regular file)"});
    }
    stream->file_.open(path, std::ios::in | std::ios::binary);
    if (!stream->file_.is_open()) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot open the archive"});
    }
    const auto end = stream->file_.rdbuf()->pubseekoff(0, std::ios::end, std::ios::in);
    if (end == std::streampos(std::streamoff(-1))) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot read archive size"});
    }
    stream->size_ = static_cast<std::uint64_t>(std::streamoff(end));
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot open the archive"});
    }
    stream->fd_ = fd;
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        return std::unexpected(
            Error{ErrorCode::io_error, "cannot open the archive (not a regular file)"});
    }
    stream->size_ = static_cast<std::uint64_t>(st.st_size);
#endif
    return stream;
}

std::expected<std::size_t, Error> FileInStream::read_at(std::uint64_t offset,
                                                        std::span<std::byte> out) {
    if (offset >= size_ || out.empty()) {
        return 0;
    }
#ifdef _WIN32
    const auto n = static_cast<std::streamsize>(std::min<std::uint64_t>(
        out.size(),
        std::min<std::uint64_t>(size_ - offset, std::numeric_limits<std::streamsize>::max())));
    auto *buf = file_.rdbuf();
    if (buf->pubseekpos(static_cast<std::streamoff>(base_ + offset), std::ios::in) ==
        std::streampos(std::streamoff(-1))) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot seek in archive"});
    }
    const auto got = buf->sgetn(reinterpret_cast<char *>(out.data()), n);
    if (got < 0) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot read archive"});
    }
    return static_cast<std::size_t>(got);
#else
    const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(
        out.size(),
        std::min<std::uint64_t>(size_ - offset,
                                static_cast<std::uint64_t>(std::numeric_limits<ssize_t>::max()))));
    const auto at = static_cast<off_t>(base_ + offset);
    ssize_t got = 0;
    do {
        got = ::pread(fd_, out.data(), n, at);
    } while (got < 0 && errno == EINTR);
    if (got < 0) {
        return std::unexpected(Error{ErrorCode::io_error, "cannot read archive"});
    }
    return static_cast<std::size_t>(got);
#endif
}

Z7_COM7F_IMF(FileInStream::Read(void *data, UInt32 size, UInt32 *processedSize)) {
    if (processedSize != nullptr) {
        *processedSize = 0;
    }
    try {
        const auto got =
            read_at(position_, std::span{static_cast<std::byte *>(data), std::size_t{size}});
        if (!got) {
            return E_FAIL;
        }
        position_ += *got;
        if (progress_ != nullptr) {
            progress_->add(*got);
        }
        if (processedSize != nullptr) {
            *processedSize = static_cast<UInt32>(*got);
        }
        return S_OK;
    } catch (...) {
        return E_FAIL;
    }
}

Z7_COM7F_IMF(FileInStream::Seek(Int64 offset, UInt32 seekOrigin, UInt64 *newPosition)) {
    std::int64_t base = 0;
    switch (seekOrigin) {
    case STREAM_SEEK_SET:
        base = 0;
        break;
    case STREAM_SEEK_CUR:
        base = static_cast<std::int64_t>(position_);
        break;
    case STREAM_SEEK_END:
        base = static_cast<std::int64_t>(size_);
        break;
    default:
        return STG_E_INVALIDFUNCTION;
    }
    // Positions stay far below 2^63 (file sizes), so only offset can overflow the sum.
    if ((offset > 0 && base > std::numeric_limits<std::int64_t>::max() - offset) ||
        base + offset < 0) {
        return HRESULT_WIN32_ERROR_NEGATIVE_SEEK;
    }
    position_ = static_cast<std::uint64_t>(base + offset);
    if (newPosition != nullptr) {
        *newPosition = position_;
    }
    return S_OK;
}

Z7_COM7F_IMF(FileInStream::GetSize(UInt64 *size)) {
    *size = size_;
    return S_OK;
}

// ---- PeekInStream ----

HRESULT PeekInStream::fill(std::size_t size) {
    try {
        head_.resize(size);
    } catch (const std::bad_alloc &) {
        return E_OUTOFMEMORY;
    }
    std::size_t have = 0;
    while (have < size) {
        UInt32 got = 0;
        const auto chunk = static_cast<UInt32>(std::min<std::size_t>(size - have, 1U << 20));
        const auto r = source_->Read(head_.data() + have, chunk, &got);
        if (r != S_OK) {
            head_.resize(have);
            return r;
        }
        if (got == 0) {
            break;
        }
        have += got;
    }
    head_.resize(have);
    return S_OK;
}

Z7_COM7F_IMF(PeekInStream::Read(void *data, UInt32 size, UInt32 *processedSize)) {
    if (processedSize != nullptr) {
        *processedSize = 0;
    }
    if (served_ < head_.size()) {
        const auto n = static_cast<UInt32>(std::min<std::size_t>(size, head_.size() - served_));
        std::memcpy(data, head_.data() + served_, n);
        served_ += n;
        if (processedSize != nullptr) {
            *processedSize = n;
        }
        return S_OK;
    }
    return source_->Read(data, size, processedSize);
}

// ---- registry ----

std::expected<CMyComPtr<IInArchive>, Error> create_handler(ForeignFormat format) {
    const auto r = lookup(format);
    if (!r.found) {
        return std::unexpected(
            Error{ErrorCode::not_implemented,
                  "7-Zip handler missing: " + std::string{foreign_format_name(format)}});
    }
    CMyComPtr<IInArchive> archive;
    const auto hr = CreateArchiver(&r.clsid, &IID_IInArchive, reinterpret_cast<void **>(&archive));
    if (hr != S_OK || !archive) {
        return std::unexpected(hresult_error(hr == S_OK ? E_FAIL : hr, "create archive handler"));
    }
    return archive;
}

std::optional<ForeignFormat> sniff(std::span<const std::byte> head,
                                   std::span<const ForeignFormat> allowed) {
    for (const auto format : all_formats) {
        if (std::ranges::find(allowed, format) == allowed.end()) {
            continue;
        }
        const auto r = lookup(format);
        if (!r.found) {
            continue;
        }
        if (r.is_arc != nullptr) {
            if (r.is_arc(reinterpret_cast<const Byte *>(head.data()), head.size()) ==
                k_IsArc_Res_YES) {
                return format;
            }
            continue;
        }
        for (const auto &sig : r.signatures) {
            if (!sig.empty() && head.size() >= r.signature_offset + sig.size() &&
                std::memcmp(head.data() + r.signature_offset, sig.data(), sig.size()) == 0) {
                return format;
            }
        }
    }
    return std::nullopt;
}

HRESULT set_read_properties(IInArchive *archive, ForeignFormat format,
                            std::uint64_t decoder_memory) {
    const bool names = format == ForeignFormat::zip || format == ForeignFormat::tar;
    const bool memory = format == ForeignFormat::seven_zip || format == ForeignFormat::zip ||
                        format == ForeignFormat::xz;
    if (!names && !memory) {
        return S_OK;
    }
    CMyComPtr<ISetProperties> set;
    archive->QueryInterface(IID_ISetProperties, reinterpret_cast<void **>(&set));
    if (!set) {
        return E_NOINTERFACE;
    }
    const wchar_t *keys[2] = {};
    NWindows::NCOM::CPropVariant values[2];
    UInt32 count = 0;
    if (names) {
        keys[count] = L"cp";
        values[count++] = static_cast<UInt32>(CP_UTF8);
    }
    if (memory) {
        // A size string without a suffix is bytes (HandlerOut.cpp ParseSizeString).
        keys[count] = L"memuse";
        values[count++] = std::to_wstring(decoder_memory).c_str();
    }
    return set->SetProperties(keys, values, count);
}

// ---- properties ----

std::optional<std::wstring> string_property(IInArchive *archive, UInt32 index, PROPID id) {
    NWindows::NCOM::CPropVariant p;
    if (archive->GetProperty(index, id, &p) != S_OK || p.vt != VT_BSTR || p.bstrVal == nullptr) {
        return std::nullopt;
    }
    return std::wstring{p.bstrVal, ::SysStringLen(p.bstrVal)};
}

namespace {
std::optional<std::uint64_t> to_uint(const PROPVARIANT &p) {
    switch (p.vt) {
    case VT_UI1:
        return p.bVal;
    case VT_UI2:
        return p.uiVal;
    case VT_UI4:
        return p.ulVal;
    case VT_UI8:
        return p.uhVal.QuadPart;
    default:
        return std::nullopt;
    }
}
} // namespace

std::optional<std::uint64_t> uint_property(IInArchive *archive, UInt32 index, PROPID id) {
    NWindows::NCOM::CPropVariant p;
    if (archive->GetProperty(index, id, &p) != S_OK) {
        return std::nullopt;
    }
    return to_uint(p);
}

std::optional<std::uint64_t> archive_uint_property(IInArchive *archive, PROPID id) {
    NWindows::NCOM::CPropVariant p;
    if (archive->GetArchiveProperty(id, &p) != S_OK) {
        return std::nullopt;
    }
    return to_uint(p);
}

std::optional<bool> bool_property(IInArchive *archive, UInt32 index, PROPID id) {
    NWindows::NCOM::CPropVariant p;
    if (archive->GetProperty(index, id, &p) != S_OK || p.vt != VT_BOOL) {
        return std::nullopt;
    }
    return p.boolVal != VARIANT_FALSE;
}

std::optional<std::int64_t> time_property(IInArchive *archive, UInt32 index, PROPID id) {
    NWindows::NCOM::CPropVariant p;
    if (archive->GetProperty(index, id, &p) != S_OK || p.vt != VT_FILETIME) {
        return std::nullopt;
    }
    // FILETIME: 100 ns ticks since 1601-01-01 UTC.
    constexpr std::int64_t unix_epoch = 116'444'736'000'000'000;
    const auto ticks =
        (static_cast<std::uint64_t>(p.filetime.dwHighDateTime) << 32) | p.filetime.dwLowDateTime;
    // Nanoseconds since 1970 must fit in int64_t both ways (about 1677..2262); a time outside that
    // is treated as absent (a fuzzer found an AES zip whose NTFS extra field says 1601).
    constexpr auto max_ticks =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max() / 100 + unix_epoch);
    constexpr auto min_ticks =
        static_cast<std::uint64_t>(unix_epoch - std::numeric_limits<std::int64_t>::max() / 100);
    if (ticks > max_ticks || ticks < min_ticks) {
        return std::nullopt;
    }
    return (static_cast<std::int64_t>(ticks) - unix_epoch) * 100;
}

// ---- text ----

std::optional<std::string> to_utf8(std::wstring_view text, bool strict) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        auto c = static_cast<char32_t>(static_cast<std::make_unsigned_t<wchar_t>>(text[i]));
        if constexpr (sizeof(wchar_t) == 2) {
            if (c >= 0xD800 && c < 0xDC00 && i + 1 < text.size()) {
                const auto low = static_cast<char32_t>(text[i + 1]);
                if (low >= 0xDC00 && low < 0xE000) {
                    c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                    ++i;
                }
            }
        }
        if ((c >= 0xD800 && c < 0xE000) || c > 0x10FFFF) {
            if (strict) {
                return std::nullopt;
            }
            c = 0xFFFD;
        }
        append_utf8(out, c);
    }
    return out;
}

std::wstring to_wide(std::string_view utf8) {
    std::wstring out;
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto b = static_cast<unsigned char>(utf8[i]);
        char32_t c = 0xFFFD;
        std::size_t n = 1;
        if (b < 0x80) {
            c = b;
        } else if (b >= 0xC2 && b < 0xF5) {
            n = b < 0xE0 ? 2 : (b < 0xF0 ? 3 : 4);
            if (i + n <= utf8.size()) {
                c = b & (0x7F >> n);
                bool ok = true;
                for (std::size_t k = 1; k < n; ++k) {
                    const auto t = static_cast<unsigned char>(utf8[i + k]);
                    ok = ok && (t & 0xC0) == 0x80;
                    c = (c << 6) | (t & 0x3F);
                }
                const char32_t minimum[] = {0, 0, 0x80, 0x800, 0x10000};
                if (!ok || c < minimum[n] || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) {
                    c = 0xFFFD;
                    n = 1;
                }
            } else {
                n = 1;
            }
        }
        i += n;
        if constexpr (sizeof(wchar_t) == 2) {
            if (c >= 0x10000) {
                c -= 0x10000;
                out += static_cast<wchar_t>(0xD800 + (c >> 10));
                out += static_cast<wchar_t>(0xDC00 + (c & 0x3FF));
                continue;
            }
        }
        out += static_cast<wchar_t>(c);
    }
    return out;
}

// ---- entries ----

ForeignEntry read_entry(IInArchive *archive, UInt32 index) {
    ForeignEntry e;
    auto name = string_property(archive, index, kpidPath).value_or(std::wstring{});
    for (auto &c : name) {
        // 7-Zip gives '\' as the Windows separator, and on Windows may turn a '\' inside a name
        // into U+F05C (the WSL scheme). Both count as separators here, on every platform.
        if (c == L'\\' || c == static_cast<wchar_t>(0xF05C)) {
            c = L'/';
        }
    }
    e.path = to_utf8(name, false).value_or(std::string{});
    e.size = uint_property(archive, index, kpidSize);
    e.modified = time_property(archive, index, kpidMTime);
    e.encrypted = bool_property(archive, index, kpidEncrypted).value_or(false);

    const auto non_empty = [&](PROPID id) {
        const auto s = string_property(archive, index, id);
        return s && !s->empty();
    };
    auto mode = uint_property(archive, index, kpidPosixAttrib);
    const auto attrib = uint_property(archive, index, kpidAttrib);
    constexpr std::uint64_t unix_extension = 0x8000; // FILE_ATTRIBUTE_UNIX_EXTENSION
    constexpr std::uint64_t reparse_point = 0x400;   // FILE_ATTRIBUTE_REPARSE_POINT
    if (!mode && attrib && (*attrib & unix_extension) != 0) {
        mode = (*attrib >> 16) & 0xFFFF;
    }
    if (mode && *mode <= 0xFFFF'FFFF) {
        e.posix_mode = static_cast<std::uint32_t>(*mode);
    }
    const auto type = mode ? (*mode & 0170000) : 0;
    if (bool_property(archive, index, kpidIsAnti).value_or(false)) {
        e.kind = ForeignEntryKind::anti;
    } else if (bool_property(archive, index, kpidIsAltStream).value_or(false)) {
        e.kind = ForeignEntryKind::alternate_stream;
    } else if (non_empty(kpidHardLink)) {
        e.kind = ForeignEntryKind::hardlink;
    } else if (non_empty(kpidSymLink) || type == 0120000) {
        e.kind = ForeignEntryKind::symlink;
    } else if (bool_property(archive, index, kpidIsDir).value_or(false) || type == 0040000) {
        e.kind = ForeignEntryKind::directory;
    } else if ((type != 0 && type != 0100000) || (attrib && (*attrib & reparse_point) != 0)) {
        e.kind = ForeignEntryKind::special;
    } else {
        e.kind = ForeignEntryKind::file;
    }
    return e;
}

Error hresult_error(HRESULT result, std::string_view what) {
    const auto code = [&] {
        switch (result) {
        case E_OUTOFMEMORY:
            return ErrorCode::resource_limit;
        case E_ABORT:
            return ErrorCode::cancelled;
        case E_NOTIMPL:
            return ErrorCode::unsupported_feature;
        case S_FALSE:
            return ErrorCode::malformed_archive;
        default:
            return ErrorCode::io_error;
        }
    }();
    char hex[16];
    std::snprintf(hex, sizeof(hex), "0x%08X", static_cast<unsigned>(result));
    return Error{code, std::string{what} + " failed (" + hex + ")"};
}
} // namespace seedarc::experimental::foreign
