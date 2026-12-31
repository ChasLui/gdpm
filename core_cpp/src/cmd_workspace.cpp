#include "engine_internal.hpp"
#include "gdpmrc.hpp"
#include "schema_validator.hpp"
#include "sha256.hpp"
#include "zip_guard.hpp"
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace gdpm {

CommandResult cmd_pack(const RequestContext& ctx) {
    JsonValue manifest;
    std::string merr;
    if (!load_validated_manifest(ctx.project_root, manifest, merr)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", merr);
    }
    bool strict = ctx.req.get_bool("strict", false);
    std::string out_dir = ctx.req.get_string("out", (ctx.project_root / "dist").string());
    std::string pkg_name = manifest.get_string("name");
    std::string pkg_ver = manifest.get_string("version");

    std::vector<std::string> warnings;
    std::vector<std::string> exec_patterns;
    if (manifest.contains("executable_paths") && manifest.at_or_null("executable_paths").is_array()) {
        for (const auto& ep : manifest.at_or_null("executable_paths").as_array()) {
            if (ep.is_string()) exec_patterns.push_back(ep.as_string());
        }
    }
    std::string plugin_cfg_raw;
    if (read_file_text(ctx.project_root / "plugin.cfg", plugin_cfg_raw)) {
        std::stringstream pcfg_stream(plugin_cfg_raw);
        std::string pcfg_line;
        while (std::getline(pcfg_stream, pcfg_line)) {
            std::string trimmed = GdpmRcConfig::trim(pcfg_line);
            if (trimmed.rfind("version=", 0) == 0) {
                std::string cfg_ver = GdpmRcConfig::unquote(trimmed.substr(8));
                if (!cfg_ver.empty() && cfg_ver != pkg_ver) {
                    std::string mismatch_msg = "plugin.cfg version '" + cfg_ver + "' differs from godot.json version '" + pkg_ver + "'";
                    warnings.push_back(mismatch_msg);
                    if (strict) {
                        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "Strict pack failed: " + mismatch_msg);
                    }
                }
                break;
            }
        }
    }

    std::error_code ec;
    fs::path proj_canon = fs::weakly_canonical(ctx.project_root, ec);
    if (ec) proj_canon = ctx.project_root.lexically_normal();
    fs::path out_canon = fs::weakly_canonical(fs::path(out_dir), ec);
    if (ec) out_canon = fs::path(out_dir).lexically_normal();
    std::string out_rel_prefix;
    {
        std::error_code rel_ec;
        fs::path out_rel = fs::relative(out_canon, proj_canon, rel_ec);
        if (!rel_ec) {
            std::string s = out_rel.generic_string();
            if (!s.empty() && s != "." && s.rfind("..", 0) != 0) {
                out_rel_prefix = s + "/";
            }
        }
    }
    fs::path zip_out = fs::path(out_dir) / (pkg_name + "-" + pkg_ver + ".zip");
    fs::path zip_out_canon = fs::weakly_canonical(zip_out, ec);
    if (ec) zip_out_canon = zip_out.lexically_normal();
    ec.clear();

    std::map<std::string, std::vector<uint8_t>> zip_files;
    JsonValue files_meta = JsonValue::object();
    std::error_code it_ec;
    for (fs::recursive_directory_iterator it(ctx.project_root, it_ec), end; !it_ec && it != end; it.increment(it_ec)) {
        const auto& entry = *it;
        std::error_code st_ec;
        auto st = fs::symlink_status(entry.path(), st_ec);
        if (st_ec || fs::is_symlink(st) || !fs::is_regular_file(st)) continue;
        std::error_code rel_ec;
        auto rel = fs::relative(entry.path(), ctx.project_root, rel_ec).generic_string();
        if (rel_ec || rel.empty()) continue;
        std::string fname_lower = to_lower_ascii(entry.path().filename().string());
        std::error_code ec_eq;
        fs::path entry_canon = fs::weakly_canonical(entry.path(), ec_eq);
        if (ec_eq) entry_canon = entry.path().lexically_normal();
        if (entry_canon == zip_out_canon) continue;
        if (rel == ".git" || rel.rfind(".git/", 0) == 0 || rel.rfind(".godot/", 0) == 0 ||
            rel.rfind(".godot_pm/", 0) == 0 || rel.rfind("dist/", 0) == 0 ||
            (!out_rel_prefix.empty() && rel.rfind(out_rel_prefix, 0) == 0) ||
            fname_lower == ".gdpmrc" || fname_lower == ".env" || fname_lower.rfind(".env.", 0) == 0) {
            continue;
        }
        std::string zip_entry_name = pkg_name + "-" + pkg_ver + "/" + rel;
        std::string perr;
        if (!validate_safe_rel_path(zip_entry_name, perr, false)) {
            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", "Unsafe pack entry path: " + perr);
        }
        if (entry.path().extension() == ".gd" && !fs::exists(entry.path().string() + ".uid", ec)) {
            warnings.push_back("Missing .uid companion for " + rel);
            if (strict) {
                return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "Strict pack failed: missing .uid for " + rel);
            }
        }
        bool is_exec = false;
        for (const auto& pat : exec_patterns) {
            if (pat == rel || glob_match(pat, rel)) {
                is_exec = true;
                break;
            }
        }
        std::ifstream f(entry.path(), std::ios::binary);
        if (!f.is_open()) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Failed opening file for pack: " + entry.path().string());
        }
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (f.bad()) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Failed reading file for pack: " + entry.path().string());
        }
        std::string fsha = sha256_bytes(bytes.data(), bytes.size());
        JsonValue fm = JsonValue::object();
        fm.as_object_mut()["sha256"] = fsha;
        fm.as_object_mut()["size"] = int64_t(bytes.size());
        fm.as_object_mut()["executable"] = is_exec;
        files_meta.as_object_mut()[rel] = std::move(fm);
        zip_files[zip_entry_name] = std::move(bytes);
    }
    if (it_ec) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Directory iteration failed during pack: " + it_ec.message());
    }
    std::string arch_sha;
    if (!ctx.dry_run) {
        fs::create_directories(out_dir, ec);
        std::string zerr;
        if (!write_zip_from_memory(zip_out.string(), zip_files, zerr)) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", zerr);
        }
        bool ok_sha = false;
        arch_sha = sha256_file(zip_out.string(), &ok_sha);
        if (!ok_sha) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Failed computing SHA-256 of archive: " + zip_out.string());
        }
    }
    JsonValue d = JsonValue::object();
    d.as_object_mut()["archive"] = zip_out.string();
    d.as_object_mut()["archive_sha256"] = arch_sha;
    d.as_object_mut()["file_count"] = int64_t(zip_files.size());
    d.as_object_mut()["files"] = std::move(files_meta);
    if (ctx.dry_run) d.as_object_mut()["dry_run"] = true;
    return CommandResult::success(ctx.cmd, std::move(d), std::move(warnings));
}

