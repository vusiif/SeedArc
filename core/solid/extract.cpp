// SPDX-License-Identifier: GPL-3.0-or-later
// extract_archive (port plan P3; selections and consolidate_archive P7): a solid archive, or part
// of it, into a new directory through safe output.
//
// Frames hold files grouped by recipe, not in path order, so the tree is planned from the index
// first: every directory is created up front, then each file is written below its directory as
// its frame is decoded (the handles of the current directory chain stay open and are reopened by
// recorded identity when the chain changes). Before publication the staged tree is checked again
// as a whole; on failure everything this run created is removed by identity, newest first.
#include "filesystem/safe_output_internal.hpp"
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/decode.hpp"
#include "solid/inspect.hpp"
#include "solid/pack.hpp"
#include "solid/progress.hpp"
#include "solid/worker_errors.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace seedarc::experimental {
namespace solid {
std::expected<Pick, Error> pick(const Index &index, std::span<const std::string> paths) {
    Pick p;
    try {
        const bool all = paths.empty();
        p.files.assign(index.entries.size(), all ? 1 : 0);
        p.directories.assign(index.directories.size(), all ? 1 : 0);
        p.frames.assign(index.frames.size(), 0);
        for (const auto &given : paths) {
            std::string_view want = given;
            while (want.ends_with('/')) {
                want.remove_suffix(1);
            }
            if (want.empty()) {
                return std::unexpected(Error{ErrorCode::invalid_argument,
                                             "an empty path selects nothing: '" + given + "'"});
            }
            // `want` itself, or anything below it as a directory.
            const auto covers = [want](std::string_view path) {
                return path.starts_with(want) &&
                       (path.size() == want.size() || path[want.size()] == '/');
            };
            bool found = false;
            for (std::size_t i = 0; i < index.entries.size(); ++i) {
                if (covers(index.entries[i].path)) {
                    p.files[i] = 1;
                    found = true;
                }
            }
            for (std::size_t i = 0; i < index.directories.size(); ++i) {
                if (covers(index.directories[i])) {
                    p.directories[i] = 1;
                    found = true;
                }
            }
            if (!found) {
                return std::unexpected(
                    Error{ErrorCode::invalid_argument, "not in the archive: " + given});
            }
        }
        for (std::size_t i = 0; i < index.entries.size(); ++i) {
            if (p.files[i] != 0) {
                const auto &e = index.entries[i];
                std::fill_n(p.frames.begin() + e.frame, e.frames, char{1}); // ranges checked
            }
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory selecting files"});
    }
    return p;
}
} // namespace solid

namespace {
constexpr auto root = static_cast<std::size_t>(-1);
// The most threads extraction writes or checks files with (DES-003).
constexpr std::size_t max_write_jobs = 16;

Error cancelled() { return {ErrorCode::cancelled, "extraction cancelled"}; }

struct Node {
    std::string name;
    std::size_t parent = root;
    bool directory = false;
    bool made = false; // created by this run (and so to be removed on failure)
    ObjectId id;
    std::uint64_t size = 0; // files
    std::uint32_t crc = 0;  // files
};

// What one writing thread keeps: its chain of open directory handles (top down) and its split
// files between pieces (entry -> session).
// Move-only, so that containers of lanes never try to copy the sessions.
struct Lane {
    Lane() = default;
    Lane(Lane &&) = default;
    Lane &operator=(Lane &&) = default;
    Lane(const Lane &) = delete;
    Lane &operator=(const Lane &) = delete;
    ~Lane() = default;

    std::vector<std::pair<std::size_t, SafeOutputDirectory>> chain;
    std::map<std::size_t, SafeOutputFile> writing;
};

class Staging {
  public:
    // `nested`: the tree goes below one directory `nested_name` inside the staging directory
    // (consolidate packs it from there, while this object still holds the staging directory).
    Staging(SafeOutputDirectory staging, std::stop_token stop, bool nested = false)
        : staging_(std::move(staging)), stop_(std::move(stop)), nested_(nested) {}

    static constexpr std::string_view nested_name = "tree";

