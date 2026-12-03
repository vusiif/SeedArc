// SPDX-License-Identifier: GPL-3.0-or-later
// Plan search (seed-append-r1 7.5.1), included inside append4_study.cpp's anonymous namespace (moved verbatim, REF-001).
// ---- plan search: cold and warm start (seed-append-r1 7.5.1) ------------------------------------
// The G5 r1 search algorithms ("seed": random single-field hill climbing with a stall limit;
// "coord": coordinate descent over every value of every active field), re-implemented on this
// tool's insertion-stable grouping so the plan found is the plan packed. The budget is counted as
// in G5: input bytes read by training and trial encoding, cache hits free. The objective is the
// part of the container a plan changes: dictionaries + data + key table + Seed record (per-file
// metadata is the same for every plan and left out). "restart" re-starts from a random plan when
// stuck (G5 behavior, a cold search); "local" stops instead (a warm search that stays near its
// start). The start plan is always the first candidate, so the result is never worse than it.
Plan default_start() { // G-dict-r1, the G5 start plan: one group, 64 KiB dictionary
    Plan p;
    p.d[0] = 2;
    return canonical(p);
}
struct Field {
    int id;
    int values;
};
std::vector<Field> active_fields(const Plan &p) {
    std::vector<Field> f{{0, 4}, {1, static_cast<int>(max_groups)}};
    for (int i = 0; i < p.k; ++i) {
        f.push_back({2 + 2 * i, 4});
        f.push_back({3 + 2 * i, 2});
    }
    return f;
}
int field_value(const Plan &p, int id) {
    if (id == 0) {
        return p.rule;
    }
    if (id == 1) {
        return p.k - 1;
    }
    const auto g = static_cast<std::size_t>((id - 2) / 2);
    return id % 2 == 0 ? p.d[g] : p.t[g];
}
Plan with_field(Plan p, int id, int value) {
    if (id == 0) {
        p.rule = static_cast<std::uint8_t>(value);
    } else if (id == 1) {
        p.k = static_cast<std::uint8_t>(value + 1);
    } else {
        const auto g = static_cast<std::size_t>((id - 2) / 2);
        (id % 2 == 0 ? p.d[g] : p.t[g]) = static_cast<std::uint8_t>(value);
    }
    return canonical(p);
}
struct Rng {
    std::uint64_t state;
    std::uint64_t next() {
        const auto out = seedarc::third_party::splitmix64_step(state);
        state += 0x9e3779b97f4a7c15ULL;
        return out;
    }
    std::uint64_t below(std::uint64_t n) { // uniform in [0, n) without modulo bias
        const auto limit = UINT64_MAX - UINT64_MAX % n;
        for (;;) {
            if (const auto v = next(); v < limit) {
                return v % n;
            }
        }
    }
};
Plan random_plan(Rng &rng) {
    Plan p;
    p.rule = static_cast<std::uint8_t>(rng.below(4));
    p.k = static_cast<std::uint8_t>(rng.below(max_groups) + 1);
    for (std::size_t i = 0; i < max_groups; ++i) {
        p.d[i] = static_cast<std::uint8_t>(rng.below(4));
        p.t[i] = static_cast<std::uint8_t>(rng.below(2));
    }
    return canonical(p);
}
std::uint64_t key_table_bytes(const Grouping &g) {
    std::uint64_t n = 4;
    for (const auto &key : g.keys | std::views::keys) {
        n += 2 + key.size() + 1;
    }
    return n;
}