CommandResult cmd_eject(const RequestContext& ctx) {
    std::string pkg = ctx.req.get_string("pkg", "");
    if (!is_valid_pkg_id(pkg)) return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Invalid package id");
    ScopedFileLock lock;
    std::string lerr;
    if (!ctx.dry_run && !ctx.already_locked) {
        ensure_gdignore(ctx.project_root / ".godot_pm");
        if (!lock.lock(ctx.project_root / ".godot_pm" / "project.lock", lerr)) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", lerr);
        }
    }
    JsonValue manifest = JsonValue::object();
    std::string mraw;
    if (read_file_text(ctx.project_root / "godot.json", mraw)) {
        try { manifest = parse_json(mraw); }
        catch (const std::exception& e) {
            return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", std::string("Invalid godot.json: ") + e.what());
        }
    }
    fs::path install_root;
    std::string ir_err;
    if (!resolve_install_root_safe(ctx.project_root, manifest, install_root, ir_err)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", ir_err);
    }
    fs::path pkg_dir = install_root / pkg;
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(pkg_dir, ec))) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Package not installed: " + pkg);
    }
    if (ctx.dry_run) {
        JsonValue ejected = JsonValue::object();
        std::string eraw;
        if (read_file_text(ctx.project_root / ".godot_pm" / "ejected.json", eraw)) {
            try {
                JsonValue parsed_ej = parse_json(eraw);
                if (parsed_ej.is_object()) ejected = std::move(parsed_ej);
            } catch (...) {}
        }
        JsonValue d = JsonValue::object();
        d.as_object_mut()["dry_run"] = true;
        d.as_object_mut()["action"] = std::string("eject");
        d.as_object_mut()["package"] = pkg;
        d.as_object_mut()["path"] = pkg_dir.string();
        d.as_object_mut()["already_ejected"] = ejected.contains(pkg);
        return CommandResult::success(ctx.cmd, std::move(d));
    }
    std::string nonce = std::to_string(next_tmp_seq());
    fs::path tmp_copy = ctx.project_root / ".godot_pm" / "tmp" / (pkg + "_nonce_" + nonce);
    std::string rerr;
    safe_remove_path(tmp_copy, rerr);
    fs::create_directories(tmp_copy.parent_path(), ec);
    fs::path copy_src = pkg_dir;
    auto pkg_st = fs::symlink_status(pkg_dir, ec);
    if (!ec && fs::is_symlink(pkg_st)) {
        fs::path raw_target = fs::read_symlink(pkg_dir, ec);
        if (ec) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Failed reading symlink for eject: " + ec.message());
        }
        copy_src = raw_target.is_absolute() ? raw_target : (pkg_dir.parent_path() / raw_target);
    }
    ec.clear();
    fs::copy(copy_src, tmp_copy, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
    if (ec) {
        safe_remove_path(tmp_copy, rerr);
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Failed to copy for eject: " + ec.message());
    }
    for (const auto& e : fs::recursive_directory_iterator(tmp_copy, ec)) {
        std::error_code st_ec;
        auto st = fs::symlink_status(e.path(), st_ec);
        if (st_ec || fs::is_symlink(st) || !fs::is_regular_file(st)) continue;
#if !defined(_WIN32)
        bool is_exec = (st.permissions() & fs::perms::owner_exec) != fs::perms::none;
        ::chmod(e.path().c_str(), is_exec ? 0755 : 0644);
#else
        fs::permissions(e.path(), fs::perms::owner_write, fs::perm_options::add, st_ec);
#endif
    }
    fs::path backup = ctx.project_root / ".godot_pm" / "backup" / (pkg + "_nonce_" + nonce);
    if (!atomic_swap_directory(tmp_copy, pkg_dir, backup, rerr)) {
        safe_remove_path(tmp_copy, rerr);
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
    }

    JsonValue ejected = JsonValue::object();
    std::string eraw;
    if (read_file_text(ctx.project_root / ".godot_pm" / "ejected.json", eraw)) {
        try {
            JsonValue parsed_ej = parse_json(eraw);
            if (parsed_ej.is_object()) ejected = std::move(parsed_ej);
        } catch (...) {}
    }
    ejected.as_object_mut()[pkg] = iso8601_now();
    if (!write_file_atomic(ctx.project_root / ".godot_pm" / "ejected.json", dump_json(ejected), rerr)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
    }
    emit_editor_reload_signal(ctx.project_root, ctx.cmd, build_manifest_hash_or_empty(ctx.project_root));

    JsonValue d = JsonValue::object();
    d.as_object_mut()["ejected"] = pkg;
    d.as_object_mut()["path"] = pkg_dir.string();
    return CommandResult::success(ctx.cmd, std::move(d));
}