    // Nodes for every picked file, every picked recorded empty directory and every directory above
    // one; children in first-seen order. `files` and `directories` have one flag per entry and per
    // recorded empty directory.
    std::expected<void, Error> plan(const solid::Index &index, std::span<const char> files,
                                    std::span<const char> directories) {
        try {
            if (nested_) {
                Node n;
                n.name = nested_name;
                n.directory = true;
                nodes_.push_back(std::move(n));
                children_.emplace_back();
                top_.push_back(0);
                base_ = 0;
            }
            std::map<std::string, std::size_t, std::less<>> seen; // path -> node
            // Adds the nodes of `path`; its last component is a file unless `directory`.
            const auto add = [&](const std::string &path, bool directory,
                                 const solid::Entry *file) -> std::expected<std::size_t, Error> {
                std::size_t parent = base_;
                std::size_t start = 0;
                for (;;) {
                    const auto slash = path.find('/', start);
                    const auto last = slash == std::string::npos;
                    const auto prefix =
                        std::string_view{path}.substr(0, last ? path.size() : slash);
                    const auto it = seen.find(prefix);
                    if (it != seen.end()) {
                        // parse_index's manifest check already refuses these; never rely on it.
                        if (last || !nodes_[it->second].directory) {
                            return std::unexpected(solid::malformed(
                                "archive path is both a file and a directory, or repeated: " +
                                path));
                        }
                        parent = it->second;
                    } else {
                        Node n;
                        n.name = path.substr(start, prefix.size() - start);
                        n.parent = parent;
                        n.directory = !last || directory;
                        if (last && file != nullptr) {
                            n.size = file->size;
                            n.crc = file->crc;
                        }
                        nodes_.push_back(std::move(n));
                        children_.emplace_back();
                        const auto k = nodes_.size() - 1;
                        (parent == root ? top_ : children_[parent]).push_back(k);
                        seen.emplace(std::string{prefix}, k);
                        parent = k;
                    }
                    if (last) {
                        return parent;
                    }
                    start = slash + 1;
                }
            };
            file_node_.reserve(index.entries.size());
            for (std::size_t i = 0; i < index.entries.size(); ++i) {
                if (files[i] == 0) {
                    file_node_.push_back(root);
                    continue;
                }
                auto k = add(index.entries[i].path, false, &index.entries[i]);
                if (!k) {
                    return std::unexpected(k.error());
                }
                file_node_.push_back(*k);
                ++picked_;
            }
            for (std::size_t i = 0; i < index.directories.size(); ++i) {
                if (directories[i] == 0) {
                    continue;
                }
                if (auto k = add(index.directories[i], true, nullptr); !k) {
                    return std::unexpected(k.error());
                }
            }
        } catch (const std::bad_alloc &) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "out of memory planning the tree"});
        }
        return {};
    }

    // Depth-first pre-order: parents before children, each subtree contiguous.
    std::vector<std::size_t> preorder() const {
        std::vector<std::size_t> order;
        order.reserve(nodes_.size());
        std::vector<std::size_t> todo(top_.rbegin(), top_.rend());
        while (!todo.empty()) {
            const auto k = todo.back();
            todo.pop_back();
            order.push_back(k);
            todo.insert(todo.end(), children_[k].rbegin(), children_[k].rend());
        }
        return order;
    }

    std::expected<std::uint64_t, Error> make_directories() {
        std::uint64_t made = 0;
        for (const auto k : preorder()) {
            if (stop_.stop_requested()) {
                return std::unexpected(cancelled());
            }
            if (!nodes_[k].directory) {
                continue;
            }
            auto parent = open(nodes_[k].parent, main_);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            auto child = parent->get().create_child(nodes_[k].name);
            if (!child) {
                return std::unexpected(child.error());
            }
            const auto id = child->identity();
            if (!id) {
                (void)child->discard_empty(); // not recorded yet, so remove it here
                return std::unexpected(id.error());
            }
            nodes_[k].id = *id;
            nodes_[k].made = true;
            ++made;
            main_.chain.emplace_back(k, std::move(*child)); // its children come next in pre-order
        }
        // The chain holds the new directories by their creating handles, which have DELETE access;
        // on Windows another lane could not open those directories while they stay open (the
        // pinned directories never share deletion). Every lane, this one too, opens its own.
        main_.chain.clear();
        return made;
    }

    // One piece of file `entry`; a split file's session stays open from its first piece to its
    // last (decode checks the file's CRC32C before handing over the last piece). The commit sets
    // the recorded modification time after the last write.
    //
    // Several lanes may write at once (DES-003 P2), each on its own thread with its own files:
    // a lane touches only its own chain and sessions and the nodes of its own files; the shared
    // nodes are only read.
    std::expected<void, Error> write(const solid::Entry &e, std::size_t entry,
                                     std::span<const std::byte> bytes, const solid::Piece &piece,
                                     Lane &lane) {
        if (file_node_[entry] == root) {
            return std::unexpected(Error{ErrorCode::integrity_error, "unpicked file written"});
        }
        auto &n = nodes_[file_node_[entry]];
        auto &writing = lane.writing;
        auto open_file = writing.find(entry);
        if (piece.offset == 0) {
            if (open_file != writing.end()) {
                return std::unexpected(Error{ErrorCode::integrity_error, "file written twice"});
            }
            auto parent = open(n.parent, lane);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            auto file = parent->get().begin_file(n.name);
            if (!file) {
                return std::unexpected(file.error());
            }
            open_file = writing.emplace(entry, std::move(*file)).first;
        } else if (open_file == writing.end() ||
                   open_file->second.bytes_written() != piece.offset) {
            return std::unexpected(Error{ErrorCode::integrity_error, "file pieces out of order"});
        }
        auto &file = open_file->second;
        if (auto r = file.append(bytes); !r) {
            writing.erase(open_file); // the session removes its own temporary
            return r;
        }
        if (!piece.last) {
            return {};
        }
        const auto id = file.identity();
        auto r = file.set_modified_time(e.modified);
        if (r) {
            r = file.commit(e.size, stop_);
        }
        writing.erase(open_file);
        if (!r) {
            return r; // the session removed its own temporary
        }
        n.id = id;
        n.made = true;
        return {};
    }

    // Every staged directory holds exactly the planned names; every file keeps its identity, one
    // link, its size and its CRC32C. With jobs > 1 (DES-003 P3) the directories are checked first,
    // on this thread in pre-order, then the files on `jobs` threads; the error reported is that of
    // the earliest directory in pre-order, else of the earliest file.
    // `contents` false: everything but the re-read of the files' bytes (ExtractOptions).
    std::expected<void, Error>
    check(std::size_t jobs = 1, solid::ProgressReporter *progress = nullptr, bool contents = true) {
        progress_ = progress;
        contents_ = contents;
        main_.chain.clear();
        if (!main_.writing.empty()) {
            return std::unexpected(
                Error{ErrorCode::integrity_error, "solid archive: a split file ended early"});
        }
        const auto names = [this](const std::vector<std::size_t> &kids) {
            std::vector<std::string> out;
            out.reserve(kids.size());
            for (const auto k : kids) {
                out.push_back(nodes_[k].name);
            }
            return out;
        };
        if (auto r = staging_.require_exact_children(names(top_)); !r) {
            return r;
        }
        const bool parallel = jobs > 1;
        std::vector<std::size_t> files; // parallel: checked after the directories
        for (const auto k : preorder()) {
            if (stop_.stop_requested()) {
                return std::unexpected(cancelled());
            }
            const auto &n = nodes_[k];
            if (!n.directory && parallel) {
                try {
                    files.push_back(k);
                } catch (const std::bad_alloc &) {
                    return std::unexpected(
                        Error{ErrorCode::resource_limit, "out of memory checking files"});
                }
                continue;
            }
            auto parent = open(n.parent, main_);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            if (!n.directory) {
                if (auto r = verify_file(k, main_); !r) {
                    return r;
                }
                continue;
            }
            auto child = parent->get().open_owned_child(n.name, n.id);
            if (!child) {
                return std::unexpected(child.error());
            }
            if (auto r = child->require_exact_children(names(children_[k])); !r) {
                return r;
            }
            main_.chain.emplace_back(k, std::move(*child));
        }
        main_.chain.clear();
        if (parallel) {
            if (auto r = check_files(files, jobs); !r) {
                return r;
            }
        }
        if (stop_.stop_requested()) {
            return std::unexpected(cancelled());
        }
        return {};
    }

    // check(), then the rename to the final name.
    std::expected<void, Error> publish(std::size_t jobs = 1,
                                       solid::ProgressReporter *progress = nullptr,
                                       bool contents = true) {
        if (auto r = check(jobs, progress, contents); !r) {
            return r;
        }
        return staging_.commit_staged();
    }

    // The staging directory's own name while it is not published.
    std::optional<std::string> staging_name() const { return staging_.staging_name(); }

    bool picked(std::size_t entry) const noexcept { return file_node_[entry] != root; }

    // Removes what this run created, children before parents, each only by its recorded
    // identity; then the staging directory. Returns a description of anything left behind.
    // Every other lane must be gone (its writing thread joined) before this runs.
    std::string rollback() {
        main_.writing.clear(); // unfinished sessions remove their own temporaries
        main_.chain.clear();
        std::size_t failures = 0;
        std::string first;
        const auto note = [&](const Error &e) {
            if (failures++ == 0) {
                first = e.message;
            }
        };
        const auto order = preorder();
        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            const auto &n = nodes_[*it];
            if (!n.made) {
                continue;
            }
            auto parent = open(n.parent, main_);
            if (!parent) {
                note(parent.error());
                continue;
            }
            if (auto r = parent->get().remove_owned_child(n.name, n.id, n.directory); !r) {
                note(r.error());
            }
        }
        main_.chain.clear();
        if (auto r = staging_.discard_empty(); !r) {
            note(r.error());
        }
        if (failures == 0) {
            return {};
        }
        return "cleanup incomplete (" + std::to_string(failures) + " objects, first: " + first +
               "); a .seedarc-*.tmp directory may remain next to the target";
    }

    std::size_t entries() const noexcept { return picked_; }

    // The calling thread's lane.
    Lane &main_lane() noexcept { return main_; }

  private:
    // File node `k` re-read below its parent through `lane`.
    std::expected<void, Error> verify_file(std::size_t k, Lane &lane) {
        const auto &n = nodes_[k];
        auto parent = open(n.parent, lane);
        if (!parent) {
            return std::unexpected(parent.error());
        }
        auto r = parent->get().verify_owned_file(
            n.name, n.id, n.size, contents_ ? std::optional{n.crc} : std::nullopt, stop_);
        if (r && progress_ != nullptr) {
            progress_->add(n.size);
        }
        return r;
    }

    // DES-003 P3: `files` (in pre-order) re-read by `jobs` threads, the calling one included, each
    // with its own lane, taking runs of consecutive files: the files of one directory mostly sit
    // together, so a lane keeps reusing its chain. A failure at position i stops the runs after
    // it, while everything before i is still checked: the error kept is the earliest one.
    std::expected<void, Error> check_files(const std::vector<std::size_t> &files,
                                           std::size_t jobs) {
        // Files are taken in runs: up to 64 at a time, fewer for a small tree so that every thread
        // gets some (review 2026-12-14 C5: with a fixed 64, trees of up to 64 files were checked
        // by one thread, and the tests never ran the others).
        const auto run =
            std::clamp<std::size_t>(files.size() / (std::max<std::size_t>(jobs, 1) * 4), 1, 64);
        const auto *faults = internal::active_write_faults();
        std::atomic<std::size_t> next{0};
        std::atomic<std::size_t> failed{files.size()};
        std::mutex mutex;
        Error error;
        const auto work = [&] {
            std::optional<internal::ScopedWriteFaults> scoped;
            if (faults != nullptr) {
                scoped.emplace(*faults); // test faults are per thread: take the caller's
            }
            Lane lane;
            for (;;) {
                const auto start = next.fetch_add(run);
                if (start >= files.size()) {
                    return;
                }
                const auto end = std::min(files.size() - start, run) + start;
                for (auto i = start; i < end && i < failed.load(); ++i) {
                    auto r = stop_.stop_requested()
                                 ? std::expected<void, Error>{std::unexpected(cancelled())}
                                 : solid::catching("checking a file",
                                                   [&] { return verify_file(files[i], lane); });
                    if (!r) {
                        const std::lock_guard lock(mutex);
                        if (i < failed.load()) {
                            failed.store(i);
                            error = r.error();
                        }
                        break;
                    }
                }
            }
        };
        {
            std::vector<std::jthread> pool;
            try {
                jobs = std::min(jobs, max_write_jobs);
                pool.reserve(jobs - 1);
                for (std::size_t t = 1; t < jobs; ++t) {
                    pool.emplace_back(work);
                }
            } catch (const std::system_error &) { // fewer threads: the work still gets done
            } catch (const std::bad_alloc &) {
            }
            work();
        } // joins
        if (failed.load() < files.size()) {
            return std::unexpected(std::move(error));
        }
        return {};
    }

    // The open handle of directory `k` (root: the staging directory). Keeps the lane's chain of
    // open handles from the top down to it, reusing the common part of its previous chain.
    // const: the checking and writing threads call it at once; only `lane` (theirs) changes.
    std::expected<std::reference_wrapper<const SafeOutputDirectory>, Error> open(std::size_t k,
                                                                                 Lane &lane) const {
        auto &chain = lane.chain;
        if (k == root) {
            chain.clear();
            return std::cref(staging_);
        }
        std::vector<std::size_t> path;
        for (auto p = k; p != root; p = nodes_[p].parent) {
            path.push_back(p);
        }
        std::ranges::reverse(path);
        std::size_t keep = 0;
        while (keep < chain.size() && keep < path.size() && chain[keep].first == path[keep]) {
            ++keep;
        }
        chain.erase(chain.begin() + static_cast<std::ptrdiff_t>(keep), chain.end());
        for (auto i = keep; i < path.size(); ++i) {
            const auto &above = i == 0 ? staging_ : chain.back().second;
            auto child = above.open_owned_child(nodes_[path[i]].name, nodes_[path[i]].id);
            if (!child) {
                return std::unexpected(child.error());
            }
            chain.emplace_back(path[i], std::move(*child));
        }
        return std::cref(chain.back().second);
    }

    SafeOutputDirectory staging_;
    std::stop_token stop_;
    std::vector<Node> nodes_;
    std::vector<std::vector<std::size_t>> children_;
    std::vector<std::size_t> top_;       // children of the staging directory
    std::vector<std::size_t> file_node_; // entry index -> node (root: not picked)
    std::size_t picked_ = 0;
    bool nested_ = false;
    std::size_t base_ = root; // the node the archive's top level goes below
    Lane main_;               // the calling thread's: directories, sequential writing, the checks
    solid::ProgressReporter *progress_ = nullptr; // during check(): each file's bytes once checked
    bool contents_ = true;                        // during check(): re-read the files' bytes
};