class PlanEvaluator {
  public:
    PlanEvaluator(const std::vector<InputFile> &files, std::uint64_t budget)
        : files_(files), budget_(budget) {}
    // nullopt: the uncached part would exceed the remaining budget (nothing is spent).
    std::expected<std::optional<std::uint64_t>, Error> evaluate(const Plan &plan) {
        if (const auto it = plans_.find(plan); it != plans_.end()) {
            ++plan_cache_hits_;
            return std::optional{it->second};
        }
        const auto grouping = initial_grouping(plan, files_);
        std::vector<std::vector<std::uint32_t>> members(grouping.groups());
        for (std::size_t i = 0; i < files_.size(); ++i) {
            members[grouping.of(plan.rule, files_[i].path, files_[i].data.size())].push_back(
                static_cast<std::uint32_t>(i));
        }
        std::uint64_t cost = 0;
        for (std::size_t g = 0; g < members.size(); ++g) {
            if (!members[g].empty() && !groups_.contains({members[g], plan.d[g], plan.t[g]})) {
                cost += group_cost(members[g], plan.d[g], plan.t[g]);
            }
        }
        if (spent_ + cost > budget_) {
            return std::optional<std::uint64_t>{};
        }
        std::uint64_t bytes = key_table_bytes(grouping) + 8;
        for (std::size_t g = 0; g < members.size(); ++g) {
            if (members[g].empty()) {
                continue;
            }
            const Key key{members[g], plan.d[g], plan.t[g]};
            auto it = groups_.find(key);
            if (it == groups_.end()) {
                auto n = encode_group(members[g], plan.d[g], plan.t[g]);
                if (!n) {
                    return std::unexpected(n.error());
                }
                ++group_evaluations_;
                it = groups_.emplace(key, *n).first;
            } else {
                ++group_cache_hits_;
            }
            bytes += it->second;
        }
        spent_ += cost;
        ++plan_evaluations_;
        plans_.emplace(plan, bytes);
        return std::optional{bytes};
    }
    std::uint64_t spent() const { return spent_; }
    std::string stats_json() const {
        return "\"plan_evaluations\":" + std::to_string(plan_evaluations_) +
               ",\"plan_cache_hits\":" + std::to_string(plan_cache_hits_) +
               ",\"group_evaluations\":" + std::to_string(group_evaluations_) +
               ",\"group_cache_hits\":" + std::to_string(group_cache_hits_) +
               ",\"budget_bytes\":" + std::to_string(budget_) +
               ",\"budget_spent_bytes\":" + std::to_string(spent_);
    }

  private:
    using Key = std::tuple<std::vector<std::uint32_t>, std::uint8_t, std::uint8_t>;
    std::uint64_t group_cost(const std::vector<std::uint32_t> &members, std::uint8_t d,
                             std::uint8_t t) const {
        std::uint64_t cost = 0;
        for (const auto m : members) {
            cost += files_[m].data.size();
            if (dict_sizes[d] != 0) {
                cost += std::min<std::uint64_t>(files_[m].data.size(), train_prefix[t]);
            }
        }
        return cost;
    }
    // Dictionary plus data bytes of one group (exactly what packing writes for it).
    std::expected<std::uint64_t, Error> encode_group(const std::vector<std::uint32_t> &members,
                                                     std::uint8_t d, std::uint8_t t) const {
        std::vector<const InputFile *> ptrs;
        for (const auto m : members) {
            ptrs.push_back(&files_[m]);
        }
        std::vector<std::byte> dict;
        if (dict_sizes[d] != 0) {
            auto trained = train(ptrs, d, t);
            if (!trained) {
                return std::unexpected(trained.error());
            }
            dict = std::move(*trained);
        }
        std::uint64_t bytes = dict.size();
        std::vector<std::byte> scratch;
        for (const auto *f : ptrs) {
            scratch.clear();
            auto blocks = encode_blocks(*f, dict, scratch);
            if (!blocks) {
                return std::unexpected(blocks.error());
            }
            bytes += scratch.size();
        }
        return bytes;
    }
    const std::vector<InputFile> &files_;
    std::uint64_t budget_;
    std::uint64_t spent_ = 0;
    std::map<Plan, std::uint64_t> plans_;
    std::map<Key, std::uint64_t> groups_;
    std::uint64_t plan_evaluations_ = 0, plan_cache_hits_ = 0;
    std::uint64_t group_evaluations_ = 0, group_cache_hits_ = 0;
};