CommandResult cmd_export_prepare(const RequestContext& ctx) {
    ScopedFileLock lock;
    std::string lerr;
    if (!ctx.dry_run && !ctx.already_locked) {
        ensure_gdignore(ctx.project_root / ".godot_pm");
        if (!lock.lock(ctx.project_root / ".godot_pm" / "project.lock", lerr)) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", lerr);
        }
    }
    JsonValue manifest = JsonValue::object();
    std::string mraw;
    if (read_file_text(ctx.project_root / "godot.json", mraw)) {
        try { manifest = parse_json(mraw); }
        catch (const std::exception& e) {
            return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", std::string("Invalid godot.json: ") + e.what());
        }
    }
    fs::path install_root;
    std::string ir_err;
    if (!resolve_install_root_safe(ctx.project_root, manifest, install_root, ir_err)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", ir_err);
    }
    fs::path backup_file = ctx.project_root / ".godot_pm" / "export_backup.json";
    bool deref = ctx.req.get_bool("dereference", false);
    bool check_only = ctx.req.get_bool("check_only", false);
    std::string platform_filter = to_lower_ascii(ctx.req.get_string("platform", ""));
    bool restore = ctx.req.get_bool("restore", false);
    std::error_code ec;

    auto is_strict_child_of = [](const fs::path& child, const fs::path& base) -> bool {
        std::error_code cec;
        fs::path base_c = fs::weakly_canonical(base, cec);
        if (cec) base_c = base.lexically_normal();
        cec.clear();
        fs::path child_parent = fs::weakly_canonical(child.parent_path(), cec);
        if (cec) child_parent = child.parent_path().lexically_normal();
        fs::path child_norm = (child_parent / child.filename()).lexically_normal();
        std::vector<std::string> bp, cp;
        for (const auto& p : base_c) {
            std::string s = p.string();
            if (!s.empty()) bp.push_back(s);
        }
        for (const auto& p : child_norm) {
            std::string s = p.string();
            if (!s.empty()) cp.push_back(s);
        }
        if (cp.size() <= bp.size()) return false;
        for (size_t i = 0; i < bp.size(); ++i) {
            if (bp[i] != cp[i]) return false;
        }
        return child.filename() != "." && child.filename() != "..";
    };

    if (restore) {
        JsonValue bdoc;
        std::string berr;
        if (!load_and_parse_json_file(backup_file, bdoc, berr) || !bdoc.is_object()) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "No valid export_backup.json found to restore");
        }
        if (ctx.dry_run) {
            JsonValue d = JsonValue::object();
            d.as_object_mut()["dry_run"] = true;
            d.as_object_mut()["symlinks"] = JsonValue::array();
            d.as_object_mut()["case_conflicts"] = JsonValue::array();
            d.as_object_mut()["missing_gdextension_libs"] = JsonValue::array();
            d.as_object_mut()["would_restore"] = int64_t(bdoc.as_object().size());
            d.as_object_mut()["dereferenced"] = false;
            return CommandResult::success(ctx.cmd, std::move(d));
        }
        for (const auto& [name, entry] : bdoc.as_object()) {
            if (!entry.is_object()) {
                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Invalid backup entry for '" + name + "'");
            }
            fs::path link_path = entry.get_string("link_path");
            if (link_path.empty() || !is_strict_child_of(link_path, install_root)) {
                return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
                    "export_backup.json link_path escapes install_root for '" + name + "'");
            }
            if (!ctx.force && entry.contains("file_hashes") && entry.at_or_null("file_hashes").is_object()) {
                const auto& expected_hashes = entry.at_or_null("file_hashes").as_object();
                for (const auto& [rel, old_sha] : expected_hashes) {
                    bool ok_r = false;
                    std::string cur_sha = sha256_file((link_path / rel).string(), &ok_r);
                    if (!ok_r || cur_sha != old_sha.as_string()) {
                        return CommandResult::fail(ctx.cmd, 5, "ERR_USER_REJECTED",
                            "Dereferenced package '" + name + "' was modified locally ('" + rel + "'); pass --force to discard edits and restore symlink");
                    }
                }
                if (fs::exists(link_path, ec) && fs::is_directory(link_path, ec)) {
                    for (const auto& fe : fs::recursive_directory_iterator(link_path, ec)) {
                        std::error_code st_ec;
                        auto st = fs::symlink_status(fe.path(), st_ec);
                        if (st_ec) continue;
                        if (fs::is_symlink(st)) {
                            return CommandResult::fail(ctx.cmd, 5, "ERR_USER_REJECTED",
                                "Dereferenced package '" + name + "' contains new local symlink; pass --force to discard edits and restore symlink");
                        }
                        if (!fs::is_regular_file(st)) continue;
                        auto rel = fs::relative(fe.path(), link_path, st_ec).generic_string();
                        if (!expected_hashes.count(rel)) {
                            return CommandResult::fail(ctx.cmd, 5, "ERR_USER_REJECTED",
                                "Dereferenced package '" + name + "' has new local file ('" + rel + "'); pass --force to discard edits and restore symlink");
                        }
                    }
                }
            }
        }
        int64_t restored = 0;
        bool all_restored = true;
        std::vector<std::string> restore_errors;
        for (const auto& [name, entry] : bdoc.as_object()) {
            fs::path link_path = entry.get_string("link_path");
            fs::path target_path = entry.get_string("target_path");
            fs::path restore_bak = ctx.project_root / ".godot_pm" / "backup" / (name + "_nonce_" + std::to_string(next_tmp_seq()));
            std::string rerr;
            bool backed_up = false;
            std::error_code st_ec;
            auto st = fs::symlink_status(link_path, st_ec);
            if (!st_ec && (fs::exists(st) || fs::is_symlink(st))) {
                fs::create_directories(restore_bak.parent_path(), st_ec);
                fs::rename(link_path, restore_bak, st_ec);
                if (st_ec) {
                    all_restored = false;
                    restore_errors.push_back("Failed backing up '" + name + "': " + st_ec.message());
                    continue;
                }
                backed_up = true;
            }
            std::error_code sym_ec;
            fs::create_directory_symlink(target_path, link_path, sym_ec);
            if (sym_ec) {
                if (backed_up) {
                    std::error_code rec_ec;
                    fs::rename(restore_bak, link_path, rec_ec);
                }
                all_restored = false;
                restore_errors.push_back("Failed to restore symlink for '" + name + "': " + sym_ec.message());
                continue;
            }
            if (backed_up) safe_remove_path(restore_bak, rerr);
            ++restored;
        }
        if (!all_restored) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", restore_errors[0]);
        }
        fs::remove(backup_file, ec);
        emit_editor_reload_signal(ctx.project_root, ctx.cmd, build_manifest_hash_or_empty(ctx.project_root));
        JsonValue d = JsonValue::object();
        d.as_object_mut()["restored"] = restored;
        return CommandResult::success(ctx.cmd, std::move(d));
    }

    bool apply_deref = deref && !ctx.dry_run && !check_only;
    JsonValue symlinks = JsonValue::array();
    JsonValue case_conflicts = JsonValue::array();
    JsonValue missing_libs = JsonValue::array();
    JsonValue backup_map = JsonValue::object();
    if (apply_deref) {
        std::string existing_braw;
        if (read_file_text(backup_file, existing_braw)) {
            try {
                JsonValue parsed_b = parse_json(existing_braw);
                if (parsed_b.is_object()) backup_map = std::move(parsed_b);
            } catch (...) {}
        }
    }
    bool backup_dirty = false;
    std::set<std::string> seen_lower;
    if (fs::exists(install_root, ec)) {
        for (const auto& e : fs::directory_iterator(install_root, ec)) {
            auto st = fs::symlink_status(e.path(), ec);
            std::string name = e.path().filename().string();
            if (!seen_lower.insert(to_lower_ascii(name)).second) {
                case_conflicts.as_array_mut().push_back(name);
            }
            if (fs::is_symlink(st)) {
                symlinks.as_array_mut().push_back(e.path().string());
                if (apply_deref) {
                    std::error_code rl_ec;
                    fs::path raw_target = fs::read_symlink(e.path(), rl_ec);
                    if (rl_ec) {
                        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Failed reading symlink: " + rl_ec.message());
                    }
                    fs::path resolved_target = raw_target.is_absolute() ? raw_target : (e.path().parent_path() / raw_target);
                    std::string nonce = std::to_string(next_tmp_seq());
                    fs::path tmp = ctx.project_root / ".godot_pm" / "tmp" / (name + "_nonce_" + nonce);
                    std::string rerr;
                    safe_remove_path(tmp, rerr);
                    fs::create_directories(tmp.parent_path(), ec);
                    fs::copy(resolved_target, tmp, fs::copy_options::recursive, ec);
                    if (ec) {
                        safe_remove_path(tmp, rerr);
                        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Dereference copy failed: " + ec.message());
                    }
                    fs::path backup = ctx.project_root / ".godot_pm" / "backup" / (name + "_nonce_" + nonce);
                    if (!atomic_swap_directory(tmp, e.path(), backup, rerr)) {
                        safe_remove_path(tmp, rerr);
                        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
                    }
                    JsonValue bentry = JsonValue::object();
                    bentry.as_object_mut()["link_path"] = e.path().string();
                    bentry.as_object_mut()["target_path"] = raw_target.string();
                    JsonValue fhashes = JsonValue::object();
                    for (const auto& fe : fs::recursive_directory_iterator(e.path(), ec)) {
                        std::error_code fe_ec;
                        auto fst = fs::symlink_status(fe.path(), fe_ec);
                        if (fe_ec || fs::is_symlink(fst) || !fs::is_regular_file(fst)) continue;
                        auto rel = fs::relative(fe.path(), e.path(), fe_ec).generic_string();
                        bool ok_sha = false;
                        std::string fsha = sha256_file(fe.path().string(), &ok_sha);
                        if (!ok_sha) {
                            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", "Failed hashing dereferenced file: " + fe.path().string());
                        }
                        fhashes.as_object_mut()[rel] = fsha;
                    }
                    bentry.as_object_mut()["file_hashes"] = std::move(fhashes);
                    backup_map.as_object_mut()[name] = std::move(bentry);
                    backup_dirty = true;
                    std::string werr;
                    if (!write_file_atomic(backup_file, dump_json(backup_map), werr)) {
                        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", werr);
                    }
                }
            }
            if (fs::is_directory(e.path(), ec)) {
                for (const auto& fe : fs::recursive_directory_iterator(e.path(), ec)) {
                    if (fe.is_regular_file(ec) && fe.path().extension() == ".gdextension") {
                        std::ifstream gf(fe.path());
                        std::string line;
                        bool in_libs = false;
                        while (std::getline(gf, line)) {
                            auto t = GdpmRcConfig::trim(line);
                            if (t.empty() || t.front() == ';' || t.front() == '#') continue;
                            if (t == "[libraries]") { in_libs = true; continue; }
                            if (t.front() == '[') { in_libs = false; continue; }
                            if (in_libs) {
                                auto eq = t.find('=');
                                if (eq == std::string::npos) continue;
                                std::string lib_key = to_lower_ascii(GdpmRcConfig::trim(t.substr(0, eq)));
                                if (!platform_filter.empty() && lib_key.find(platform_filter) == std::string::npos) {
                                    continue;
                                }
                                std::string lib_ref = GdpmRcConfig::unquote(t.substr(eq + 1));
                                fs::path lib_p = (lib_ref.rfind("res://", 0) == 0)
                                    ? (ctx.project_root / lib_ref.substr(6))
                                    : (fe.path().parent_path() / lib_ref);
                                if (!fs::exists(lib_p, ec)) {
                                    missing_libs.as_array_mut().push_back(lib_ref);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    if (apply_deref && backup_dirty) {
        emit_editor_reload_signal(ctx.project_root, ctx.cmd, build_manifest_hash_or_empty(ctx.project_root));
    }
    JsonValue d = JsonValue::object();
    if (ctx.dry_run) d.as_object_mut()["dry_run"] = true;
    if (check_only) d.as_object_mut()["check_only"] = true;
    if (!platform_filter.empty()) d.as_object_mut()["platform"] = platform_filter;
    d.as_object_mut()["symlinks"] = std::move(symlinks);
    d.as_object_mut()["case_conflicts"] = std::move(case_conflicts);
    d.as_object_mut()["missing_gdextension_libs"] = std::move(missing_libs);
    d.as_object_mut()["dereferenced"] = apply_deref;
    return CommandResult::success(ctx.cmd, std::move(d));
}

}