// DES-003 P2: the pieces of each frame written by `jobs` threads, one lane each. A file always
// goes to lane (entry mod jobs), so a split file's pieces reach one lane in order. The calling
// thread (inside visit_files' `each`) only queues pieces; each piece keeps its decoded frame alive
// until written, and at most `max_frames` frames are held by queued pieces at once.
//
// Errors: every piece has a sequence number in the order visit_files handed it over. After a
// failure at number s, pieces after s are dropped and pieces before s are still written, so the
// error kept (the lowest number) is the one a single thread would have met first.
class ParallelWrite {
  public:
    ParallelWrite(Staging &staging, std::size_t jobs, std::size_t max_frames, std::stop_token stop)
        : staging_(staging), max_frames_(std::max<std::size_t>(max_frames, 1)),
          stop_(std::move(stop)), faults_(internal::active_write_faults()) {
        jobs = std::clamp<std::size_t>(jobs, 1, max_write_jobs);
        try {
            lanes_.resize(jobs);
            queues_.resize(jobs);
            threads_.reserve(jobs);
            for (std::size_t i = 0; i < jobs; ++i) {
                threads_.emplace_back([this, i] { run(i); });
            }
        } catch (const std::system_error &) {
            started_ = false;
        } catch (const std::bad_alloc &) {
            started_ = false;
        }
    }
    ParallelWrite(const ParallelWrite &) = delete;
    ParallelWrite &operator=(const ParallelWrite &) = delete;
    ~ParallelWrite() { (void)finish(false); }

