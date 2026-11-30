// SPDX-License-Identifier: GPL-3.0-or-later
// Commands and selftests, included inside append4_study.cpp's anonymous namespace (moved verbatim, REF-001).
// ---- commands -----------------------------------------------------------------------------------
int cmd_pack(const std::string &mode, std::string_view plan_hex, const fs::path &input,
             const fs::path &out_path, std::optional<std::uint32_t> wanted, std::uint32_t cpb,
             std::uint64_t frame_limit = research::max_solid_bytes,
             const std::optional<SolidRecipe> &recipe = std::nullopt) {
    const bool strong = mode == "seed-solid" || mode == "explicit-solid";
    const auto bits = hex32(plan_hex);
    const auto plan = recipe ? std::optional{recipe->plan}
                      : mode == "explicit-solid" && plan_hex.find(':') != std::string_view::npos
                          ? parse_solid_explicit(plan_hex)
                      : strong ? (bits ? decode_solid_seed(*bits) : std::nullopt)
                               : plan_arg(plan_hex);
    if (!plan) {
        std::cerr << "not a canonical plan\n";
        return 2;
    }
    const auto w = wall_ms(), c = cpu_ms();
    auto files = read_tree(input);
    if (!files) {
        return fail(files.error());
    }
    const auto rw = wall_ms(), rc = cpu_ms();
    auto packed = pack_bytes(mode, *plan, *files, wanted, cpb, frame_limit,
                             recipe ? std::optional{recipe->fields} : std::nullopt);
    if (!packed) {
        return fail(packed.error());
    }
    const auto pack_wall = wall_ms() - rw, pack_cpu = cpu_ms() - rc;
    auto m = parse(packed->bytes);
    if (!m) {
        return fail(m.error());
    }
    if (auto r = byte_exact(*files, *m, packed->bytes); !r) {
        return fail(r.error());
    }
    if (auto r = write_new(out_path, packed->bytes); !r) {
        return fail(r.error());
    }
    std::string candidates;
    for (std::uint32_t red = red_off; red <= red_file; ++red) {
        candidates +=
            std::string{red == 0 ? "" : ","} + "\"" + redundancy_names[red] + "\":" +
            (packed->candidate_bytes[red] != 0 ? std::to_string(packed->candidate_bytes[red])
                                               : std::string{"null"});
    }
    std::cout << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"pack\",\"metadata\":"
              << json_string(mode) << ",\"plan_seed\":" << encode_seed(*plan) << ",\"rule\":\""
              << rule_names[plan->rule] << "\",\"k\":" << static_cast<int>(plan->k)
              << ",\"input_bytes\":" << input_bytes_of(*files) << ","
              << parts_json(*m, packed->bytes) << "," << frame_stats_json(*m)
              << ",\"frame_limit_bytes\":" << frame_limit << ",\"recipe\":"
              << (recipe ? json_string(recipe_text(*recipe)) : std::string{"null"})
              << ",\"recipe_seed\":"
              << (recipe ? std::to_string(encode_recipe_seed(*recipe)) : std::string{"null"})
              << ",\"redundancy_chosen_by\":\""
              << (packed->recommended ? "recommendation" : "user")
              << "\",\"recommendation_rule\":\"rec-r0 (provisional)\",\"candidate_bytes\":{"
              << candidates << "},\"pack_wall_ms\":" << pack_wall << ",\"pack_cpu_ms\":" << pack_cpu
              << ",\"call_wall_ms\":" << wall_ms() - w << ",\"call_cpu_ms\":" << cpu_ms() - c
              << ",\"byte_exact\":true," << peak_memory_json() << "}\n";
    return std::cout ? 0 : 1;
}