struct SearchState {
    Plan best;
    std::uint64_t best_bytes = UINT64_MAX;
    std::uint64_t start_bytes = 0;
    std::uint64_t proposals = 0, restarts = 0;
    std::string trajectory; // [proposal, spent, best_bytes] at each improvement
    std::string stop = "budget";
    bool done = false;
};
constexpr std::uint64_t max_proposals = 20000;

std::expected<std::optional<std::uint64_t>, Error> try_plan(PlanEvaluator &ev, SearchState &s,
                                                            const Plan &p) {
    if (s.proposals >= max_proposals) {
        s.done = true;
        s.stop = "proposal_limit";
        return std::optional<std::uint64_t>{};
    }
    ++s.proposals;
    auto r = ev.evaluate(p);
    if (!r) {
        return std::unexpected(r.error());
    }
    if (!*r) {
        s.done = true;
        s.stop = "budget";
        return std::optional<std::uint64_t>{};
    }
    if (**r < s.best_bytes) {
        s.best_bytes = **r;
        s.best = p;
        s.trajectory += (s.trajectory.empty() ? "[" : ",[") + std::to_string(s.proposals) + "," +
                        std::to_string(ev.spent()) + "," + std::to_string(**r) + "]";
    }
    return r;
}

// Re-starts from a random plan (restart mode) or ends the search (local mode). Returns the new
// current size, or nullopt when the search is over.
std::expected<std::optional<std::uint64_t>, Error>
stuck(PlanEvaluator &ev, SearchState &s, Rng &rng, bool restart, Plan &current, const char *why) {
    if (!restart) {
        s.done = true;
        s.stop = why;
        return std::optional<std::uint64_t>{};
    }
    ++s.restarts;
    current = random_plan(rng);
    return try_plan(ev, s, current);
}

std::expected<void, Error> search_seed(PlanEvaluator &ev, SearchState &s, Rng &rng, Plan current,
                                       int stall, bool restart) {
    auto first = try_plan(ev, s, current);
    if (!first || !*first) {
        return first ? std::expected<void, Error>{} : std::unexpected(first.error());
    }
    s.start_bytes = **first;
    std::uint64_t current_bytes = **first;
    int without = 0;
    while (!s.done) {
        const auto fields = active_fields(current);
        const auto field = fields[rng.below(fields.size())];
        auto v = static_cast<int>(rng.below(static_cast<std::uint64_t>(field.values - 1)));
        if (v >= field_value(current, field.id)) {
            ++v; // a different value
        }
        const auto candidate = with_field(current, field.id, v);
        if (candidate != current) {
            auto r = try_plan(ev, s, candidate);
            if (!r) {
                return std::unexpected(r.error());
            }
            if (!*r) {
                return {};
            }
            if (**r < current_bytes) {
                current = candidate;
                current_bytes = **r;
                without = 0;
                continue;
            }
        }
        if (++without >= stall) {
            without = 0;
            auto r = stuck(ev, s, rng, restart, current, "stalled");
            if (!r) {
                return std::unexpected(r.error());
            }
            if (!*r) {
                return {};
            }
            current_bytes = **r;
        }
    }
    return {};
}

std::expected<void, Error> search_coord(PlanEvaluator &ev, SearchState &s, Rng &rng, Plan current,
                                        bool restart) {
    auto first = try_plan(ev, s, current);
    if (!first || !*first) {
        return first ? std::expected<void, Error>{} : std::unexpected(first.error());
    }
    s.start_bytes = **first;
    std::uint64_t current_bytes = **first;
    while (!s.done) {
        auto fields = active_fields(current);
        for (std::size_t i = fields.size(); i > 1; --i) {
            std::swap(fields[i - 1], fields[rng.below(i)]);
        }
        bool improved = false;
        for (const auto &field : fields) {
            if (field.id >= 2 + 2 * current.k) {
                continue; // k shrank earlier in this pass
            }
            Plan best_here = current;
            std::uint64_t best_here_bytes = current_bytes;
            for (int v = 0; v < field.values && !s.done; ++v) {
                if (v == field_value(current, field.id)) {
                    continue;
                }
                const auto candidate = with_field(current, field.id, v);
                if (candidate == current) {
                    continue;
                }
                auto r = try_plan(ev, s, candidate);
                if (!r) {
                    return std::unexpected(r.error());
                }
                if (*r && **r < best_here_bytes) {
                    best_here = candidate;
                    best_here_bytes = **r;
                }
            }
            if (best_here_bytes < current_bytes) {
                current = best_here;
                current_bytes = best_here_bytes;
                improved = true;
            }
            if (s.done) {
                return {};
            }
        }
        if (!improved) {
            // A full pass over every single-field neighbor found nothing better.
            auto r = stuck(ev, s, rng, restart, current, "local_optimum");
            if (!r) {
                return std::unexpected(r.error());
            }
            if (!*r) {
                return {};
            }
            current_bytes = **r;
        }
    }
    return {};
}