    [[nodiscard]] bool started() const noexcept { return started_; }

    // On the calling thread. Fails (with a stand-in error that finish() replaces) once a piece
    // has failed, so that visit_files stops handing over frames.
    std::expected<void, Error> push(const solid::Entry &e, std::size_t entry,
                                    std::span<const std::byte> bytes, const solid::Piece &piece) {
        if (failed_.load(std::memory_order_acquire) != none) {
            return std::unexpected(Error{ErrorCode::io_error, "a file could not be written"});
        }
        if (!piece.frame) {
            return std::unexpected(Error{ErrorCode::integrity_error, "piece without its frame"});
        }
        if (piece.frame.get() != frame_) {
            ticket_.reset(); // the previous frame: freed once its last piece is written
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock, stop_,
                               [&] { return held_ < max_frames_ || failed_ != none; })) {
                return std::unexpected(cancelled());
            }
            if (failed_ != none) {
                return std::unexpected(Error{ErrorCode::io_error, "a file could not be written"});
            }
            ++held_;
            lock.unlock();
            ticket_ = std::make_shared<Ticket>(*this, piece.frame);
            frame_ = piece.frame.get();
        }
        Task t{&e, entry, bytes, piece.offset, piece.last, ticket_, next_++};
        {
            const std::lock_guard lock(mutex_);
            queues_[entry % queues_.size()].push_back(std::move(t));
        }
        changed_.notify_all();
        return {};
    }

    // Joins the threads; then the error of the earliest piece that failed. A split file left
    // without its last piece is an error of its own only when `visited` (visit_files handed
    // everything over): otherwise the caller reports why the visit stopped (cancelled, a frame
    // that does not decode), as the single-threaded path does (ADR-0018).
    std::expected<void, Error> finish(bool visited) {
        ticket_.reset();
        frame_ = nullptr;
        {
            const std::lock_guard lock(mutex_);
            closed_ = true;
        }
        changed_.notify_all();
        threads_.clear(); // joins
        bool open = false;
        for (auto &lane : lanes_) {
            open = open || !lane.writing.empty();
            lane.writing.clear(); // the sessions remove their temporaries
        }
        if (failed_ != none) {
            return std::unexpected(error_);
        }
        if (open && visited) {
            return std::unexpected(
                Error{ErrorCode::integrity_error, "solid archive: a split file ended early"});
        }
        return {};
    }

  private:
    static constexpr auto none = std::numeric_limits<std::uint64_t>::max();

    // Keeps one decoded frame alive while pieces of it wait; counts it against max_frames.
    struct Ticket {
        Ticket(ParallelWrite &owner, std::shared_ptr<const std::vector<std::byte>> frame)
            : owner_(owner), frame_(std::move(frame)) {}
        Ticket(const Ticket &) = delete;
        Ticket &operator=(const Ticket &) = delete;
        ~Ticket() {
            {
                const std::lock_guard lock(owner_.mutex_);
                --owner_.held_;
            }
            owner_.changed_.notify_all();
        }

      private:
        ParallelWrite &owner_;
        std::shared_ptr<const std::vector<std::byte>> frame_;
    };

    struct Task {
        const solid::Entry *entry_record = nullptr;
        std::size_t entry = 0;
        std::span<const std::byte> bytes;
        std::uint64_t offset = 0;
        bool last = true;
        std::shared_ptr<Ticket> ticket; // released outside the lock (~Ticket takes it)
        std::uint64_t sequence = 0;
    };

    void fail(std::uint64_t sequence, Error e) {
        {
            const std::lock_guard lock(mutex_);
            if (sequence < failed_.load(std::memory_order_relaxed)) {
                failed_.store(sequence, std::memory_order_release);
                error_ = std::move(e);
            }
        }
        changed_.notify_all();
    }

    void run(std::size_t i) {
        // Test faults are installed per thread: the writers take the caller's.
        std::optional<internal::ScopedWriteFaults> faults;
        if (faults_ != nullptr) {
            faults.emplace(*faults_);
        }
        auto &lane = lanes_[i];
        for (;;) {
            Task t;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [&] { return closed_ || !queues_[i].empty(); });
                if (queues_[i].empty()) {
                    break; // closed and drained
                }
                t = std::move(queues_[i].front());
                queues_[i].pop_front();
            }
            if (t.sequence > failed_.load(std::memory_order_acquire)) {
                continue; // after the first failure: dropped
            }
            if (stop_.stop_requested()) {
                fail(t.sequence, cancelled());
                continue;
            }
            solid::Piece piece;
            piece.offset = t.offset;
            piece.last = t.last;
            if (auto r = solid::catching(
                    "writing a file",
                    [&] { return staging_.write(*t.entry_record, t.entry, t.bytes, piece, lane); });
                !r) {
                fail(t.sequence, r.error());
            }
        }
        lane.chain.clear();
    }

    Staging &staging_;
    std::size_t max_frames_;
    std::stop_token stop_;
    const internal::WriteFaults *faults_;
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::vector<std::deque<Task>> queues_;
    std::vector<Lane> lanes_;
    std::size_t held_ = 0;
    bool closed_ = false;
    std::atomic<std::uint64_t> failed_{none}; // sequence of the earliest failure
    Error error_;
    // Calling thread only.
    std::shared_ptr<Ticket> ticket_;
    const std::vector<std::byte> *frame_ = nullptr;
    std::uint64_t next_ = 0;
    bool started_ = true;
    // Last: joined first on destruction, while everything above still exists.
    std::vector<std::jthread> threads_;
};

