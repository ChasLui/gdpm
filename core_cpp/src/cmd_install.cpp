#include "engine_internal.hpp"
#include "gdpmrc.hpp"
#include "resolver.hpp"
#include "schema_validator.hpp"
#include "sha256.hpp"
#include "zip_guard.hpp"
#include <algorithm>
#include <set>

namespace gdpm {

namespace {

std::string build_remove_plan_hash(
    const JsonValue& plan,
    const RequestContext& ctx,
    const std::string& remove_pkg,
    const JsonValue& ejected
) {
    JsonValue hash_input = plan;
    hash_input.as_object_mut()["plan_mode"] = std::string("remove");
    hash_input.as_object_mut()["production"] = ctx.production;
    hash_input.as_object_mut()["pkg"] = remove_pkg;
    hash_input.as_object_mut()["ejected_sha256"] = sha256_string(dump_json_compact(ejected));
    hash_input.as_object_mut()["host_godot_version"] = ctx.host_godot_version;
    hash_input.as_object_mut()["host_engine_flavor"] = ctx.host_engine_flavor;
    return "sha256:" + sha256_string(dump_json_compact(hash_input));
}

std::string build_install_plan_hash(
    const JsonValue& plan,
    const RequestContext& ctx,
    const std::string& plan_mode,
    const JsonValue& ejected
) {
    JsonValue hash_input = plan;
    hash_input.as_object_mut()["plan_mode"] = plan_mode;
    hash_input.as_object_mut()["production"] = ctx.production;
    hash_input.as_object_mut()["ejected_sha256"] = sha256_string(dump_json_compact(ejected));
    hash_input.as_object_mut()["host_godot_version"] = ctx.host_godot_version;
    hash_input.as_object_mut()["host_engine_flavor"] = ctx.host_engine_flavor;
    return "sha256:" + sha256_string(dump_json_compact(hash_input));
}

JsonValue scan_plan_risk_summary(
    const fs::path& install_root,
    const std::map<std::string, ResolvedPackage>& packages
) {
    JsonValue risk_summary = JsonValue::object();
    risk_summary.as_object_mut()["tool_scripts"] = JsonValue::array();
    risk_summary.as_object_mut()["editor_plugins"] = JsonValue::array();
    risk_summary.as_object_mut()["gdextensions"] = JsonValue::array();
    risk_summary.as_object_mut()["executable_paths"] = JsonValue::array();
    risk_summary.as_object_mut()["requires_editor"] = false;

    for (const auto& [pid, rp] : packages) {
        for (const auto& ep : rp.executable_paths) {
            risk_summary.as_object_mut()["executable_paths"].as_array_mut().push_back(pid + "/" + ep);
        }
        if (rp.requires_editor) risk_summary.as_object_mut()["requires_editor"] = true;
    }
    std::error_code rec;
    if (fs::exists(install_root, rec)) {
        for (const auto& fe : fs::recursive_directory_iterator(install_root, rec)) {
            if (!fe.is_regular_file(rec)) continue;
            auto rel = fs::relative(fe.path(), install_root, rec).generic_string();
            if (fe.path().extension() == ".gdextension") {
                risk_summary.as_object_mut()["gdextensions"].as_array_mut().push_back(rel);
            } else if (fe.path().extension() == ".gd") {
                std::string src_txt;
                if (read_file_text(fe.path(), src_txt)) {
                    if (src_txt.find("@tool") != std::string::npos) {
                        risk_summary.as_object_mut()["tool_scripts"].as_array_mut().push_back(rel);
                    }
                    if (src_txt.find("extends EditorPlugin") != std::string::npos) {
                        risk_summary.as_object_mut()["editor_plugins"].as_array_mut().push_back(rel);
                    }
                }
            }
        }
    }
    return risk_summary;
}

}

CommandResult cmd_install_or_plan(const RequestContext& ctx) {
    bool is_ci = (ctx.cmd == "ci-install") || ctx.req.get_bool("frozen_lockfile", false);
    bool is_plan = (ctx.cmd == "plan") || ctx.dry_run;
    std::string plan_mode = ctx.req.get_string("mode", "install");
    bool is_update = (ctx.cmd == "update") || (is_plan && plan_mode == "update");
    std::string expected_plan_hash = ctx.req.get_string("expected_plan_hash", "");

    JsonValue manifest;
    std::string merr;
    if (!load_validated_manifest(ctx.project_root, manifest, merr)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", merr);
    }

    fs::path install_root;
    std::string ir_err;
    if (!resolve_install_root_safe(ctx.project_root, manifest, install_root, ir_err)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", ir_err);
    }
    std::string ir_rel = manifest.get_string("install_root", "res://addons");
    if (!ir_rel.empty() && ir_rel.back() == '/') ir_rel.pop_back();

    if (is_plan && plan_mode == "remove") {
        std::string remove_pkg = ctx.req.get_string("pkg", "");
        if (!is_valid_pkg_id(remove_pkg)) {
            return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Invalid package id for remove plan");
        }
        std::string mhash = compute_manifest_hash(manifest);
        JsonValue ejected = JsonValue::object();
        std::string eraw;
        if (read_file_text(ctx.project_root / ".godot_pm" / "ejected.json", eraw)) {
            try { ejected = parse_json(eraw); } catch (...) {}
        }
        std::error_code rec;
        JsonValue plan_ops = JsonValue::array();
        JsonValue op = JsonValue::object();
        op.as_object_mut()["action"] = std::string("remove");
        op.as_object_mut()["pkg_id"] = remove_pkg;
        op.as_object_mut()["installed"] = fs::exists(fs::symlink_status(install_root / remove_pkg, rec));
        plan_ops.as_array_mut().push_back(std::move(op));
        JsonValue risk_summary = JsonValue::object();
        risk_summary.as_object_mut()["tool_scripts"] = JsonValue::array();
        risk_summary.as_object_mut()["editor_plugins"] = JsonValue::array();
        risk_summary.as_object_mut()["gdextensions"] = JsonValue::array();
        risk_summary.as_object_mut()["executable_paths"] = JsonValue::array();
        risk_summary.as_object_mut()["requires_editor"] = false;
        JsonValue plan = JsonValue::object();
        plan.as_object_mut()["manifest_hash"] = mhash;
        plan.as_object_mut()["operations"] = std::move(plan_ops);
        plan.as_object_mut()["risk_summary"] = std::move(risk_summary);
        plan.as_object_mut()["plan_hash"] = build_remove_plan_hash(plan, ctx, remove_pkg, ejected);
        return CommandResult::success(ctx.cmd, std::move(plan));
    }

    if (is_plan && plan_mode != "install" && plan_mode != "update") {
        return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Invalid plan mode: " + plan_mode);
    }

    std::string req_flavor = manifest.get_string("engine_flavor", "any");
    if (req_flavor != "any" && req_flavor != ctx.host_engine_flavor) {
        return CommandResult::fail(ctx.cmd, 3, "ERR_ENGINE_FLAVOR_MISMATCH",
            "Project requires engine_flavor='" + req_flavor + "' but host is '" + ctx.host_engine_flavor + "'");
    }

    ScopedFileLock proj_lock;
    std::string lerr;
    ensure_gdignore(ctx.project_root / ".godot_pm");
    if (!is_plan && !ctx.already_locked) {
        if (!proj_lock.lock(ctx.project_root / ".godot_pm" / "project.lock", lerr)) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", lerr);
        }
    }