int cmd_append(const fs::path &old_path, const fs::path &new_dir, const fs::path &out_path,
               const std::string &how, const std::optional<Plan> &plan,
               std::uint64_t frame_limit = research::max_solid_bytes, bool require_strong = false,
               const std::optional<RecipeFields> &recipe = std::nullopt) {
    const auto w = wall_ms(), c = cpu_ms();
    auto old = read_file(old_path);
    if (!old) {
        return fail(old.error());
    }
    if (require_strong) {
        auto header = parse_header(*old);
        if (!header || header->revision != 5 || !header->solid()) {
            return fail(header ? bad("bounded append requires a revision5 solid archive")
                               : header.error());
        }
    }
    auto added = read_tree(new_dir);
    if (!added) {
        return fail(added.error());
    }
    const auto aw = wall_ms(), ac = cpu_ms();
    auto bytes = append_bytes(*old, *added, how, plan, frame_limit, recipe);
    if (!bytes) {
        return fail(bytes.error());
    }
    const auto append_wall = wall_ms() - aw, append_cpu = cpu_ms() - ac;
    auto m = parse(*bytes);
    if (!m) {
        return fail(m.error());
    }
    if (auto checked = byte_exact(*added, *m, *bytes, false); !checked) {
        return fail(checked.error());
    }
    if (auto r = write_new(out_path, *bytes); !r) {
        return fail(r.error());
    }
    const bool prefix =
        bytes->size() >= old->size() && std::equal(old->begin(), old->end(), bytes->begin());
    std::cout << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"append\",\"how\":"
              << json_string(how) << ",\"generation_plan\":"
              << (plan ? std::to_string(encode_seed(*plan)) : std::string{"null"})
              << ",\"appended_files\":" << added->size()
              << ",\"appended_bytes\":" << input_bytes_of(*added)
              << ",\"old_container_bytes\":" << old->size()
              << ",\"old_is_prefix\":" << (prefix ? "true" : "false") << ","
              << parts_json(*m, *bytes) << "," << frame_stats_json(*m)
              << ",\"frame_limit_bytes\":" << frame_limit << ",\"new_generation_recipe\":"
              << (m->gens.back().recipe
                      ? json_string(recipe_text({m->gens.back().plan, *m->gens.back().recipe}))
                      : std::string{"null"})
              << ",\"old_archive_bytes_read\":" << old->size()
              << ",\"old_archive_bytes_copied\":" << (prefix ? old->size() : 0)
              << ",\"old_plaintext_bytes_recompressed\":"
              << (how == "regroup" ? std::string{"null"} : std::string{"0"})
              << ",\"archive_bytes_written\":" << bytes->size()
              << ",\"append_wall_ms\":" << append_wall << ",\"append_cpu_ms\":" << append_cpu
              << ",\"call_wall_ms\":" << wall_ms() - w << ",\"call_cpu_ms\":" << cpu_ms() - c
              << ",\"appended_byte_exact\":true," << peak_memory_json() << "}\n";
    return std::cout ? 0 : 1;
}

int cmd_verify(const fs::path &container, const fs::path &input) {
    const auto w = wall_ms(), c = cpu_ms();
    auto bytes = read_file(container);
    if (!bytes) {
        return fail(bytes.error());
    }
    auto m = parse(*bytes);
    if (!m) {
        return fail(m.error());
    }
    const auto load_wall = wall_ms() - w, load_cpu = cpu_ms() - c;
    const auto iw = wall_ms(), ic = cpu_ms();
    auto files = read_tree(input);
    if (!files) {
        return fail(files.error());
    }
    const auto input_wall = wall_ms() - iw, input_cpu = cpu_ms() - ic;
    const auto vw = wall_ms(), vc = cpu_ms();
    if (auto checked = byte_exact(*files, *m, *bytes); !checked) {
        return fail(checked.error());
    }
    const auto decode_wall = load_wall + wall_ms() - vw;
    const auto decode_cpu = load_cpu + cpu_ms() - vc;
    std::cout << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"verify\",\"byte_exact\":"
                 "true,\"files\":"
              << files->size() << ",\"generations\":" << m->gens.size() << ",\"redundancy\":\""
              << redundancy_names[m->header.redundancy] << "\",\"decode_wall_ms\":" << decode_wall
              << ",\"decode_cpu_ms\":" << decode_cpu << ",\"input_read_wall_ms\":" << input_wall
              << ",\"input_read_cpu_ms\":" << input_cpu
              << ",\"verification_mode\":\"incremental_crc_and_compare\"," << peak_memory_json()
              << "}\n";
    return std::cout ? 0 : 1;
}

