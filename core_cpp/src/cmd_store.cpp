#include "engine_internal.hpp"
#include "gdpmrc.hpp"
#include "schema_validator.hpp"
#include "sha256.hpp"
#include "zip_guard.hpp"
#include <algorithm>
#include <limits>
#include <sstream>
#if !defined(__EMSCRIPTEN__)
#include <mutex>
#include <thread>
#endif

namespace gdpm {

CommandResult cmd_store(const RequestContext& ctx) {
    JsonValue manifest = JsonValue::object();
    std::string mraw;
    if (read_file_text(ctx.project_root / "godot.json", mraw)) {
        try { manifest = parse_json(mraw); } catch (...) {}
    }
    fs::path store_root = resolve_store_dir(ctx.project_root, manifest, ctx.store_override);
    std::string perm_err;
    if (!is_store_permission_safe(store_root, perm_err)) {
        return CommandResult::fail(ctx.cmd, 5, "ERR_STORE_PERMISSION_UNSAFE", perm_err);
    }
    std::error_code ec;
    if (ctx.cmd == "store_status") {
        uint64_t obj_count = 0, total_bytes = 0, proj_count = 0;
        if (fs::exists(store_root / "files", ec)) {
            for (const auto& entry : fs::recursive_directory_iterator(store_root / "files", ec)) {
                std::error_code st_ec;
                auto st = fs::symlink_status(entry.path(), st_ec);
                if (st_ec || fs::is_symlink(st) || !fs::is_regular_file(st)) continue;
                ++obj_count;
                total_bytes += fs::file_size(entry.path(), st_ec);
            }
        }
        if (fs::exists(store_root / "projects", ec)) {
            for (const auto& entry : fs::directory_iterator(store_root / "projects", ec)) {
                std::error_code st_ec;
                auto st = fs::symlink_status(entry.path(), st_ec);
                if (!st_ec && !fs::is_symlink(st) && fs::is_regular_file(st) && entry.path().extension() == ".json") {
                    ++proj_count;
                }
            }
        }
        JsonValue d = JsonValue::object();
        d.as_object_mut()["store_root"] = store_root.string();
        d.as_object_mut()["objects"] = int64_t(obj_count);
        d.as_object_mut()["total_bytes"] = int64_t(total_bytes);
        d.as_object_mut()["registered_projects"] = int64_t(proj_count);
        return CommandResult::success(ctx.cmd, std::move(d));
    }
    if (ctx.cmd == "store_verify") {
        bool fast = ctx.req.get_bool("fast", false);
        bool quarantine = ctx.req.get_bool("quarantine", false);
        bool repair = ctx.req.get_bool("repair", false);
        std::vector<fs::path> blobs;
        std::vector<std::string> bad_list;
        if (fs::exists(store_root / "files", ec)) {
            for (const auto& entry : fs::recursive_directory_iterator(store_root / "files", ec)) {
                std::error_code st_ec;
                auto st = fs::symlink_status(entry.path(), st_ec);
                if (st_ec) continue;
                if (fs::is_symlink(st)) {
                    bad_list.push_back(entry.path().filename().string());
                    continue;
                }
                if (fs::is_regular_file(st)) blobs.push_back(entry.path());
            }
        }
        if (fast) {
            ctx.emit_progress("verify", 0, static_cast<uint64_t>(blobs.size()));
            std::string lock_raw;
            if (read_file_text(ctx.project_root / "godot-lock.json", lock_raw)) {
                try {
                    JsonValue lock_doc = parse_json(lock_raw);
                    if (lock_doc.is_object() && lock_doc.contains("packages") && lock_doc.at_or_null("packages").is_object()) {
                        for (const auto& [_, pkg_meta] : lock_doc.at_or_null("packages").as_object()) {
                            if (!pkg_meta.is_object() || !pkg_meta.contains("files") || !pkg_meta.at_or_null("files").is_object()) continue;
                            for (const auto& [__, fmeta] : pkg_meta.at_or_null("files").as_object()) {
                                std::string fsha = fmeta.get_string("sha256");
                                int64_t expected_size = fmeta.get_int("size", -1);
                                fs::path bp = cas_blob_path(store_root, fsha);
                                std::error_code fec;
                                auto bst = bp.empty() ? fs::file_status{} : fs::symlink_status(bp, fec);
                                if (bp.empty() || fec || fs::is_symlink(bst) || !fs::is_regular_file(bst)) {
                                    bad_list.push_back(fsha);
                                } else if (expected_size >= 0 && static_cast<int64_t>(fs::file_size(bp, fec)) != expected_size) {
                                    bad_list.push_back(fsha);
                                }
                            }
                        }
                    }
                } catch (...) {}
            }
            ctx.emit_progress("verify", static_cast<uint64_t>(blobs.size()), static_cast<uint64_t>(blobs.size()));
        } else if (!blobs.empty()) {
            ctx.emit_progress("verify", 0, static_cast<uint64_t>(blobs.size()));
#if defined(__EMSCRIPTEN__)
            for (const auto& bp : blobs) {
                std::string pdir = bp.parent_path().filename().string();
                std::string fname = bp.filename().string();
                std::string expected = pdir + fname;
                if (pdir.size() != 2 || fname.size() != 62 || !is_hex64(expected)) {
                    bad_list.push_back(expected);
                    continue;
                }
                bool ok_read = false;
                std::string actual = sha256_file(bp.string(), &ok_read);
                if (!ok_read || actual != expected) {
                    bad_list.push_back(expected);
                }
            }
#else
            unsigned int n_threads = std::min<unsigned int>(std::max<unsigned int>(1, std::thread::hardware_concurrency()), 8);
            n_threads = std::min<unsigned int>(n_threads, static_cast<unsigned int>(blobs.size()));
            std::atomic<size_t> next_idx{0};
            std::mutex bad_mu;
            std::vector<std::thread> workers;
            for (unsigned int t = 0; t < n_threads; ++t) {
                workers.emplace_back([&]() {
                    while (true) {
                        size_t i = next_idx.fetch_add(1);
                        if (i >= blobs.size()) break;
                        const auto& bp = blobs[i];
                        std::string pdir = bp.parent_path().filename().string();
                        std::string fname = bp.filename().string();
                        std::string expected = pdir + fname;
                        if (pdir.size() != 2 || fname.size() != 62 || !is_hex64(expected)) {
                            std::lock_guard<std::mutex> lk(bad_mu);
                            bad_list.push_back(expected);
                            continue;
                        }
                        bool ok_read = false;
                        std::string actual = sha256_file(bp.string(), &ok_read);
                        if (!ok_read || actual != expected) {
                            std::lock_guard<std::mutex> lk(bad_mu);
                            bad_list.push_back(expected);
                        }
                    }
                });
            }
            for (auto& w : workers) w.join();
#endif
            ctx.emit_progress("verify", static_cast<uint64_t>(blobs.size()), static_cast<uint64_t>(blobs.size()));
        }
        std::sort(bad_list.begin(), bad_list.end());
        bad_list.erase(std::unique(bad_list.begin(), bad_list.end()), bad_list.end());
        if (!bad_list.empty()) {
            std::set<std::string> bad_set(bad_list.begin(), bad_list.end());
            JsonValue quarantined = JsonValue::array();
            ScopedFileLock slock;
            if (quarantine || repair) {
                std::string slerr;
                if (!slock.lock(store_root / ".lock", slerr)) {
                    return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", slerr);
                }
                fs::path trees_dir = store_root / "trees";
                if (fs::exists(trees_dir, ec)) {
                    std::string rerr;
                    for (const auto& te : fs::directory_iterator(trees_dir, ec)) {
                        safe_remove_path(te.path(), rerr);
                    }
                }
                fs::path qdir = store_root / "quarantine";
                fs::create_directories(qdir, ec);
                for (const auto& bad_sha : bad_list) {
                    if (!is_hex64(bad_sha)) continue;
                    fs::path src_blob = cas_blob_path(store_root, bad_sha);
                    fs::path dst_q = qdir / bad_sha;
                    std::error_code qec;
                    if (!src_blob.empty() && fs::exists(fs::symlink_status(src_blob, qec))) {
#if !defined(_WIN32)
                        ::chmod(src_blob.c_str(), 0644);
#else
                        fs::permissions(src_blob, fs::perms::owner_write, fs::perm_options::add, qec);
#endif
                        fs::remove(dst_q, qec);
                        fs::rename(src_blob, dst_q, qec);
                        if (qec) {
                            qec.clear();
                            fs::copy_file(src_blob, dst_q, fs::copy_options::overwrite_existing, qec);
                            fs::remove(src_blob, qec);
                        }
                        quarantined.as_array_mut().push_back(bad_sha);
                    }
                }
            }
            int64_t repaired_count = 0;
            if (repair) {
                std::string lock_raw;
                if (read_file_text(ctx.project_root / "godot-lock.json", lock_raw)) {
                    try {
                        JsonValue lock_doc = parse_json(lock_raw);
                        GdpmRcConfig rc = GdpmRcConfig::load(ctx.project_root);
                        if (lock_doc.is_object() && lock_doc.contains("packages") && lock_doc.at_or_null("packages").is_object()) {
                            for (const auto& [pkg_id, pkg_meta] : lock_doc.at_or_null("packages").as_object()) {
                                if (!is_valid_pkg_id(pkg_id) || !pkg_meta.is_object()) continue;
                                if (!pkg_meta.contains("files") || !pkg_meta.at_or_null("files").is_object()) continue;
                                bool needs_repair = false;
                                for (const auto& [_, fmeta] : pkg_meta.at_or_null("files").as_object()) {
                                    if (bad_set.count(fmeta.get_string("sha256"))) {
                                        needs_repair = true;
                                        break;
                                    }
                                }
                                if (!needs_repair) continue;
                                std::string dl_url = pkg_meta.at_or_null("download").get_string("url");
                                std::string arch_sha = pkg_meta.at_or_null("download").get_string("archive_sha256");
                                std::string reg_alias = pkg_meta.at_or_null("resolved_from").get_string("registry");
                                std::string reg_url = pkg_meta.at_or_null("resolved_from").get_string("registry_url");
                                if (reg_url.empty()) {
                                    reg_alias = pkg_meta.at_or_null("resolved_from").get_string("bridge_registry");
                                    reg_url = pkg_meta.at_or_null("resolved_from").get_string("bridge_registry_url");
                                }
                                std::string src_kind = pkg_meta.get_string("source", "registry");
                                bool remote_origin = reg_url.empty()
                                    ? (src_kind != "local")
                                    : is_remote_origin_url(reg_url, rc.mirrors);
                                if (dl_url.empty() || (remote_origin && is_file_url(dl_url))) continue;
                                bool reg_m = false, dl_m = false;
                                std::string eff_reg = reg_url.empty() ? "" : rewrite_mirror_url(reg_url, rc.mirrors, reg_m);
                                std::string eff_dl = rewrite_mirror_url(dl_url, rc.mirrors, dl_m);
                                if (!eff_reg.empty() && extract_scheme_lower(eff_reg) == "https" &&
                                    extract_scheme_lower(eff_dl) == "http") {
                                    continue;
                                }
                                std::map<std::string, std::string> dl_hdrs;
                                std::string dl_ca;
                                if (src_kind == "github" && !rc.github_token.empty() &&
                                    extract_scheme_lower(eff_dl) == "https") {
                                    std::string dh = extract_host_only(eff_dl);
                                    if (dh == "github.com" || dh == "api.github.com" || dh == "codeload.github.com") {
                                        dl_hdrs["Authorization"] = "Bearer " + rc.github_token;
                                    }
                                } else if (!eff_reg.empty() &&
                                           extract_scheme_lower(eff_dl) == extract_scheme_lower(eff_reg) &&
                                           extract_host_port(eff_dl) == extract_host_port(eff_reg)) {
                                    if (auto it = rc.registry_tokens.find(reg_alias); it != rc.registry_tokens.end() && !it->second.empty()) {
                                        dl_hdrs["Authorization"] = "Bearer " + it->second;
                                    }
                                    if (auto cit = rc.registry_ca_bundles.find(reg_alias); cit != rc.registry_ca_bundles.end()) {
                                        dl_ca = cit->second;
                                    }
                                }
                                fs::path tmp_zip = ctx.project_root / ".godot_pm" / "tmp" / (pkg_id + ".repair.zip");
                                fs::create_directories(tmp_zip.parent_path(), ec);
                                auto dl_resp = http_get(dl_url, dl_hdrs, tmp_zip.string(), rc.mirrors, rc.request_timeout_sec, dl_ca, rc.max_retries);
                                if (!dl_resp.error.empty() || dl_resp.status_code != 200) {
                                    fs::remove(tmp_zip, ec);
                                    continue;
                                }
                                if (!arch_sha.empty() && dl_resp.file_sha256 != arch_sha) {
                                    fs::remove(tmp_zip, ec);
                                    continue;
                                }
                                std::vector<ZipEntry> entries;
                                std::string zerr;
                                if (read_and_audit_zip(tmp_zip.string(), entries, zerr)) {
                                    for (const auto& entry : entries) {
                                        std::string entry_sha = sha256_bytes(entry.data.data(), entry.data.size());
                                        if (bad_set.count(entry_sha)) {
                                            std::string out_sha, rerr;
                                            if (cas_ingest_bytes(store_root, entry.data, out_sha, rerr) && out_sha == entry_sha) {
                                                bad_set.erase(entry_sha);
                                                ++repaired_count;
                                            }
                                        }
                                    }
                                }
                                fs::remove(tmp_zip, ec);
                            }
                        }
                    } catch (...) {}
                }
                if (bad_set.empty()) {
                    ctx.emit_progress("done", static_cast<uint64_t>(blobs.size()), static_cast<uint64_t>(blobs.size()));
                    JsonValue d = JsonValue::object();
                    d.as_object_mut()["store_root"] = store_root.string();
                    d.as_object_mut()["checked"] = int64_t(blobs.size());
                    d.as_object_mut()["fast"] = fast;
                    d.as_object_mut()["corrupted"] = int64_t(0);
                    d.as_object_mut()["quarantined"] = std::move(quarantined);
                    d.as_object_mut()["repaired"] = repaired_count;
                    return CommandResult::success(ctx.cmd, std::move(d));
                }
            }
            JsonValue corrupted = JsonValue::array();
            for (const auto& b : bad_set) corrupted.as_array_mut().push_back(b);
            JsonValue err_ctx = JsonValue::object();
            err_ctx.as_object_mut()["corrupted"] = std::move(corrupted);
            if (quarantine || repair) err_ctx.as_object_mut()["quarantined"] = std::move(quarantined);
            if (repair) err_ctx.as_object_mut()["repaired"] = repaired_count;
            return CommandResult::fail(ctx.cmd, 5, "ERR_HASH_MISMATCH", "Corrupted CAS blobs detected", std::move(err_ctx));
        }
        ctx.emit_progress("done", static_cast<uint64_t>(blobs.size()), static_cast<uint64_t>(blobs.size()));
        JsonValue d = JsonValue::object();
        d.as_object_mut()["store_root"] = store_root.string();
        d.as_object_mut()["checked"] = int64_t(blobs.size());
        d.as_object_mut()["fast"] = fast;
        d.as_object_mut()["corrupted"] = int64_t(0);
        return CommandResult::success(ctx.cmd, std::move(d));
    }

    ScopedFileLock slock;
    std::string lerr;
    if (!slock.lock(store_root / ".lock", lerr)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", lerr);
    }
    int64_t max_age_days = std::max<int64_t>(0, ctx.req.get_int("max_age_days", 14));
    constexpr int64_t kMaxDays = std::numeric_limits<int64_t>::max() / 86400;
    int64_t clamped_days = std::min<int64_t>(max_age_days, kMaxDays);
    int64_t ttl_sec = ctx.force ? 0 : (clamped_days * 86400);
    constexpr int64_t kActiveWindowSec = 600;

    std::set<std::string> live_hashes, live_trees;
    if (fs::exists(store_root / "projects", ec)) {
        for (const auto& pe : fs::directory_iterator(store_root / "projects", ec)) {
            std::error_code st_ec;
            auto st = fs::symlink_status(pe.path(), st_ec);
            if (st_ec || fs::is_symlink(st) || !fs::is_regular_file(st)) continue;
            if (pe.path().extension() != ".json") continue;
            std::string praw;
            if (!read_file_text(pe.path(), praw)) {
                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED",
                    "Aborting prune: unreadable project reference file " + pe.path().string());
            }
            JsonValue pj;
            try {
                pj = parse_json(praw);
            } catch (const std::exception& e) {
                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED",
                    "Aborting prune: corrupt project reference file " + pe.path().string() + ": " + e.what());
            }
            if (!pj.is_object() || !pj.contains("lockfile") || !pj.at_or_null("lockfile").is_string() ||
                pj.get_string("lockfile").empty()) {
                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED",
                    "Aborting prune: invalid project reference schema in " + pe.path().string());
            }
            fs::path lf = pj.get_string("lockfile");
            std::error_code lf_ec;
            bool exists = fs::exists(lf, lf_ec);
            if (!lf_ec && !exists) {
                if (!ctx.dry_run) {
                    std::error_code rm_ec;
                    fs::remove(pe.path(), rm_ec);
                }
                continue;
            }
            if (pj.contains("referenced_hashes") && pj.at_or_null("referenced_hashes").is_array()) {
                for (const auto& h : pj.at_or_null("referenced_hashes").as_array()) {
                    if (h.is_string()) live_hashes.insert(h.as_string());
                }
            }
            if (pj.contains("referenced_trees") && pj.at_or_null("referenced_trees").is_array()) {
                for (const auto& t : pj.at_or_null("referenced_trees").as_array()) {
                    if (t.is_string()) live_trees.insert(t.as_string());
                }
            }
        }
    }
    uint64_t pruned = 0, pruned_trees = 0, pruned_tmp = 0, pruned_dlx = 0, retained_window = 0, retained_nlink = 0;
    auto remove_file_checked = [&](const fs::path& p) -> bool {
        if (ctx.dry_run) return true;
        std::error_code rm_ec;
#if defined(_WIN32)
        fs::permissions(p, fs::perms::owner_write, fs::perm_options::add, rm_ec);
        rm_ec.clear();
#endif
        return fs::remove(p, rm_ec) && !rm_ec;
    };
    if (fs::exists(store_root / "trees", ec)) {
        for (const auto& te : fs::directory_iterator(store_root / "trees", ec)) {
            std::string tname = te.path().filename().string();
            if (live_trees.count(tname)) continue;
            int64_t age = file_age_seconds(te.path());
            if (age < kActiveWindowSec || age < ttl_sec) { ++retained_window; continue; }
            std::string rerr;
            if (ctx.dry_run || safe_remove_path(te.path(), rerr)) ++pruned_trees;
        }
    }
    if (fs::exists(store_root / "files", ec)) {
        for (const auto& entry : fs::recursive_directory_iterator(store_root / "files", ec)) {
            std::error_code st_ec;
            auto st = fs::symlink_status(entry.path(), st_ec);
            if (st_ec || fs::is_symlink(st) || !fs::is_regular_file(st)) continue;
            std::string h = entry.path().parent_path().filename().string() + entry.path().filename().string();
            if (live_hashes.count(h)) continue;
            if (get_link_count(entry.path()) > 1) { ++retained_nlink; continue; }
            int64_t age = file_age_seconds(entry.path());
            if (age < kActiveWindowSec || age < ttl_sec) { ++retained_window; continue; }
            if (remove_file_checked(entry.path())) ++pruned;
        }
    }
    if (fs::exists(store_root / "tmp", ec)) {
        for (const auto& tmp_e : fs::directory_iterator(store_root / "tmp", ec)) {
            if (file_age_seconds(tmp_e.path()) >= kActiveWindowSec) {
                std::string rerr;
                if (ctx.dry_run || safe_remove_path(tmp_e.path(), rerr)) ++pruned_tmp;
            }
        }
    }
    fs::path dlx_cache = ctx.req.contains("cache_dir") && !ctx.req.get_string("cache_dir").empty()
        ? fs::path(ctx.req.get_string("cache_dir"))
        : (ctx.project_root / ".godot_pm" / "dlx_cache");
    if (fs::exists(dlx_cache, ec) && fs::is_directory(dlx_cache, ec)) {
        for (const auto& dlx_entry : fs::directory_iterator(dlx_cache, ec)) {
            std::error_code st_ec;
            auto st = fs::symlink_status(dlx_entry.path(), st_ec);
            if (st_ec || fs::is_symlink(st) || !fs::is_directory(st)) continue;
            int64_t age = file_age_seconds(dlx_entry.path());
            if (age < kActiveWindowSec || age < ttl_sec) { ++retained_window; continue; }
            std::string rerr;
            if (ctx.dry_run || safe_remove_path(dlx_entry.path(), rerr)) ++pruned_dlx;
        }
        if (!ctx.dry_run && pruned_dlx > 0) {
            fs::path fast_idx = dlx_cache / "fast_index.tsv";
            std::string raw_idx;
            if (read_file_text(fast_idx, raw_idx)) {
                ScopedFileLock dlock;
                std::string dlerr;
                if (dlock.lock(dlx_cache / ".lock", dlerr)) {
                    std::stringstream ss(raw_idx);
                    std::string line, out;
                    while (std::getline(ss, line)) {
                        if (line.empty()) continue;
                        std::vector<std::string> cols;
                        std::stringstream ls(line);
                        std::string cell;
                        while (std::getline(ls, cell, '\t')) cols.push_back(cell);
                        std::error_code fec;
                        if (cols.size() >= 3 && fs::exists(cols[2], fec)) {
                            out += line;
                            out.push_back('\n');
                        }
                    }
                    std::string werr;
                    write_file_atomic(fast_idx, out, werr);
                }
            }
        }
    }
    JsonValue d = JsonValue::object();
    d.as_object_mut()["pruned"] = int64_t(pruned);
    d.as_object_mut()["pruned_trees"] = int64_t(pruned_trees);
    d.as_object_mut()["pruned_tmp"] = int64_t(pruned_tmp);
    d.as_object_mut()["pruned_dlx"] = int64_t(pruned_dlx);
    d.as_object_mut()["retained_active_window"] = int64_t(retained_window);
    d.as_object_mut()["retained_nlink"] = int64_t(retained_nlink);
    d.as_object_mut()["dry_run"] = ctx.dry_run;
    return CommandResult::success(ctx.cmd, std::move(d));
}

}
