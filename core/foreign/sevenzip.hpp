// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The glue between SeedArc and the 7-Zip subset (ADR-0023): streams over SeedArc's own file
// reading, the handler registry, and property conversions. Only core/foreign/*.cpp include this
// (they are built with 7-Zip's UNICODE definitions on Windows, see core/CMakeLists.txt).
#include "seedarc/error.hpp"
#include "seedarc/foreign_archive.hpp"
#include "solid/progress.hpp"

#include "Common/Common.h"

#include "7zip/Archive/IArchive.h"
#include "7zip/IStream.h"
#include "Common/MyCom.h"
#include "Common/MyWindows.h"
#include "Windows/PropVariant.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace seedarc::experimental::foreign {
// One COM reference held through interface I, plus the object's own type C for its non-COM
// members. (7-Zip's macros make AddRef / Release private in C, so CMyComPtr<C> cannot be used,
// and its CMyComPtr2 cannot be moved.) A new C starts with no references; this takes the first.
template <class I, class C> class ComRef {
  public:
    ComRef() = default;
    explicit ComRef(C *object) : ref_(object), object_(object) {}
    C *operator->() const noexcept { return object_; }
    C &operator*() const noexcept { return *object_; }
    [[nodiscard]] C *spec() const noexcept { return object_; }
    [[nodiscard]] I *get() const noexcept { return ref_; }
    // Drops the reference (C may be gone afterwards).
    void reset() noexcept {
        object_ = nullptr;
        ref_.Release();
    }

  private:
    CMyComPtr<I> ref_;
    C *object_ = nullptr;
};

class FileInStream;
using FileRef = ComRef<IInStream, FileInStream>;

// Read-only seekable stream over a file opened by path.
class FileInStream final : public IInStream, public IStreamGetSize, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_2(IInStream, IStreamGetSize)
    Z7_IFACE_COM7_IMP(ISequentialInStream)
    Z7_IFACE_COM7_IMP(IInStream)
    Z7_IFACE_COM7_IMP(IStreamGetSize)

  public:
    [[nodiscard]] static std::expected<FileRef, Error> open(const std::filesystem::path &path);

    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    // From now on the stream is the file from byte `start` on (an archive with data in front of it,
    // embedded.hpp): offsets, the size and reads all count from there. `start` <= size().
    void start_at(std::uint64_t start) noexcept {
        base_ += start;
        size_ -= start;
        position_ = 0;
    }
    // Reads up to `out.size()` bytes from `offset` without moving the stream position.
    [[nodiscard]] std::expected<std::size_t, Error> read_at(std::uint64_t offset,
                                                            std::span<std::byte> out);
    // Adds the bytes each Read returns to progress (nullptr: stops); read_at is not counted.
    void report_reads(solid::ProgressReporter *progress) noexcept { progress_ = progress; }

  private:
    FileInStream() = default;
    ~FileInStream();
    solid::ProgressReporter *progress_ = nullptr;
#ifdef _WIN32
    std::ifstream file_;
#else
    int fd_ = -1;
#endif
    std::uint64_t base_ = 0; // the file offset of the stream's first byte
    std::uint64_t size_ = 0;
    std::uint64_t position_ = 0;
};

// Serves `head` first, then the rest of `source`: lets a decompressed stream be inspected before
// a handler opens it.
class PeekInStream final : public ISequentialInStream, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_1(ISequentialInStream)
    Z7_IFACE_COM7_IMP(ISequentialInStream)

  public:
    explicit PeekInStream(ISequentialInStream *source) : source_(source) {}
    // Fills the head with up to `size` bytes (fewer at the end of the stream).
    HRESULT fill(std::size_t size);
    [[nodiscard]] std::span<const std::byte> head() const noexcept { return head_; }

  private:
    ~PeekInStream() = default;
    CMyComPtr<ISequentialInStream> source_;
    std::vector<std::byte> head_;
    std::size_t served_ = 0;
};

// A handler of one of the ForeignFormat formats, or nullptr.
[[nodiscard]] std::expected<CMyComPtr<IInArchive>, Error> create_handler(ForeignFormat format);

// The first format, in a fixed order, whose signature check accepts `head`; `allowed` limits the
// candidates.
[[nodiscard]] std::optional<ForeignFormat> sniff(std::span<const std::byte> head,
                                                 std::span<const ForeignFormat> allowed);

// The reading properties, in one call (a handler resets them on each): zip and tar decode names
// as UTF-8 on every platform (ADR-0023 D5), so that the same archive gives the same names
// everywhere; 7z, zip and xz plan their multithreaded decoding within `decoder_memory` bytes
// (ForeignLimits::max_decoder_memory_bytes).
[[nodiscard]] HRESULT set_read_properties(IInArchive *archive, ForeignFormat format,
                                          std::uint64_t decoder_memory);

// Properties, read leniently: absent or of an unexpected type gives nullopt.
[[nodiscard]] std::optional<std::wstring> string_property(IInArchive *archive, UInt32 index,
                                                          PROPID id);
[[nodiscard]] std::optional<std::uint64_t> uint_property(IInArchive *archive, UInt32 index,
                                                         PROPID id);
[[nodiscard]] std::optional<bool> bool_property(IInArchive *archive, UInt32 index, PROPID id);
// Nanoseconds since 1970-01-01 UTC.
[[nodiscard]] std::optional<std::int64_t> time_property(IInArchive *archive, UInt32 index,
                                                        PROPID id);
[[nodiscard]] std::optional<std::uint64_t> archive_uint_property(IInArchive *archive, PROPID id);

// UTF-16 (Windows) or UTF-32 (elsewhere) to UTF-8. strict: nullopt on lone surrogates and code
// points above U+10FFFF; otherwise those become U+FFFD.
[[nodiscard]] std::optional<std::string> to_utf8(std::wstring_view text, bool strict);
[[nodiscard]] std::wstring to_wide(std::string_view utf8);

// The entry `index` as the archive describes it.
[[nodiscard]] ForeignEntry read_entry(IInArchive *archive, UInt32 index);

// A failed HRESULT in words.
[[nodiscard]] Error hresult_error(HRESULT result, std::string_view what);
} // namespace seedarc::experimental::foreign