// Cold single-file extraction: read and parse the container, decode only what that file needs.
int cmd_peek(const fs::path &container, const fs::path &input, std::size_t n) {
    auto files = read_tree(input);
    if (!files || files->empty()) {
        return fail(files ? bad("empty input") : files.error());
    }
    std::vector<double> times;
    const auto step = std::max<std::size_t>(1, files->size() / n);
    for (std::size_t i = 0; i < files->size() && times.size() < n; i += step) {
        const auto &want = (*files)[i];
        const auto w = wall_ms();
        auto bytes = read_file(container);
        if (!bytes) {
            return fail(bytes.error());
        }
        auto m = parse(*bytes);
        if (!m) {
            return fail(m.error());
        }
        const auto it = std::ranges::find(m->entries, want.path, &Entry::path);
        if (it == m->entries.end()) {
            return fail(bad("file missing"));
        }
        std::vector<std::byte> data;
        if (m->header.solid()) {
            auto raw = decode_frame(*m, m->frames[it->frame], *bytes);
            if (!raw) {
                return fail(raw.error());
            }
            const auto view = std::span{*raw}.subspan(static_cast<std::size_t>(it->frame_offset),
                                                      static_cast<std::size_t>(it->size));
            data.assign(view.begin(), view.end());
        } else {
            DecoderCache cache;
            auto r = decode_blocks(*it, m->gens[it->gen].groups[it->group], *bytes, cache);
            if (!r) {
                return fail(r.error());
            }
            data = std::move(*r);
        }
        times.push_back(wall_ms() - w);
        if (data != want.data) {
            return fail(bad("single-file extraction mismatch"));
        }
    }
    std::ranges::sort(times);
    const auto q = [&](double p) {
        return times[std::min(
            times.size() - 1,
            static_cast<std::size_t>(p * static_cast<double>(times.size() - 1) + 0.5))];
    };
    std::cout << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"peek\",\"byte_exact\":true,"
                 "\"samples\":"
              << times.size() << ",\"median_ms\":" << q(0.5) << ",\"p90_ms\":" << q(0.9)
              << ",\"max_ms\":" << times.back() << "," << peak_memory_json() << "}\n";
    return std::cout ? 0 : 1;
}

// Recovery of `cut` leading bytes, checked against the input: every recovered file must be
// byte-exact (recovering a wrong file is an error, recovering fewer is a measurement).
struct CutResult {
    std::uint64_t files = 0, bytes = 0, from_trailer = 0, from_records = 0, unreadable = 0;
};
std::expected<CutResult, Error>
recover_checked(std::span<const std::byte> bytes,
                const std::map<std::string_view, const InputFile *> &by_path,
                const Presence *presence = nullptr) {
    auto r = recover(bytes, presence);
    if (!r) {
        return std::unexpected(r.error());
    }
    CutResult out{0, 0, r->from_trailer, r->from_records, r->unreadable};
    for (const auto &[path, data] : r->files) {
        const auto it = by_path.find(path);
        if (it == by_path.end() || it->second->data != data) {
            return std::unexpected(bad("recovery produced a file that is not in the input"));
        }
        ++out.files;
        out.bytes += data.size();
    }
    return out;
}
std::map<std::string_view, const InputFile *> index_files(const std::vector<InputFile> &files) {
    std::map<std::string_view, const InputFile *> by;
    for (const auto &f : files) {
        by.emplace(f.path, &f);
    }
    return by;
}

int cmd_partial(const fs::path &container, const fs::path &input) {
    auto bytes = read_file(container);
    if (!bytes) {
        return fail(bytes.error());
    }
    auto files = read_tree(input);
    if (!files) {
        return fail(files.error());
    }
    const auto by_path = index_files(*files);
    const auto total = input_bytes_of(*files);
    std::cout
        << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"partial\",\"container_bytes\":"
        << bytes->size() << ",\"input_files\":" << files->size() << ",\"input_bytes\":" << total
        << ",\"cuts\":[";
    std::vector<std::uint64_t> cuts;
    for (int pct = 5; pct <= 95; pct += 5) {
        cuts.push_back(bytes->size() * static_cast<std::uint64_t>(pct) / 100);
    }
    cuts.push_back(bytes->size() - 1);
    cuts.push_back(bytes->size());
    for (std::size_t i = 0; i < cuts.size(); ++i) {
        const auto w = wall_ms();
        auto r =
            recover_checked(std::span{*bytes}.first(static_cast<std::size_t>(cuts[i])), by_path);
        if (!r) {
            std::cout << "]}\n";
            return fail(r.error());
        }
        std::cout << (i == 0 ? "" : ",") << "{\"kept_bytes\":" << cuts[i]
                  << ",\"recovered_files\":" << r->files << ",\"recovered_bytes\":" << r->bytes
                  << ",\"from_trailer\":" << r->from_trailer
                  << ",\"from_records\":" << r->from_records
                  << ",\"unreadable_listed\":" << r->unreadable
                  << ",\"recover_wall_ms\":" << wall_ms() - w << "}";
    }
    std::cout << "]," << peak_memory_json() << "}\n";
    return std::cout ? 0 : 1;
}

