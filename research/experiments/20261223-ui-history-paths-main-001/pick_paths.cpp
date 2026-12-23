// SPDX-License-Identifier: GPL-3.0-or-later
// pick_paths: how long solid::pick takes when every file is named by its own path, which is how
// the history of the GUI extracts an earlier state. The index is made up; nothing is read.
#include "solid/container.hpp"
#include "solid/inspect.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

int main() {
    using namespace seedarc::experimental;
    for (const std::size_t count : {1'000U, 10'000U, 100'000U}) {
        solid::Index index;
        index.frames.emplace_back(); // of every entry
        std::vector<std::string> paths;
        for (std::size_t i = 0; i < count; ++i) {
            solid::Entry entry;
            entry.path = "photos/year " + std::to_string(i / 5'000) + "/album " +
                         std::to_string(i / 100) + "/picture " + std::to_string(i) + ".jpg";
            paths.push_back(entry.path);
            index.entries.push_back(std::move(entry));
        }
        double best = 1e9;
        for (int run = 0; run < (count < 100'000 ? 3 : 1); ++run) {
            const auto start = std::chrono::steady_clock::now();
            const auto picked = solid::pick(index, paths);
            const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
            if (!picked || std::ranges::count(picked->files, 1) != std::ptrdiff_t(count)) {
                return 1;
            }
            best = std::min(best, took.count());
        }
        std::printf("| %zu | %.4f |\n", count, best);
        std::fflush(stdout);
    }
}