std::string plan_hex(const Plan &p) {
    std::string out;
    for (auto v = encode_seed(p); v != 0 || out.empty(); v >>= 4) {
        constexpr char digits[] = "0123456789abcdef";
        out.insert(out.begin(), digits[v & 15]);
    }
    return "0x" + out;
}

int cmd_search(const std::string &method, const Plan &start, const fs::path &input,
               std::uint64_t budget, std::uint64_t prng_seed, bool restart, int stall) {
    const auto w = wall_ms(), c = cpu_ms();
    auto files = read_tree(input);
    if (!files || files->empty()) {
        return fail(files ? bad("empty input") : files.error());
    }
    PlanEvaluator ev(*files, budget);
    SearchState s;
    s.best = start;
    Rng rng{prng_seed};
    auto r = method == "seed" ? search_seed(ev, s, rng, start, stall, restart)
                              : search_coord(ev, s, rng, start, restart);
    if (!r) {
        return fail(r.error());
    }
    if (s.proposals == 0 || s.best_bytes == UINT64_MAX) {
        return fail(Error{ErrorCode::resource_limit, "budget too small for the start plan"});
    }
    std::cout << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"search\",\"method\":"
              << json_string(method) << ",\"start_plan\":\"" << plan_hex(start)
              << "\",\"restart\":" << (restart ? "true" : "false") << ",\"stall\":" << stall
              << ",\"prng_seed\":" << prng_seed << ",\"files\":" << files->size()
              << ",\"input_bytes\":" << input_bytes_of(*files)
              << ",\"objective\":\"dictionaries+data+key_table+seed_record\",\"start_bytes\":"
              << s.start_bytes << ",\"best_plan\":\"" << plan_hex(s.best) << "\",\"best_rule\":\""
              << rule_names[s.best.rule] << "\",\"best_k\":" << static_cast<int>(s.best.k)
              << ",\"best_bytes\":" << s.best_bytes << ",\"proposals\":" << s.proposals
              << ",\"restarts\":" << s.restarts << ",\"stop\":\"" << s.stop << "\",\"trajectory\":["
              << s.trajectory << "]," << ev.stats_json() << ",\"call_wall_ms\":" << wall_ms() - w
              << ",\"call_cpu_ms\":" << cpu_ms() - c << "," << peak_memory_json() << "}\n";
    return std::cout ? 0 : 1;
}

std::string solid_plan_json(const Plan &p) {
    return "{\"rule\":" + std::to_string(p.rule) + ",\"groups\":" + std::to_string(p.k) +
           ",\"layout\":\"solid\",\"codec\":\"zstd\",\"level\":9}";
}