std::string volumes_json(const std::vector<Volume> &vols) {
    std::uint64_t files = 0, carry = 0;
    for (const auto &v : vols) {
        files += volume_file(v).size();
        for (const auto &bytes : v.carry | std::views::values) {
            carry += bytes.size();
        }
    }
    return "\"volumes_written\":" + std::to_string(vols.size()) +
           ",\"volume_file_bytes\":" + std::to_string(files) +
           ",\"carried_bytes\":" + std::to_string(carry);
}

int cmd_split(const fs::path &container, std::uint64_t nominal, const fs::path &dir,
              std::uint32_t mode) {
    auto bytes = read_file(container);
    if (!bytes) {
        return fail(bytes.error());
    }
    auto m = parse(*bytes);
    if (!m) {
        return fail(m.error());
    }
    auto vols = make_volumes(*bytes, *m, 0, 0, nominal, mode, 0);
    if (!vols) {
        return fail(vols.error());
    }
    std::error_code ec;
    if (fs::exists(dir) || !fs::create_directory(dir, ec) || ec) {
        return fail(Error{ErrorCode::output_conflict, "volume directory exists or cannot be made"});
    }
    if (auto r = write_volumes(dir, *vols); !r) {
        return fail(r.error());
    }
    std::cout
        << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"split\",\"container_bytes\":"
        << bytes->size() << ",\"volume_bytes\":" << nominal << ",\"carry\":\"" << carry_names[mode]
        << "\"," << volumes_json(*vols) << "}\n";
    return std::cout ? 0 : 1;
}

int cmd_vappend(const fs::path &dir, const fs::path &new_dir, const std::optional<Plan> &plan) {
    const auto w = wall_ms(), c = cpu_ms();
    auto set = read_volumes(dir);
    if (!set) {
        return fail(set.error());
    }
    auto old = join(*set);
    if (!old) {
        return fail(old.error());
    }
    auto added = read_tree(new_dir);
    if (!added) {
        return fail(added.error());
    }
    auto bytes = append_bytes(*old, *added, "segment", plan);
    if (!bytes) {
        return fail(bytes.error());
    }
    auto m = parse(*bytes);
    if (!m) {
        return fail(m.error());
    }
    auto decoded = decode_all(*m, *bytes);
    if (!decoded) {
        return fail(decoded.error());
    }
    for (const auto &f : *added) {
        const auto it = decoded->find(f.path);
        if (it == decoded->end() || it->second != f.data) {
            return fail(bad("appended file does not round trip"));
        }
    }
    const auto &last = set->volumes.rbegin()->second;
    auto vols = make_volumes(*bytes, *m, old->size(), last.index + 1, set->nominal, set->carry_mode,
                             last.file_crc);
    if (!vols) {
        return fail(vols.error());
    }
    if (auto r = write_volumes(dir, *vols); !r) {
        return fail(r.error());
    }
    std::cout << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"vappend\",\"old_volumes\":"
              << set->volumes.size()
              << ",\"old_volumes_rewritten\":0,\"first_new_volume\":" << last.index + 1 << ","
              << volumes_json(*vols) << ",\"appended_files\":" << added->size()
              << ",\"call_wall_ms\":" << wall_ms() - w << ",\"call_cpu_ms\":" << cpu_ms() - c
              << ",\"appended_byte_exact\":true}\n";
    return std::cout ? 0 : 1;
}

int cmd_vverify(const fs::path &dir, const fs::path &input) {
    auto set = read_volumes(dir);
    if (!set) {
        return fail(set.error());
    }
    auto bytes = join(*set);
    if (!bytes) {
        return fail(bytes.error());
    }
    auto m = parse(*bytes);
    if (!m) {
        return fail(m.error());
    }
    auto files = read_tree(input);
    if (!files) {
        return fail(files.error());
    }
    if (auto r = byte_exact(*files, *m, *bytes); !r) {
        return fail(r.error());
    }
    std::cout << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"vverify\",\"byte_exact\":"
                 "true,\"volumes\":"
              << set->volumes.size() << ",\"files\":" << files->size()
              << ",\"generations\":" << m->gens.size() << "}\n";
    return std::cout ? 0 : 1;
}