    fs::path store_root = resolve_store_dir(ctx.project_root, manifest, ctx.store_override);
    std::string perm_err;
    if (!is_plan && !is_store_permission_safe(store_root, perm_err)) {
        return CommandResult::fail(ctx.cmd, 5, "ERR_STORE_PERMISSION_UNSAFE", perm_err);
    }
    std::string import_method = ctx.req.get_string("import_method", manifest.get_string("import_method", "auto"));
    std::vector<std::string> warnings;
    if (!is_plan) run_startup_crash_recovery(ctx.project_root, install_root, warnings);

    std::string mhash = compute_manifest_hash(manifest);
    JsonValue existing_lock = JsonValue::object();
    bool has_lock = false;
    std::string lraw;
    if (read_file_text(ctx.project_root / "godot-lock.json", lraw)) {
        try { existing_lock = parse_json(lraw); has_lock = true; } catch (...) {}
    }
    if (has_lock && existing_lock.get_int("lockfile_version", 1) > 1) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_LOCKFILE_UNSUPPORTED",
            "Unsupported lockfile_version=" + std::to_string(existing_lock.get_int("lockfile_version")) + "; upgrade gdpm");
    }

    if (is_ci) {
        if (!has_lock) {
            return CommandResult::fail(ctx.cmd, 7, "ERR_LOCKFILE_DRIFT", "ci-install requires godot-lock.json");
        }
        if (existing_lock.get_string("manifest_hash") != mhash) {
            JsonValue rem = JsonValue::array();
            rem.as_array_mut().push_back(make_remediation("run_install", "Run gdpm install locally to update godot-lock.json", "gdpm install", false));
            return CommandResult::fail(ctx.cmd, 7, "ERR_LOCKFILE_DRIFT",
                "manifest_hash mismatch between godot.json and godot-lock.json", JsonValue::object(), std::move(rem));
        }
    }

    JsonValue ejected = JsonValue::object();
    std::string eraw;
    if (read_file_text(ctx.project_root / ".godot_pm" / "ejected.json", eraw)) {
        try { ejected = parse_json(eraw); } catch (...) {}
    }
    JsonValue prev_state = JsonValue::object();
    std::string sraw;
    bool has_prev_state = false;
    if (read_file_text(ctx.project_root / ".godot_pm" / "install-state.json", sraw)) {
        try { prev_state = parse_json(sraw); has_prev_state = true; } catch (...) {}
    }

    if (!is_plan && !is_update && !ctx.force && expected_plan_hash.empty() &&
        warnings.empty() && has_prev_state && has_lock &&
        prev_state.get_string("manifest_hash") == mhash &&
        prev_state.get_bool("production_mode") == ctx.production &&
        prev_state.get_string("import_method") == import_method) {
        bool all_intact = true;
        std::error_code ec;
        int64_t skipped = 0;
        const auto& managed = prev_state.at_or_null("managed_packages").as_array();
        for (const auto& mp : managed) {
            std::string pid = mp.as_string();
            if (!fs::exists(fs::symlink_status(install_root / pid, ec))) { all_intact = false; break; }
            ++skipped;
        }
        if (all_intact && skipped > 0) {
            JsonValue d = JsonValue::object();
            d.as_object_mut()["installed"] = int64_t(0);
            d.as_object_mut()["skipped_up_to_date"] = skipped;
            d.as_object_mut()["cas_hits"] = int64_t(0);
            d.as_object_mut()["downloaded"] = int64_t(0);
            d.as_object_mut()["manifest_hash"] = mhash;
            return CommandResult::success(ctx.cmd, std::move(d), std::move(warnings));
        }
    }

    GdpmRcConfig rc = GdpmRcConfig::load(ctx.project_root);
    FlatResolver resolver(
        ctx.host_godot_version, ctx.host_engine_flavor,
        rc.mirrors, rc.github_token, rc.registry_tokens,
        rc.request_timeout_sec, rc.registry_ca_bundles, rc.max_retries,
        (ctx.project_root / ".godot_pm" / "http_cache").string()
    );
    std::set<std::string> update_targets;
    if (is_update && ctx.req.contains("packages") && ctx.req.at_or_null("packages").is_array()) {
        for (const auto& item : ctx.req.at_or_null("packages").as_array()) {
            if (item.is_string() && !item.as_string().empty()) update_targets.insert(item.as_string());
        }
    }
    ctx.emit_progress("resolve", 0, 1);
    auto rres = resolver.resolve(ctx.project_root, manifest, existing_lock, !is_update, ctx.offline || is_ci, update_targets);
    ctx.emit_progress("resolve", 1, 1);
    if (!rres.ok) {
        return CommandResult::fail(ctx.cmd, rres.exit_code, rres.error_code, rres.error_message,
                                   std::move(rres.error_context), std::move(rres.remediation));
    }
    for (const auto& w : rres.warnings) warnings.push_back(w);

    JsonValue new_lock = JsonValue::object();
    auto& lo = new_lock.as_object_mut();
    lo["lockfile_version"] = int64_t(1);
    lo["gdpm_version"] = std::string(kGdpmVersion);
    lo["godot_version_constraint"] = manifest.get_string("godot_version", ">=4.7.0 <5.0.0");
    lo["manifest_hash"] = mhash;
    lo["root_dependencies"] = JsonValue::object();
    lo["packages"] = JsonValue::object();

    for (const char* field : {"dependencies", "dev_dependencies"}) {
        if (manifest.contains(field) && manifest.at_or_null(field).is_object()) {
            for (const auto& [k, v] : manifest.at_or_null(field).as_object()) {
                if (v.get_string("source", "registry") == "local") {
                    lo["root_dependencies"].as_object_mut()[k] = "local:" + v.get_string("path");
                } else {
                    lo["root_dependencies"].as_object_mut()[k] = v.get_string("version");
                }
            }
        }
    }

    auto is_cas_fast_ready = [&](const std::string& pkg_id, const ResolvedPackage& rp, JsonValue& out_locked, bool& out_tampered, std::string& out_err) -> bool {
        out_tampered = false;
        if (!has_lock || !existing_lock.at_or_null("packages").contains(pkg_id)) return false;
        out_locked = existing_lock.at_or_null("packages").at_or_null(pkg_id);
        if (out_locked.get_string("version") != rp.version ||
            !out_locked.contains("files") || !out_locked.at_or_null("files").is_object()) {
            return false;
        }
        std::error_code ec;
        for (const auto& [rel, fmeta] : out_locked.at_or_null("files").as_object()) {
            std::string perr;
            std::string fsha = fmeta.get_string("sha256");
            if (!validate_safe_rel_path(rel, perr) || !is_hex64(fsha)) {
                out_tampered = true;
                out_err = "Tampered lockfile entry in '" + pkg_id + "': unsafe path or sha256";
                return false;
            }
            if (!fs::exists(cas_blob_path(store_root, fsha), ec)) {
                return false;
            }
        }
        return true;
    };

    if (is_plan || !expected_plan_hash.empty()) {
        JsonValue plan_ops = JsonValue::array();
        for (const auto& [pkg_id, rp] : rres.packages) {
            if (ctx.production && rp.is_dev) continue;
            if (rp.source == "local") {
                JsonValue op = JsonValue::object();
                op.as_object_mut()["action"] = std::string("add");
                op.as_object_mut()["pkg_id"] = pkg_id;
                op.as_object_mut()["version"] = std::string("0.0.0-local");
                op.as_object_mut()["source"] = std::string("local");
                plan_ops.as_array_mut().push_back(std::move(op));
            } else {
                JsonValue locked_entry;
                bool tampered = false;
                std::string terr;
                bool cas_fast = is_cas_fast_ready(pkg_id, rp, locked_entry, tampered, terr);
                if (tampered) {
                    return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", terr);
                }
                JsonValue op = JsonValue::object();
                op.as_object_mut()["action"] = std::string(cas_fast ? "keep" : "add");
                op.as_object_mut()["pkg_id"] = pkg_id;
                op.as_object_mut()["version"] = rp.version;
                op.as_object_mut()["source"] = rp.source;
                plan_ops.as_array_mut().push_back(std::move(op));
            }
        }
        JsonValue plan = JsonValue::object();
        plan.as_object_mut()["manifest_hash"] = mhash;
        plan.as_object_mut()["operations"] = std::move(plan_ops);
        plan.as_object_mut()["risk_summary"] = scan_plan_risk_summary(install_root, rres.packages);
        std::string computed_mode = is_update ? "update" : "install";
        std::string live_ph = build_install_plan_hash(plan, ctx, computed_mode, ejected);
        if (!expected_plan_hash.empty() && live_ph != expected_plan_hash) {
            return CommandResult::fail(ctx.cmd, 7, "ERR_LOCKFILE_DRIFT", "State drifted since gdpm_plan; re-run gdpm_plan");
        }
        if (is_plan) {
            plan.as_object_mut()["plan_hash"] = live_ph;
            return CommandResult::success(ctx.cmd, std::move(plan), std::move(warnings));
        }
    }

    ScopedFileLock store_lock;
    std::string slerr;
    if (!store_lock.lock(store_root / ".lock", slerr)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", slerr);
    }

    std::vector<std::string> all_cas_hashes;
    std::vector<std::string> all_cas_trees;
    std::set<std::string> target_managed;
    int64_t installed_count = 0, cas_hits = 0, downloaded_count = 0, skipped_ejected = 0;
    uint64_t total_pkgs = static_cast<uint64_t>(rres.packages.size());
    uint64_t processed_pkgs = 0;

    for (const auto& [pkg_id, rp] : rres.packages) {
        ctx.emit_progress("install", processed_pkgs, total_pkgs);
        ++processed_pkgs;
        if (ctx.is_cancelled()) return CommandResult::fail(ctx.cmd, 130, "ERR_CANCELLED", "Cancelled");
        if (ctx.production && rp.is_dev) continue;
        target_managed.insert(pkg_id);

        if (!ctx.force && ejected.contains(pkg_id)) {
            warnings.push_back("SKIP (ejected): preserving local edits in '" + pkg_id + "'");
            ++skipped_ejected;
            if (has_lock && existing_lock.at_or_null("packages").contains(pkg_id)) {
                lo["packages"].as_object_mut()[pkg_id] = existing_lock.at_or_null("packages").at_or_null(pkg_id);
            }
            continue;
        }

        if (rp.source == "local") {
            JsonValue lp = JsonValue::object();
            lp.as_object_mut()["source"] = std::string("local");
            lp.as_object_mut()["version"] = std::string("0.0.0-local");
            lp.as_object_mut()["local_path"] = rp.local_path;
            lp.as_object_mut()["link"] = rp.link;
            lp.as_object_mut()["auto_enable"] = rp.auto_enable;
            lp.as_object_mut()["dependencies"] = rp.dependencies;
            if (rp.is_dev) lp.as_object_mut()["dev"] = true;
            lo["packages"].as_object_mut()[pkg_id] = std::move(lp);

            fs::path dst = install_root / pkg_id;
            std::string rerr;
            if (!safe_remove_path(dst, rerr)) return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
            std::error_code ec;
            fs::create_directories(install_root, ec);
            if (rp.link) fs::create_directory_symlink(rp.abs_local_path, dst, ec);
            else fs::copy(rp.abs_local_path, dst, fs::copy_options::recursive, ec);
            if (ec) return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", ec.message());
            if (rp.auto_enable && fs::exists(dst / "plugin.cfg", ec)) {
                sync_project_godot_plugin(ctx.project_root, ir_rel + "/" + pkg_id + "/plugin.cfg", true);
            }
            ++installed_count;
            continue;
        }

        JsonValue locked_entry;
        bool tampered = false;
        std::string terr;
        bool cas_fast = is_cas_fast_ready(pkg_id, rp, locked_entry, tampered, terr);
        if (tampered) {
            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", terr);
        }

        if (cas_fast) {
            locked_entry.as_object_mut()["auto_enable"] = rp.auto_enable;
            if (rp.is_dev) locked_entry.as_object_mut()["dev"] = true;
            else locked_entry.as_object_mut().erase("dev");
            lo["packages"].as_object_mut()[pkg_id] = locked_entry;
            fs::path staging = ctx.project_root / ".godot_pm" / "staging" / (pkg_id + "_nonce_1");
            fs::path backup = ctx.project_root / ".godot_pm" / "backup" / (pkg_id + "_nonce_1");
            std::string rerr;
            safe_remove_path(staging, rerr);
            std::error_code ec;
            const auto& files_obj = locked_entry.at_or_null("files").as_object();
            std::map<std::string, std::string> rel_to_sha;
            std::set<std::string> exec_rels;
            for (const auto& [rel, fmeta] : files_obj) {
                std::string fsha = fmeta.get_string("sha256");
                all_cas_hashes.push_back(fsha);
                rel_to_sha[rel] = fsha;
                if (fmeta.get_bool("executable", false)) exec_rels.insert(rel);
            }
            std::string tree_sha = sha256_string(dump_json_compact(locked_entry.at_or_null("files")));
            bool used_tree = false;
            if (import_method == "auto" || import_method == "clone") {
                used_tree = materialize_tree_clone(store_root, tree_sha, rel_to_sha, staging, rerr, exec_rels);
                if (used_tree) all_cas_trees.push_back(tree_sha);
            }
            if (!used_tree) {
                fs::create_directories(staging, ec);
                for (const auto& [rel, fmeta] : files_obj) {
                    std::string used;
                    if (!materialize_blob(cas_blob_path(store_root, fmeta.get_string("sha256")), staging / rel, import_method,
                                          fmeta.get_bool("executable"), used, rerr)) {
                        safe_remove_path(staging, rerr);
                        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
                    }
                }
            }
            synthesize_missing_uids(staging, pkg_id, locked_entry.at_or_null("files"));
            fs::path dest = install_root / pkg_id;
            if (!atomic_swap_directory(staging, dest, backup, rerr)) {
                safe_remove_path(staging, rerr);
                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
            }
            if (rp.auto_enable && fs::exists(dest / "plugin.cfg", ec)) {
                sync_project_godot_plugin(ctx.project_root, ir_rel + "/" + pkg_id + "/plugin.cfg", true);
            }
            ++cas_hits;
            ++installed_count;
            continue;
        }

        if (ctx.offline) {
            return CommandResult::fail(ctx.cmd, 4, "ERR_NETWORK_TIMEOUT",
                "Offline mode enabled and package '" + pkg_id + "' not fully cached in CAS");
        }

        bool remote_origin = rp.registry_url.empty()
            ? (rp.source != "local")
            : is_remote_origin_url(rp.registry_url, rc.mirrors);
        if (remote_origin && is_file_url(rp.download_url)) {
            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
                "Remote source attempted local file:// archive download for '" + pkg_id + "'");
        }

        std::string safe_ver_file = rp.version;
        std::replace(safe_ver_file.begin(), safe_ver_file.end(), '/', '_');
        fs::path dl_tmp = ctx.project_root / ".godot_pm" / "tmp" / (pkg_id + "-" + safe_ver_file + ".zip");
        std::error_code ec;
        fs::create_directories(dl_tmp.parent_path(), ec);
        std::map<std::string, std::string> dl_hdrs;
        if (rp.source == "github" && !rc.github_token.empty()) {
            dl_hdrs["Authorization"] = "Bearer " + rc.github_token;
        } else if (rp.source == "registry") {
            if (auto it = rc.registry_tokens.find(rp.registry_alias); it != rc.registry_tokens.end() && !it->second.empty()) {
                dl_hdrs["Authorization"] = "Bearer " + it->second;
            }
        }
        std::string dl_ca = (rp.source == "registry" && rc.registry_ca_bundles.count(rp.registry_alias)) ? rc.registry_ca_bundles[rp.registry_alias] : "";
        auto dl_resp = http_get(rp.download_url, dl_hdrs, dl_tmp.string(), rc.mirrors, rc.request_timeout_sec, dl_ca, rc.max_retries);
        std::string http_ec, http_msg;
        if (map_http_response_error(dl_resp, "archive " + pkg_id, http_ec, http_msg)) {
            fs::remove(dl_tmp, ec);
            return CommandResult::fail(ctx.cmd, 4, http_ec, http_msg);
        }
        if (!rp.archive_sha256.empty() && dl_resp.file_sha256 != rp.archive_sha256) {
            fs::remove(dl_tmp, ec);
            return CommandResult::fail(ctx.cmd, 5, "ERR_HASH_MISMATCH",
                "Archive SHA-256 mismatch for " + pkg_id + ": expected " + rp.archive_sha256 + ", got " + dl_resp.file_sha256);
        }
        ++downloaded_count;

        std::vector<ZipEntry> entries;
        std::string zerr;
        if (!read_and_audit_zip(dl_tmp.string(), entries, zerr)) {
            fs::remove(dl_tmp, ec);
            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", zerr);
        }
        fs::remove(dl_tmp, ec);

        std::string root_prefix;
        if (rp.strip_single_root && !entries.empty()) {
            std::vector<std::string> names;
            names.reserve(entries.size());
            for (const auto& e : entries) names.push_back(e.name);
            root_prefix = detect_single_root_prefix(names);
        }

        fs::path staging = ctx.project_root / ".godot_pm" / "staging" / (pkg_id + "_nonce_1");
        fs::path backup = ctx.project_root / ".godot_pm" / "backup" / (pkg_id + "_nonce_1");
        std::string rerr;
        safe_remove_path(staging, rerr);
        fs::create_directories(staging, ec);

        JsonValue files_map = JsonValue::object();
        for (const auto& e : entries) {
            std::string rel = e.name;
            if (!root_prefix.empty() && rel.rfind(root_prefix, 0) == 0) rel = rel.substr(root_prefix.size());
            if (!rp.subfolder.empty()) {
                std::string sf = rp.subfolder;
                if (sf.back() != '/') sf.push_back('/');
                if (rel.rfind(sf, 0) != 0) continue;
                rel = rel.substr(sf.size());
            }
            if (rel.empty()) continue;
            bool excluded = false;
            for (const auto& pat : rp.exclude) {
                if (glob_match(pat, rel)) { excluded = true; break; }
            }
            if (excluded) continue;

            std::string blob_sha;
            if (!cas_ingest_bytes(store_root, e.data, blob_sha, rerr)) {
                safe_remove_path(staging, rerr);
                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
            }
            all_cas_hashes.push_back(blob_sha);

            bool is_exec = false;
            for (const auto& ep : rp.executable_paths) {
                if (ep == rel || glob_match(ep, rel)) { is_exec = true; break; }
            }
            std::string used_method;
            if (!materialize_blob(cas_blob_path(store_root, blob_sha), staging / rel, import_method, is_exec, used_method, rerr)) {
                safe_remove_path(staging, rerr);
                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
            }
            JsonValue fm = JsonValue::object();
            fm.as_object_mut()["sha256"] = blob_sha;
            fm.as_object_mut()["size"] = int64_t(e.data.size());
            fm.as_object_mut()["executable"] = is_exec;
            files_map.as_object_mut()[rel] = std::move(fm);
        }

        synthesize_missing_uids(staging, pkg_id, files_map);

        fs::path dest = install_root / pkg_id;
        if (!atomic_swap_directory(staging, dest, backup, rerr)) {
            safe_remove_path(staging, rerr);
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
        }

        JsonValue lp = JsonValue::object();
        auto& lpo = lp.as_object_mut();
        lpo["auto_enable"] = rp.auto_enable;
        lpo["bin"] = rp.bin;
        lpo["dependencies"] = rp.dependencies;
        if (rp.is_dev) lpo["dev"] = true;
        JsonValue dl = JsonValue::object();
        dl.as_object_mut()["url"] = rp.download_url;
        dl.as_object_mut()["archive_sha256"] = dl_resp.file_sha256;
        lpo["download"] = std::move(dl);
        JsonValue ext = JsonValue::object();
        ext.as_object_mut()["strip_single_root"] = rp.strip_single_root;
        ext.as_object_mut()["subfolder"] = rp.subfolder;
        JsonValue ex_arr = JsonValue::array();
        for (const auto& pat : rp.exclude) ex_arr.as_array_mut().push_back(pat);
        ext.as_object_mut()["exclude"] = std::move(ex_arr);
        JsonValue ep_arr = JsonValue::array();
        for (const auto& ep : rp.executable_paths) ep_arr.as_array_mut().push_back(ep);
        ext.as_object_mut()["executable_paths"] = std::move(ep_arr);
        lpo["extraction"] = std::move(ext);
        if (rp.auto_enable && fs::exists(dest / "plugin.cfg", ec)) {
            sync_project_godot_plugin(ctx.project_root, ir_rel + "/" + pkg_id + "/plugin.cfg", true);
        }
        lpo["files"] = std::move(files_map);
        lpo["godot_version"] = rp.godot_version;
        lpo["overridden"] = rp.overridden;
        lpo["requires_editor"] = rp.requires_editor;
        JsonValue rf = JsonValue::object();
        if (rp.source == "github") {
            rf.as_object_mut()["repo"] = rp.github_repo;
            rf.as_object_mut()["tag"] = rp.github_tag;
        } else if (rp.source == "assetlib") {
            rf.as_object_mut()["asset_id"] = rp.asset_id;
        } else if (rp.source == "asset_store") {
            rf.as_object_mut()["store_url"] = rp.store_url;
            rf.as_object_mut()["bridge_registry"] = rp.registry_alias;
            rf.as_object_mut()["bridge_registry_url"] = rp.registry_url;
        } else {
            rf.as_object_mut()["registry"] = rp.registry_alias;
            rf.as_object_mut()["registry_url"] = rp.registry_url;
        }
        lpo["resolved_from"] = std::move(rf);
        lpo["source"] = rp.source;
        lpo["version"] = rp.version;
        lo["packages"].as_object_mut()[pkg_id] = std::move(lp);
        ++installed_count;
    }

    int64_t pruned_orphans = 0;
    if (has_prev_state && prev_state.contains("managed_packages") && prev_state.at_or_null("managed_packages").is_array()) {
        for (const auto& prev_mp : prev_state.at_or_null("managed_packages").as_array()) {
            std::string old_pkg = prev_mp.as_string();
            if (!target_managed.count(old_pkg) && !ejected.contains(old_pkg) && old_pkg != "gdpm") {
                std::string rerr;
                if (safe_remove_path(install_root / old_pkg, rerr)) {
                    sync_project_godot_plugin(ctx.project_root, ir_rel + "/" + old_pkg + "/plugin.cfg", false);
                    ++pruned_orphans;
                }
            }
        }
    }

    std::string lock_text = dump_json(new_lock, 2, true);
    if (!is_ci) {
        std::string werr;
        if (!write_file_atomic(ctx.project_root / "godot-lock.json", lock_text, werr)) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", werr);
        }
    }

    {
        JsonValue st = JsonValue::object();
        st.as_object_mut()["manifest_hash"] = mhash;
        st.as_object_mut()["production_mode"] = ctx.production;
        st.as_object_mut()["import_method"] = import_method;
        JsonValue marr = JsonValue::array();
        for (const auto& pid : target_managed) marr.as_array_mut().push_back(pid);
        st.as_object_mut()["managed_packages"] = std::move(marr);
        std::string werr;
        write_file_atomic(ctx.project_root / ".godot_pm" / "install-state.json", dump_json(st), werr);
    }

    {
        std::error_code ec;
        fs::path canon_proj = fs::weakly_canonical(ctx.project_root, ec);
        if (ec) canon_proj = ctx.project_root.lexically_normal();
        std::string proj_hash = sha256_string(canon_proj.string());
        fs::path pref_path = store_root / "projects" / (proj_hash + ".json");
        if (!all_cas_hashes.empty() || fs::exists(pref_path, ec)) {
            JsonValue pref = JsonValue::object();
            pref.as_object_mut()["schema_version"] = int64_t(1);
            pref.as_object_mut()["project_root"] = canon_proj.string();
            pref.as_object_mut()["lockfile"] = (canon_proj / "godot-lock.json").string();
            pref.as_object_mut()["lockfile_sha256"] = sha256_string(lock_text);
            pref.as_object_mut()["last_seen_at"] = iso8601_now();
            JsonValue harr = JsonValue::array();
            for (const auto& h : all_cas_hashes) harr.as_array_mut().push_back(h);
            pref.as_object_mut()["referenced_hashes"] = std::move(harr);
            JsonValue tarr = JsonValue::array();
            for (const auto& t : all_cas_trees) tarr.as_array_mut().push_back(t);
            pref.as_object_mut()["referenced_trees"] = std::move(tarr);
            std::string werr;
            write_file_atomic(pref_path, dump_json(pref), werr);
        }
    }

    emit_editor_reload_signal(ctx.project_root, ctx.cmd, mhash);
    ctx.emit_progress("done", total_pkgs, total_pkgs);

    JsonValue d = JsonValue::object();
    d.as_object_mut()["installed"] = installed_count;
    d.as_object_mut()["skipped_up_to_date"] = int64_t(0);
    d.as_object_mut()["skipped_ejected"] = skipped_ejected;
    d.as_object_mut()["pruned_orphans"] = pruned_orphans;
    d.as_object_mut()["cas_hits"] = cas_hits;
    d.as_object_mut()["downloaded"] = downloaded_count;
    d.as_object_mut()["manifest_hash"] = mhash;
    return CommandResult::success(ctx.cmd, std::move(d), std::move(warnings));
}

}