// Bounded full-pack trials; representation changes persistence only, never the search operator.
int cmd_solid_search(bool seeded, const Plan &start, const fs::path &input, const fs::path &output,
                     std::uint64_t budget, std::uint64_t prng, const std::string &policy) {
    const auto wall = wall_ms(), cpu = cpu_ms();
    auto files = read_tree(input);
    if (!files || files->empty()) {
        return fail(files ? bad("solid search needs a file") : files.error());
    }
    const Plan baseline;
    const auto input_bytes = input_bytes_of(*files);
    const auto unit = std::max<std::uint64_t>(input_bytes, 1);
    if (budget < unit || (start != baseline && budget - unit < unit)) {
        return fail(
            Error{ErrorCode::resource_limit, "budget must fund the start and strong default"});
    }
    std::map<Plan, std::uint64_t> cache;
    std::vector<std::byte> best_archive;
    Plan best = start;
    std::uint64_t best_size = UINT64_MAX, spent = 0, hits = 0;
    double encode_ms = 0, verify_ms = 0;
    std::string trajectory, trials;
    auto evaluate = [&](const Plan &plan) -> std::expected<std::optional<std::uint64_t>, Error> {
        if (const auto it = cache.find(plan); it != cache.end()) {
            ++hits;
            return std::optional{it->second};
        }
        if (unit > budget - spent) {
            return std::optional<std::uint64_t>{};
        }
        const auto ew = wall_ms();
        auto encoded =
            pack_bytes(seeded ? "seed-solid" : "explicit-solid", plan, *files, red_off, 0);
        encode_ms += wall_ms() - ew;
        if (!encoded) {
            return std::unexpected(encoded.error());
        }
        spent += unit;
        const auto vw = wall_ms();
        auto model = parse(encoded->bytes);
        if (!model) {
            return std::unexpected(model.error());
        }
        if (auto verified = byte_exact(*files, *model, encoded->bytes); !verified) {
            return std::unexpected(verified.error());
        }
        verify_ms += wall_ms() - vw;
        const auto size = static_cast<std::uint64_t>(encoded->bytes.size());
        cache.emplace(plan, size);
        trials += (trials.empty() ? "" : ",") + std::string{"{\"evaluation\":"} +
                  std::to_string(cache.size()) + ",\"plan\":" + solid_plan_json(plan) +
                  ",\"bytes\":" + std::to_string(size) +
                  ",\"spent_bytes\":" + std::to_string(spent) +
                  ",\"elapsed_wall_ms\":" + std::to_string(wall_ms() - wall) + "}";
        if (size < best_size ||
            (size == best_size && std::pair{plan.rule, plan.k} < std::pair{best.rule, best.k})) {
            best = plan;
            best_size = size;
            best_archive = std::move(encoded->bytes);
            trajectory += (trajectory.empty() ? "" : ",") + std::string{"{\"evaluations\":"} +
                          std::to_string(cache.size()) +
                          ",\"spent_bytes\":" + std::to_string(spent) +
                          ",\"best_bytes\":" + std::to_string(size) +
                          ",\"plan\":" + solid_plan_json(best) + "}";
        }
        return std::optional{size};
    };
    auto initial = evaluate(start);
    if (!initial || !*initial) {
        return fail(initial ? bad("start budget invariant") : initial.error());
    }
    const auto start_size = **initial;
    auto fixed = evaluate(baseline);
    if (!fixed || !*fixed) {
        return fail(fixed ? bad("baseline budget invariant") : fixed.error());
    }
    const auto baseline_size = **fixed;
    auto candidates = solid_candidates();
    std::map<Plan, std::uint64_t> rank;
    Rng rng{prng};
    for (const auto &plan : candidates) {
        rank.emplace(plan, rng.next());
    }
    if (policy == "near") {
        const auto distance = [&](const Plan &p) {
            return (p.rule != start.rule ? 1 : 0) + std::abs(int{p.k} - int{start.k});
        };
        std::ranges::sort(candidates, [&](const Plan &a, const Plan &b) {
            return std::tuple{distance(a), rank.at(a), a.rule, a.k} <
                   std::tuple{distance(b), rank.at(b), b.rule, b.k};
        });
    } else {
        std::ranges::sort(candidates, [](const Plan &a, const Plan &b) {
            return std::pair{a.rule, a.k} < std::pair{b.rule, b.k};
        });
    }
    std::string evaluated;
    // The ledger includes cache entries in a concrete-plan order, independent of representation.
    for (const auto &plan : candidates) {
        if (cache.contains(plan)) {
            continue;
        }
        auto trial = evaluate(plan);
        if (!trial) {
            return fail(trial.error());
        }
        if (!*trial) {
            break;
        }
    }
    for (const auto &[plan, size] : cache) {
        evaluated += (evaluated.empty() ? "" : ",") + std::string{"{\"plan\":"} +
                     solid_plan_json(plan) + ",\"bytes\":" + std::to_string(size) + "}";
    }
    auto best_model = parse(best_archive);
    if (!best_model) {
        return fail(best_model.error());
    }
    const auto publish = wall_ms();
    if (auto written = write_new(output, best_archive); !written) {
        return fail(written.error());
    }
    const auto publish_ms = wall_ms() - publish;
    std::cout << "{\"schema\":\"seedarc.solid-search.r1\",\"representation\":\""
              << (seeded ? "seed" : "explicit") << "\",\"policy\":" << json_string(policy)
              << ",\"search_revision\":\"near-r1\",\"prng_seed\":" << prng
              << ",\"start_plan\":" << solid_plan_json(start)
              << ",\"best_plan\":" << solid_plan_json(best) << ",\"strategy_seed\":"
              << (seeded ? std::to_string(encode_solid_seed(best)) : "null")
              << ",\"input_bytes\":" << input_bytes << ",\"accounting_unit_bytes\":" << unit
              << ",\"budget_bytes\":" << budget << ",\"budget_spent_bytes\":" << spent
              << ",\"evaluations\":" << cache.size() << ",\"cache_hits\":" << hits
              << ",\"domain_size\":" << candidates.size()
              << ",\"space_exhausted\":" << (cache.size() == candidates.size() ? "true" : "false")
              << ",\"start_bytes\":" << start_size << ",\"baseline_bytes\":" << baseline_size
              << ",\"best_bytes\":" << best_size << ",\"trajectory\":[" << trajectory
              << "],\"trials\":[" << trials << "],\"evaluated\":[" << evaluated
              << "],\"encode_wall_ms\":" << encode_ms << ",\"verify_wall_ms\":" << verify_ms
              << ",\"publish_wall_ms\":" << publish_ms << ",\"call_wall_ms\":" << wall_ms() - wall
              << ",\"call_cpu_ms\":" << cpu_ms() - cpu << ",\"byte_exact\":true,"
              << parts_json(*best_model, best_archive) << "," << peak_memory_json() << "}\n";
    return std::cout ? 0 : 1;
}