// Recovery with each single volume missing, against the input. Also reports how many files
// have data inside the missing volume (they cannot come back without a recovery record).
int cmd_vpartial(const fs::path &dir, const fs::path &input) {
    auto set = read_volumes(dir);
    if (!set) {
        return fail(set.error());
    }
    auto whole = join(*set);
    if (!whole) {
        return fail(whole.error());
    }
    auto m = parse(*whole);
    if (!m) {
        return fail(m.error());
    }
    auto files = read_tree(input);
    if (!files) {
        return fail(files.error());
    }
    const auto by_path = index_files(*files);
    std::cout << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"vpartial\",\"volumes\":"
              << set->volumes.size() << ",\"carry\":\"" << carry_names[set->carry_mode]
              << "\",\"redundancy\":\"" << redundancy_names[m->header.redundancy]
              << "\",\"input_files\":" << files->size() << ",\"missing\":[";
    bool first = true;
    for (const auto &[index, v] : set->volumes) {
        VolumeSet without = *set;
        without.volumes.erase(index);
        if (without.volumes.empty()) {
            continue;
        }
        auto a = assemble(without);
        if (!a) {
            std::cout << "]}\n";
            return fail(a.error());
        }
        auto r = recover_checked(a->first, by_path, &a->second);
        if (!r) {
            std::cout << "]}\n";
            return fail(r.error());
        }
        std::uint64_t touching = 0;
        const auto hits = [&](std::uint64_t off, std::uint64_t len) {
            return len != 0 && off < v.end() && off + len > v.start;
        };
        for (const auto &e : m->entries) {
            const bool hit = m->header.solid()
                                 ? hits(m->frames[e.frame].offset, m->frames[e.frame].stored)
                                 : std::ranges::any_of(e.blocks, [&](const Block &b) {
                                       return hits(b.offset, b.stored);
                                   });
            touching += hit ? 1 : 0;
        }
        std::cout << (first ? "" : ",") << "{\"volume\":" << index
                  << ",\"recovered_files\":" << r->files << ",\"recovered_bytes\":" << r->bytes
                  << ",\"files_with_data_in_volume\":" << touching
                  << ",\"from_trailer\":" << r->from_trailer
                  << ",\"from_records\":" << r->from_records << "}";
        first = false;
    }
    std::cout << "]}\n";
    return std::cout ? 0 : 1;
}