std::string utf8(const std::filesystem::path &p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char *>(u.data()), u.size()};
}

// The staging directory for `target`, next to it.
std::expected<SafeOutputDirectory, Error> staging_for(const std::filesystem::path &target) {
    const auto parent = SafeOutputDirectory::open_existing(target.parent_path());
    if (!parent) {
        return std::unexpected(parent.error());
    }
    return parent->create_staging_child(utf8(target.filename()));
}

// Plans, creates and writes the picked part of `a` below the staging directory; checks and
// publishes nothing (Staging::check / publish do, once).
std::expected<void, Error> stage(Staging &staging, solid::ArchiveFile &a, const solid::Pick &p,
                                 const ExtractOptions &options, ExtractSummary &s,
                                 solid::ProgressReporter &progress, std::uint64_t output,
                                 std::stop_token stop) {
    if (auto r = staging.plan(a.index, p.files, p.directories); !r) {
        return r;
    }
    auto made = staging.make_directories();
    if (!made) {
        return std::unexpected(made.error());
    }
    s.directories = *made;
    s.frames = static_cast<std::uint64_t>(std::ranges::count(p.frames, char{1}));
    std::optional<ParallelWrite> writers;
    if (options.write_jobs > 1) {
        writers.emplace(staging, options.write_jobs, 2, stop);
        if (!writers->started()) {
            return std::unexpected(
                Error{ErrorCode::resource_limit, "cannot start writing threads"});
        }
    }
    const auto decode = solid::decode_options(options.decode_jobs, options.memory_budget);
    const auto *first = a.index.entries.data();
    progress.begin(ProgressPhase::decoding, output);
    auto visited = solid::visit_files(
        a,
        [&](const solid::Entry &e, std::span<const std::byte> bytes,
            const solid::Piece &piece) -> std::expected<void, Error> {
            if (stop.stop_requested()) {
                return std::unexpected(cancelled());
            }
            const auto entry = static_cast<std::size_t>(&e - first);
            if (!staging.picked(entry)) {
                return {}; // shares a frame with a picked file
            }
            // The writing step runs under solid::catching on every thread, so an exception from
            // it is the same error for one writer as for several.
            if (auto w = writers ? writers->push(e, entry, bytes, piece)
                                 : solid::catching("writing a file",
                                                   [&] {
                                                       return staging.write(e, entry, bytes, piece,
                                                                            staging.main_lane());
                                                   });
                !w) {
                return w;
            }
            s.bytes += bytes.size();
            s.files += piece.last ? 1 : 0;
            progress.add(bytes.size());
            return {};
        },
        stop, {}, p.frames, decode);
    // A write failure comes before any later decoding error: its piece was handed over first.
    if (writers) {
        auto written = writers->finish(visited.has_value());
        writers.reset();
        if (!written) {
            return written;
        }
    }
    if (!visited) {
        return visited;
    }
    if (s.files != staging.entries()) {
        return std::unexpected(
            Error{ErrorCode::integrity_error, "solid archive: not every file was in a frame"});
    }
    progress.end();
    return {};
}
std::expected<void, Error> with_cleanup(std::expected<void, Error> r, Staging &staging) {
    if (r) {
        return r;
    }
    auto error = r.error();
    if (const auto leftover = staging.rollback(); !leftover.empty()) {
        error.message += "; " + leftover;
    }
    return std::unexpected(std::move(error));
}
} // namespace