std::string frame_stats_json(const Model &m) {
    // DEV-069: also the stored (compressed) bytes of each frame, and the index of its first file
    // in the entry list (the lowest entry of the frame's generation that points at it; an alias
    // always points at a frame some earlier entry already uses), so that frames of two packs of
    // the same tree with different frame limits can be lined up by file range. null if no entry
    // points at the frame.
    std::vector<std::optional<std::size_t>> first(m.frames.size());
    for (std::size_t i = 0; i < m.entries.size(); ++i) {
        const auto &e = m.entries[i];
        if (e.blocks.empty() && e.frame < m.frames.size() && m.frames[e.frame].gen == e.gen &&
            !first[e.frame]) {
            first[e.frame] = i;
        }
    }
    std::uint64_t largest = 0;
    std::string sizes, stored, firsts;
    for (std::size_t f = 0; f < m.frames.size(); ++f) {
        const auto sep = f == 0 ? "" : ",";
        largest = std::max(largest, m.frames[f].raw);
        sizes += sep + std::to_string(m.frames[f].raw);
        stored += sep + std::to_string(m.frames[f].stored);
        firsts += sep + (first[f] ? std::to_string(*first[f]) : std::string{"null"});
    }
    return "\"frame_count\":" + std::to_string(m.frames.size()) +
           ",\"max_frame_raw_bytes\":" + std::to_string(largest) + ",\"frame_raw_bytes\":[" +
           sizes + "],\"frame_stored_bytes\":[" + stored + "],\"frame_first_file\":[" + firsts +
           "]";
}