// Damage, prefix, truncation and recompute self-test on a real input split into two generations.
int cmd_selftest(const fs::path &input) {
    auto files = read_tree(input);
    if (!files || files->size() < 4) {
        return fail(files ? bad("selftest needs at least 4 files") : files.error());
    }
    const auto split = static_cast<std::ptrdiff_t>(files->size() * 3 / 4);
    const std::vector<InputFile> first(files->begin(), files->begin() + split);
    const std::vector<InputFile> second(files->begin() + split, files->end());
    const auto by_path = index_files(*files);
    Plan plan;
    plan.rule = 0;
    plan.k = 3;
    plan.d = {2, 1, 0};
    plan.t = {1, 0, 0};
    plan = canonical(plan);
    Plan plan_b; // a different Seed for the second generation (queue variant B)
    plan_b.rule = 2;
    plan_b.k = 2;
    plan_b.d = {1, 1};
    plan_b = canonical(plan_b);
    // The append command compares only new source files, but must still decode and CRC-check
    // old payloads. A subset comparator that simply skips old files would accept this damage.
    {
        const auto plain_plan = canonical(Plan{});
        auto packed = pack_bytes("seed", plain_plan, first, red_off, min_checkpoint_bytes);
        if (!packed) {
            return fail(packed.error());
        }
        auto old_model = parse(packed->bytes);
        if (!old_model) {
            return fail(old_model.error());
        }
        const auto file = std::ranges::find_if(old_model->entries,
                                               [](const Entry &e) { return !e.blocks.empty(); });
        if (file == old_model->entries.end()) {
            return fail(bad("selftest: no old payload for subset verification"));
        }
        auto damaged = std::move(packed->bytes);
        damaged[static_cast<std::size_t>(file->blocks.front().offset)] ^= std::byte{1};
        auto grown = append_bytes(damaged, second, "segment", std::nullopt);
        if (!grown) {
            return fail(grown.error());
        }
        auto model = parse(*grown);
        if (!model || byte_exact(second, *model, *grown, false)) {
            return fail(bad("selftest: subset comparison accepted corrupt old payload"));
        }
    }
    std::uint64_t checks = 0, tried = 0, rejected = 0, stale_checked = 0, cut_checks = 0;
    constexpr std::uint32_t cpb = min_checkpoint_bytes;
    for (const auto *mode : {"seed", "explicit", "solid"}) {
        for (std::uint32_t red = red_off; red <= red_file; ++red) {
            std::vector<std::string> hows{"segment", "plan"};
            if (std::string{mode} == "solid") {
                hows.emplace_back("regroup");
            }
            for (const auto &hw : hows) {
                auto packed = pack_bytes(mode, plan, first, red, cpb);
                if (!packed) {
                    return fail(packed.error());
                }
                const auto &old = packed->bytes;
                auto grown = append_bytes(old, second, hw == "regroup" ? "regroup" : "segment",
                                          hw == "plan" ? std::optional{plan_b} : std::nullopt);
                if (!grown) {
                    return fail(grown.error());
                }
                const auto &good = *grown;
                auto m = parse(good);
                const bool fresh = hw == "regroup";
                if (!m || !byte_exact(*files, *m, good) || m->gens.size() != (fresh ? 1U : 2U) ||
                    m->header.redundancy != red) {
                    return fail(bad("selftest: grown container does not restore every file"));
                }
                const bool prefix = std::equal(old.begin(), old.end(), good.begin());
                if (prefix == fresh) {
                    return fail(bad("selftest: prefix property"));
                }
                if (hw == "plan" && m->gens[1].body == m->gens[0].body) {
                    return fail(bad("selftest: second generation did not get its own record"));
                }
                if (append_bytes(good, second, "segment", std::nullopt)) {
                    return fail(bad("selftest: duplicate append accepted"));
                }
                checks += 4;
                // Bit flips: a superseded trailer is never read again (damage there must leave
                // the container restoring correctly); damage anywhere else must be refused.
                std::size_t stale_begin = good.size(), stale_end = good.size();
                if (prefix) {
                    stale_begin = static_cast<std::size_t>(parse(old)->trailer_offset);
                    stale_end = old.size();
                }
                std::vector<std::size_t> offsets{0,
                                                 8,
                                                 12,
                                                 16,
                                                 20,
                                                 24,
                                                 28,
                                                 header_bytes,
                                                 good.size() / 2,
                                                 good.size() - 1,
                                                 good.size() - 9,
                                                 good.size() - 17};
                for (std::size_t at = 33; at < good.size(); at += good.size() / 40 + 1) {
                    offsets.push_back(at);
                }
                for (const auto &g : m->gens) { // every generation record
                    offsets.push_back(static_cast<std::size_t>(g.record_offset) + 3);
                    offsets.push_back(static_cast<std::size_t>(g.record_offset) + record_overhead +
                                      g.body.size() / 2);
                }
                if (stale_end > stale_begin) {
                    offsets.push_back(stale_begin);
                    offsets.push_back(stale_end - 1);
                }
                const auto accepted = [&](std::span<const std::byte> bytes) {
                    auto c = parse(bytes);
                    return c && byte_exact(*files, *c, bytes).has_value();
                };
                for (const auto at : offsets) {
                    auto copy = good;
                    copy[at] ^= std::byte{0x5a};
                    if (at >= stale_begin && at < stale_end) {
                        ++stale_checked;
                        if (!accepted(copy)) {
                            return fail(bad(
                                "selftest: damage in a superseded trailer broke the container"));
                        }
                        continue;
                    }
                    ++tried;
                    rejected += accepted(copy) ? 0 : 1;
                }
                for (const auto keep :
                     {std::size_t{0}, header_bytes, good.size() / 3, good.size() - 1}) {
                    ++tried;
                    rejected += accepted(std::span{good}.first(keep)) ? 0 : 1;
                }
                // Truncation: recovery never yields a wrong file, never loses files as more bytes
                // arrive, and with redundancy records gets everything once only the footer is
                // missing. Without them, the superseded trailer still yields generation 0.
                std::uint64_t prev = 0;
                for (int pct = 0; pct <= 100; pct += 10) {
                    const auto keep = pct == 100
                                          ? good.size() - 1
                                          : good.size() * static_cast<std::size_t>(pct) / 100;
                    auto r = recover_checked(std::span{good}.first(keep), by_path);
                    if (!r || r->files < prev) {
                        return fail(r ? bad("selftest: recovery shrank with more bytes")
                                      : r.error());
                    }
                    prev = r->files;
                    ++cut_checks;
                }
                const auto expect_last = red != red_off ? files->size()
                                         : prefix       ? first.size()
                                                        : 0U;
                if (prev != expect_last) {
                    return fail(bad("selftest: recovery without the footer is incomplete"));
                }
                // A damaged byte in the middle of data or records: recovery still works and
                // returns only correct files.
                auto damaged = good;
                damaged[good.size() / 2] ^= std::byte{0x5a};
                if (!recover_checked(damaged, by_path)) {
                    return fail(bad("selftest: recovery failed on a damaged container"));
                }
                ++cut_checks;
            }
        }
    }
    // Volumes: any damaged header or carry byte is refused; damaged data is caught when the
    // joined container is read; a set round trips and joins back to the same bytes.
    std::uint64_t volume_tried = 0, volume_rejected = 0;
    {
        auto packed = pack_bytes("seed", plan, *files, red_file, cpb);
        if (!packed) {
            return fail(packed.error());
        }
        auto m = parse(packed->bytes);
        auto vols = m ? make_volumes(packed->bytes, *m, 0, 0, min_volume_bytes, carry_dicts, 0)
                      : std::unexpected(m.error());
        if (!vols || vols->size() < 2) {
            return fail(bad("selftest: expected several volumes"));
        }
        VolumeSet set;
        set.id = vols->front().id;
        set.nominal = min_volume_bytes;
        set.carry_mode = carry_dicts;
        for (auto &v : *vols) {
            auto file = volume_file(v);
            auto again = parse_volume(file);
            if (!again || volume_file(*again) != file) {
                return fail(bad("selftest: volume does not round trip"));
            }
            const auto head = file.size() - v.data.size();
            for (const auto at : {std::size_t{0}, std::size_t{9}, std::size_t{20}, std::size_t{30},
                                  std::size_t{50}, volume_fixed, head / 2, head - 1}) {
                auto copy = file;
                copy[at] ^= std::byte{0x5a};
                ++volume_tried;
                volume_rejected += parse_volume(copy) ? 0 : 1;
            }
            set.volumes.emplace(v.index, std::move(*again));
        }
        auto joined = join(set);
        if (!joined || *joined != packed->bytes) {
            return fail(bad("selftest: volumes do not join back"));
        }
        auto bent = set;
        bent.volumes.begin()->second.data.back() ^= std::byte{0x5a};
        ++volume_tried;
        auto bj = join(bent);
        auto bm = bj ? parse(*bj) : std::unexpected(bj.error());
        volume_rejected += bm && byte_exact(*files, *bm, *bj) ? 0 : 1;
    }
    tried += volume_tried;
    rejected += volume_rejected;
    std::cout << "{\"schema\":\"seedarc.append-study.v4.r1\",\"mode\":\"selftest\",\"checks\":"
              << checks << ",\"volume_damage_tried\":" << volume_tried
              << ",\"damaged_tried\":" << tried << ",\"damaged_rejected\":" << rejected
              << ",\"superseded_trailer_bytes_checked_inert\":" << stale_checked
              << ",\"recovery_checks\":" << cut_checks << "}\n";
    return rejected == tried ? 0 : 1;
}