std::expected<ExtractSummary, Error> extract_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     std::stop_token stop) {
    return extract_archive(archive, new_directory, {}, std::move(stop));
}

std::expected<ExtractSummary, Error> extract_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     std::span<const std::string> paths,
                                                     std::stop_token stop) {
    return extract_archive(archive, new_directory, paths, ExtractOptions{}, std::move(stop));
}

std::expected<ExtractSummary, Error> extract_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     std::span<const std::string> paths,
                                                     const ExtractOptions &options,
                                                     std::stop_token stop) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(new_directory, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output directory"});
    }
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    const auto picked = solid::pick(a->index, paths); // before anything is created
    if (!picked) {
        return std::unexpected(picked.error());
    }
    // What the selection will write, from the index (saturating: aliases of a split file can
    // declare more than 2^64 bytes); expansion-limits.md D3.
    std::uint64_t output = 0;
    for (std::size_t i = 0; i < a->index.entries.size(); ++i) {
        if (picked->files[i] != 0) {
            const auto size = a->index.entries[i].size;
            output = size > std::numeric_limits<std::uint64_t>::max() - output
                         ? std::numeric_limits<std::uint64_t>::max()
                         : output + size;
        }
    }
    // The limit first, as the header promises: a plan that will be refused is not offered to the
    // front end for confirmation.
    if (options.max_output_bytes && output > *options.max_output_bytes) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "extraction would write " + std::to_string(output) +
                                                 " bytes, more than the limit of " +
                                                 std::to_string(*options.max_output_bytes)});
    }
    if (stop.stop_requested()) {
        return std::unexpected(cancelled());
    }
    if (options.on_plan) {
        options.on_plan(output, a->size);
    }
    // A front end refuses the plan by requesting a stop from on_plan (GUI-001), or the user
    // cancelled meanwhile: return before the staging directory exists, so nothing is created.
    if (stop.stop_requested()) {
        return std::unexpected(cancelled());
    }
    auto staging_dir = staging_for(target);
    if (!staging_dir) {
        return std::unexpected(staging_dir.error());
    }
    Staging staging{std::move(*staging_dir), stop};
    ExtractSummary s;
    solid::ProgressReporter progress{options.on_progress};
    auto r = stage(staging, *a, *picked, options, s, progress, output, stop);
    if (r) {
        // The staged files' own bytes; directories and names are checked too, but cost little.
        progress.begin(ProgressPhase::checking, output);
        r = staging.publish(options.write_jobs, &progress, options.recheck_contents);
    }
    if (r) {
        progress.end();
    }
    if (auto done = with_cleanup(std::move(r), staging); !done) {
        return std::unexpected(done.error());
    }
    return s;
}