// Compare encoded frames, independently of offsets and representation metadata.
bool same_solid_payload(const Model &a, std::span<const std::byte> ab, const Model &b,
                        std::span<const std::byte> bb) {
    if (!a.header.solid() || !b.header.solid() || a.frames.size() != b.frames.size() ||
        a.entries.size() != b.entries.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.entries.size(); ++i) {
        const auto &x = a.entries[i], &y = b.entries[i];
        if (x.path != y.path || x.size != y.size || x.gen != y.gen || x.group != y.group ||
            x.frame != y.frame || x.frame_offset != y.frame_offset || x.file_crc != y.file_crc) {
            return false;
        }
    }
    for (std::size_t i = 0; i < a.frames.size(); ++i) {
        const auto &x = a.frames[i], &y = b.frames[i];
        if (x.gen != y.gen || x.group != y.group || x.raw != y.raw || x.stored != y.stored ||
            !std::ranges::equal(
                ab.subspan(static_cast<std::size_t>(x.offset), static_cast<std::size_t>(x.stored)),
                bb.subspan(static_cast<std::size_t>(y.offset),
                           static_cast<std::size_t>(y.stored)))) {
            return false;
        }
    }
    return true;
}

int cmd_payload_compare(const fs::path &left, const fs::path &right) {
    auto a = read_file(left), b = read_file(right);
    if (!a || !b) {
        return fail(!a ? a.error() : b.error());
    }
    auto am = parse(*a), bm = parse(*b);
    if (!am || !bm) {
        return fail(!am ? am.error() : bm.error());
    }
    const auto equal = same_solid_payload(*am, *a, *bm, *b);
    std::uint64_t data = 0;
    for (const auto &f : am->frames) {
        data += f.stored;
    }
    std::cout << "{\"schema\":\"seedarc.solid-payload-compare.r1\",\"equal\":"
              << (equal ? "true" : "false") << ",\"frames\":" << am->frames.size()
              << ",\"payload_bytes\":" << data << ",\"left_container_bytes\":" << a->size()
              << ",\"right_container_bytes\":" << b->size() << "}\n";
    return equal ? 0 : 1;
}

int cmd_solid_selftest(const fs::path &input) {
    auto files = read_tree(input);
    if (!files || files->size() < 4) {
        return fail(files ? bad("solid selftest needs four files") : files.error());
    }
    std::uint64_t checks = 0;
    for (auto bits : {0U, 6U, 11U, 31U}) {
        auto plan = decode_solid_seed(bits);
        if (!plan || encode_solid_seed(*plan) != bits ||
            decode_solid_explicit(encode_solid_explicit(*plan)) != plan) {
            return fail(bad("solid mapping fixed vector failed"));
        }
        const auto half = files->size() / 2;
        std::vector<InputFile> initial(files->begin(),
                                       files->begin() + static_cast<std::ptrdiff_t>(half));
        std::vector<InputFile> added(files->begin() + static_cast<std::ptrdiff_t>(half),
                                     files->end());
        auto a = pack_bytes("seed-solid", *plan, initial, red_off, 0);
        auto b = pack_bytes("explicit-solid", *plan, initial, red_off, 0);
        auto legacy = pack_bytes("solid", *plan, initial, red_off, 0);
        if (!a || !b || !legacy) {
            return fail(bad("solid selftest pack failed"));
        }
        auto check_pair = [&](const std::vector<std::byte> &x, const std::vector<std::byte> &y,
                              const std::vector<InputFile> &original) {
            auto xm = parse(x), ym = parse(y);
            return xm && ym && byte_exact(original, *xm, x) && byte_exact(original, *ym, y) &&
                   same_solid_payload(*xm, x, *ym, y);
        };
        if (!check_pair(a->bytes, b->bytes, initial) ||
            !check_pair(a->bytes, legacy->bytes, initial)) {
            return fail(bad("solid pack changed the codec payload"));
        }
        auto again = pack_bytes("seed-solid", *plan, initial, red_off, 0);
        if (!again || again->bytes != a->bytes) {
            return fail(bad("solid pack is not deterministic"));
        }
        for (const auto &how : {"segment", "regroup"}) {
            auto x = append_bytes(a->bytes, added, how, std::nullopt);
            auto y = append_bytes(b->bytes, added, how, std::nullopt);
            if (!x || !y || !check_pair(*x, *y, *files)) {
                return fail(bad("solid append changed payload or roundtrip"));
            }
            if (std::string_view{how} == "segment" &&
                (x->size() < a->bytes.size() ||
                 !std::equal(a->bytes.begin(), a->bytes.end(), x->begin()))) {
                return fail(bad("solid append lost old prefix"));
            }
            auto repeated = append_bytes(a->bytes, added, how, std::nullopt);
            if (!repeated || *repeated != *x) {
                return fail(bad("solid append is not deterministic"));
            }
            ++checks;
        }
        const auto next = decode_solid_seed(bits == 6 ? 11U : 6U);
        auto x = append_bytes(a->bytes, added, "segment", next);
        auto y = append_bytes(b->bytes, added, "segment", next);
        if (!x || !y || !check_pair(*x, *y, *files)) {
            return fail(bad("solid new-generation plan mismatch"));
        }
        auto model = parse(a->bytes);
        auto body = gen_body(model->gens.front());
        body[16] = std::byte{99};
        if (parse_gen_body(body, model->header)) {
            return fail(bad("unknown solid seed revision accepted"));
        }
        body = gen_body(model->gens.front());
        body[20] = std::byte{32};
        if (parse_gen_body(body, model->header)) {
            return fail(bad("reserved solid seed bits accepted"));
        }
        auto invalid = a->bytes;
        invalid[8] = std::byte{4}; // v4 must still reject the combined seed+solid flags.
        if (parse(invalid)) {
            return fail(bad("v4 accepted the new feature flags"));
        }
        auto corrupt = a->bytes;
        corrupt[static_cast<std::size_t>(model->frames.front().offset)] ^= std::byte{1};
        if (auto parsed = parse(corrupt); parsed && byte_exact(initial, *parsed, corrupt)) {
            return fail(bad("corrupt solid frame accepted"));
        }
        ++checks;
    }
    for (auto invalid : {1U, 2U, 3U, 32U, 64U, UINT32_MAX}) {
        if (decode_solid_seed(invalid)) {
            return fail(bad("noncanonical solid seed accepted"));
        }
    }
    std::cout << "{\"schema\":\"seedarc.solid-selftest.r1\",\"checks\":" << checks
              << ",\"payload_equal\":true,\"deterministic\":true,\"strategy_revision\":2}\n";
    return 0;
}