std::expected<ConsolidateSummary, Error> consolidate_archive(const std::filesystem::path &archive,
                                                             const std::filesystem::path &output,
                                                             const PackOptions &options,
                                                             std::stop_token stop) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(output, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
    }
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    const auto &before = a->index;
    ConsolidateSummary s;
    s.generations_before = static_cast<std::uint32_t>(before.generations.size());
    s.archive_bytes_before = a->size;
    s.recipe_from_last = options.recipe.empty();
    PackOptions pack = options;
    // The times come from the index (hooks.adjust below), not from the extracted files.
    pack.time_resolution_ns = exact_time_resolution_ns;
    if (s.recipe_from_last) {
        pack.recipe = solid::recipe_text(before.generations.back().recipe);
    } else if (!solid::parse_recipe(options.recipe)) { // before the extraction, not after it
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a solid recipe (canonical text or 0x Seed value)"});
    }
    std::map<std::string_view, const solid::Entry *, std::less<>> old;
    try {
        for (const auto &e : before.entries) {
            old.emplace(e.path, &e);
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory reading the index"});
    }
    const auto differs = [](std::string_view what) {
        return std::unexpected(Error{ErrorCode::integrity_error,
                                     "consolidate: the rebuilt archive differs from the old one: " +
                                         std::string{what}});
    };
    solid::PackHooks hooks;
    // The extracted files carry the recorded times only as precisely as this file system keeps
    // them: the index's own values go into the new archive.
    hooks.adjust = [&](solid::Index &index) -> std::expected<void, Error> {
        if (index.entries.size() != before.entries.size()) {
            return differs("file count");
        }
        for (auto &e : index.entries) {
            const auto it = old.find(e.path);
            if (it == old.end() || it->second->size != e.size) {
                return differs(e.path);
            }
            e.modified = it->second->modified;
        }
        return {};
    };
    hooks.before_commit = [&](const solid::Index &index) -> std::expected<void, Error> {
        if (index.entries.size() != before.entries.size() ||
            index.directories != before.directories) {
            return differs("file count or empty directories");
        }
        for (const auto &e : index.entries) {
            const auto it = old.find(e.path);
            if (it == old.end() || it->second->size != e.size || it->second->crc != e.crc ||
                it->second->modified != e.modified) {
                return differs(e.path);
            }
        }
        return {};
    };

    auto staging_dir = staging_for(target);
    if (!staging_dir) {
        return std::unexpected(staging_dir.error());
    }
    Staging staging{std::move(*staging_dir), stop, true};
    ExtractSummary extracted;
    std::expected<PackSummary, Error> packed =
        std::unexpected(Error{ErrorCode::integrity_error, "not packed"});
    const auto everything = solid::pick(before, {});
    // consolidate_archive reports only its packing (PackOptions::on_progress), below.
    solid::ProgressReporter silent{ProgressCallback{}};
    auto r = everything
                 ? stage(staging, *a, *everything, ExtractOptions{}, extracted, silent, 0, stop)
                 : std::expected<void, Error>{std::unexpected(everything.error())};
    if (r) {
        r = staging.check(); // the tree is packed from where it stands, so checked first
    }
    if (r) {
        const auto name = staging.staging_name();
        if (!name) {
            r = std::unexpected(Error{ErrorCode::integrity_error, "staging directory has no name"});
        } else {
            const auto tree = target.parent_path() /
                              std::filesystem::path{std::u8string{name->begin(), name->end()}} /
                              std::filesystem::path{Staging::nested_name};
            packed = solid::pack_tree_with(std::span{&tree, 1}, target, pack, hooks, stop);
            if (!packed) {
                r = std::unexpected(packed.error());
            }
        }
    }
    // The staging tree is never published: removed by identity whether packing worked or not.
    const auto leftover = staging.rollback();
    if (!r) {
        auto error = r.error();
        if (!leftover.empty()) {
            error.message += "; " + leftover;
        }
        return std::unexpected(std::move(error));
    }
    s.packed = std::move(*packed);
    s.leftover = leftover;
    return s;
}
} // namespace seedarc::experimental