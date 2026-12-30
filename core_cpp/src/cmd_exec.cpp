#include "engine_internal.hpp"
#include "gdpmrc.hpp"
#include "resolver.hpp"
#include "schema_validator.hpp"
#include "semver.hpp"
#include "zip_guard.hpp"
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <sstream>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace gdpm {

namespace {

void update_fast_index_dedup(
    const fs::path& fast_index_path,
    const std::string& tool_name,
    const std::string& version,
    const std::string& tool_root,
    const std::string& entry_script,
    bool requires_editor,
    int64_t now_epoch
) {
    std::string old_index;
    read_file_text(fast_index_path, old_index);
    std::vector<std::string> kept_lines;
    std::stringstream ss(old_index);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.empty()) continue;
        std::vector<std::string> cols;
        std::stringstream ls(line);
        std::string cell;
        while (std::getline(ls, cell, '\t')) cols.push_back(cell);
        if (cols.size() >= 2 && cols[0] == tool_name && cols[1] == version) {
            continue;
        }
        kept_lines.push_back(line);
    }
    std::string new_row = tool_name + "\t" + version + "\t" + tool_root + "\t" + entry_script + "\t" +
                          (requires_editor ? "1" : "0") + "\t" + std::to_string(now_epoch);
    std::string out;
    for (const auto& l : kept_lines) {
        out += l;
        out.push_back('\n');
    }
    out += new_row;
    out.push_back('\n');
    std::string rerr;
    write_file_atomic(fast_index_path, out, rerr);
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
bool spawn_and_capture(
    const std::vector<std::string>& argv_storage,
    const std::string& tool_root,
    int& out_exit_code,
    std::string& out_stdout,
    std::string& out_stderr,
    std::string& err_out
) {
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (::pipe(out_pipe) != 0) {
        err_out = "Failed to create stdout pipe";
        return false;
    }
    if (::pipe(err_pipe) != 0) {
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        err_out = "Failed to create stderr pipe";
        return false;
    }
    std::vector<char*> argv_ptrs;
    argv_ptrs.reserve(argv_storage.size() + 1);
    for (const auto& s : argv_storage) argv_ptrs.push_back(const_cast<char*>(s.data()));
    argv_ptrs.push_back(nullptr);

    pid_t child_pid = ::fork();
    if (child_pid < 0) {
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        ::close(err_pipe[0]);
        ::close(err_pipe[1]);
        err_out = "fork() failed";
        return false;
    }
    if (child_pid == 0) {
        ::dup2(out_pipe[1], STDOUT_FILENO);
        ::dup2(err_pipe[1], STDERR_FILENO);
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        ::close(err_pipe[0]);
        ::close(err_pipe[1]);
        if (!tool_root.empty()) {
            ::setenv("GDPM_TOOL_ROOT", tool_root.c_str(), 1);
        }
        ::execvp(argv_storage[0].c_str(), argv_ptrs.data());
        ::_exit(127);
    }
    ::close(out_pipe[1]);
    ::close(err_pipe[1]);

    struct pollfd pfds[2]{};
    pfds[0].fd = out_pipe[0];
    pfds[0].events = POLLIN;
    pfds[1].fd = err_pipe[0];
    pfds[1].events = POLLIN;
    bool open_out = true;
    bool open_err = true;
    char buf[4096];

    while (open_out || open_err) {
        pfds[0].fd = open_out ? out_pipe[0] : -1;
        pfds[1].fd = open_err ? err_pipe[0] : -1;
        int prc = ::poll(pfds, 2, -1);
        if (prc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (open_out && (pfds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = ::read(out_pipe[0], buf, sizeof(buf));
            if (n > 0) {
                out_stdout.append(buf, static_cast<size_t>(n));
            } else if (n == 0 || errno != EINTR) {
                ::close(out_pipe[0]);
                open_out = false;
            }
        }
        if (open_err && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = ::read(err_pipe[0], buf, sizeof(buf));
            if (n > 0) {
                out_stderr.append(buf, static_cast<size_t>(n));
            } else if (n == 0 || errno != EINTR) {
                ::close(err_pipe[0]);
                open_err = false;
            }
        }
    }
    if (open_out) ::close(out_pipe[0]);
    if (open_err) ::close(err_pipe[0]);

    int status = 0;
    while (::waitpid(child_pid, &status, 0) < 0) {
        if (errno != EINTR) {
            err_out = "waitpid() failed";
            return false;
        }
    }
    out_exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    return true;
}
#endif

}

CommandResult cmd_exec_or_dlx(const RequestContext& ctx) {
    std::string tool_spec = ctx.req.get_string("tool", "");
    bool yes = ctx.req.get_bool("yes", false);
    bool is_tty = ctx.req.get_bool("is_tty", false);
    bool no_cache = ctx.req.get_bool("no_cache", false);
    bool should_execute = ctx.req.get_bool("execute", false);
    if (tool_spec.empty()) return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Missing tool name");

    std::string tool_name = tool_spec;
    std::string tool_ver_req;
    auto at_pos = tool_spec.find('@');
    if (at_pos != std::string::npos) {
        tool_name = tool_spec.substr(0, at_pos);
        tool_ver_req = tool_spec.substr(at_pos + 1);
    }

    std::string tier = "remote";
    std::string entry_script;
    std::string tool_root;
    std::string resolved_version;
    std::string resource_pack;
    bool requires_editor = false;
    fs::path temp_ephemeral_dir;
    std::string pkg_spec = ctx.req.get_string("package", "");
    std::string explicit_pkg_name;
    std::string explicit_pkg_ver;
    if (!pkg_spec.empty()) {
        auto pkg_at = pkg_spec.find('@');
        if (pkg_at != std::string::npos) {
            explicit_pkg_name = pkg_spec.substr(0, pkg_at);
            explicit_pkg_ver = pkg_spec.substr(pkg_at + 1);
        } else {
            explicit_pkg_name = pkg_spec;
        }
        if (tool_ver_req.empty() && !explicit_pkg_ver.empty()) {
            tool_ver_req = explicit_pkg_ver;
        }
    }

    JsonValue manifest = JsonValue::object();
    bool has_manifest = false;
    std::string mraw;
    if (read_file_text(ctx.project_root / "godot.json", mraw)) {
        try { manifest = parse_json(mraw); has_manifest = true; } catch (...) {}
    }

    if (ctx.cmd == "exec") {
        fs::path install_root = ctx.project_root / "addons";
        if (has_manifest) {
            fs::path safe_root;
            std::string ir_err;
            if (resolve_install_root_safe(ctx.project_root, manifest, safe_root, ir_err)) {
                install_root = safe_root;
            }
        }
        std::error_code ec;
        if (fs::exists(install_root, ec) && fs::is_directory(install_root, ec)) {
            for (const auto& pkg_entry : fs::directory_iterator(install_root, ec)) {
                std::string praw;
                if (!read_file_text(pkg_entry.path() / "godot.json", praw)) continue;
                try {
                    JsonValue pm = parse_json(praw);
                    if (pm.contains("bin") && pm.at_or_null("bin").contains(tool_name)) {
                        std::string bin_rel = pm.at_or_null("bin").get_string(tool_name);
                        std::string berr;
                        if (!validate_safe_rel_path(bin_rel, berr)) {
                            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
                                "Unsafe bin path for tool '" + tool_name + "': " + berr);
                        }
                        tier = "tier1_local";
                        tool_root = pkg_entry.path().string();
                        entry_script = (pkg_entry.path() / bin_rel).string();
                        resolved_version = pm.get_string("version");
                        requires_editor = pm.get_bool("requires_editor", false);
                        break;
                    }
                } catch (...) {}
            }
        }
    }

    fs::path cache_root = ctx.req.contains("cache_dir") && !ctx.req.get_string("cache_dir").empty()
        ? fs::path(ctx.req.get_string("cache_dir"))
        : (ctx.project_root / ".godot_pm" / "dlx_cache");
    fs::path fast_index_path = cache_root / "fast_index.tsv";
    constexpr int64_t kDlxTtlSeconds = 7 * 86400;

    if (tier == "remote" && !no_cache) {
        std::string index_raw;
        if (read_file_text(fast_index_path, index_raw)) {
            std::stringstream index_stream(index_raw);
            std::string index_line;
            auto now_epoch = static_cast<int64_t>(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
            while (std::getline(index_stream, index_line)) {
                if (index_line.empty()) continue;
                std::vector<std::string> cols;
                std::stringstream line_stream(index_line);
                std::string cell;
                while (std::getline(line_stream, cell, '\t')) cols.push_back(cell);
                if (cols.size() < 6) continue;
                if (cols[0] != tool_name) continue;
                if (!tool_ver_req.empty() && cols[1] != tool_ver_req) continue;
                int64_t ts = 0;
                try { ts = std::stoll(cols[5]); } catch (...) { continue; }
                if (now_epoch - ts > kDlxTtlSeconds) continue;
                std::error_code ec;
                if (fs::exists(cols[3], ec)) {
                    tier = "tier2_cache";
                    resolved_version = cols[1];
                    tool_root = cols[2];
                    entry_script = cols[3];
                    requires_editor = (cols[4] == "1");
                    break;
                }
            }
        }
    }

    if (tier == "remote" && has_manifest &&
        manifest.contains("registries") && manifest.at_or_null("registries").is_object() &&
        manifest.at_or_null("registries").contains("default")) {
        GdpmRcConfig rc = GdpmRcConfig::load(ctx.project_root);
        std::string reg_url = manifest.at_or_null("registries").get_string("default");
        std::string cache_dir_http = (ctx.project_root / ".godot_pm" / "http_cache").string();
        std::map<std::string, std::string> hdrs = {{"Accept", "application/json"}};
        if (auto it = rc.registry_tokens.find("default"); it != rc.registry_tokens.end() && !it->second.empty()) {
            hdrs["Authorization"] = "Bearer " + it->second;
        }
        auto idx_resp = http_get(reg_url, hdrs, "", rc.mirrors, rc.request_timeout_sec, "", rc.max_retries, cache_dir_http);
        if (idx_resp.error.empty() && idx_resp.status_code == 200) {
            JsonValue idx_doc;
            bool idx_ok = false;
            try { idx_doc = parse_json(idx_resp.body); idx_ok = true; } catch (...) {}
            if (idx_ok) {
                JsonValue matched_pkg_meta = JsonValue::object();
                std::string matched_pkg_name;
                if (idx_doc.get_string("layout") == "inline" &&
                    idx_doc.contains("package_details") && idx_doc.at_or_null("package_details").is_object()) {
                    for (const auto& [pname, pmeta] : idx_doc.at_or_null("package_details").as_object()) {
                        bool matches = !explicit_pkg_name.empty() ? (pname == explicit_pkg_name) : (pname == tool_name);
                        if (!matches && explicit_pkg_name.empty() && pmeta.contains("versions") && pmeta.at_or_null("versions").is_object()) {
                            for (const auto& [_, vmeta] : pmeta.at_or_null("versions").as_object()) {
                                if (vmeta.contains("bin") && vmeta.at_or_null("bin").contains(tool_name)) {
                                    matches = true;
                                    break;
                                }
                            }
                        }
                        if (matches) {
                            matched_pkg_name = pname;
                            matched_pkg_meta = pmeta;
                            break;
                        }
                    }
                } else if (idx_doc.get_string("layout") == "sharded") {
                    std::string shard_pkg = !explicit_pkg_name.empty() ? explicit_pkg_name : tool_name;
                    if (is_valid_pkg_id(shard_pkg)) {
                        std::string base_url = reg_url.substr(0, reg_url.rfind('/') + 1);
                        std::string tmpl = idx_doc.get_string("packages_path_template", "packages/{name}.json");
                        auto placeholder = tmpl.find("{name}");
                        if (placeholder != std::string::npos) tmpl.replace(placeholder, 6, shard_pkg);
                        auto shard_resp = http_get(base_url + tmpl, hdrs, "", rc.mirrors, rc.request_timeout_sec, "", rc.max_retries, cache_dir_http);
                        if (shard_resp.error.empty() && shard_resp.status_code == 200) {
                            try {
                                matched_pkg_meta = parse_json(shard_resp.body);
                                matched_pkg_name = shard_pkg;
                            } catch (...) {}
                        }
                    }
                }
                if (!matched_pkg_name.empty() && matched_pkg_meta.contains("versions")) {
                    if (ctx.cmd == "dlx" && !yes && !is_tty) {
                        return CommandResult::fail(ctx.cmd, 5, "ERR_USER_REJECTED",
                            "Remote gdx execution requires interactive confirmation or --yes in non-TTY environment");
                    }
                    auto rng = tool_ver_req.empty()
                        ? SemVerRange::parse("*")
                        : SemVerRange::parse(tool_ver_req);
                    std::string best_ver;
                    SemVer best_sv;
                    JsonValue best_vmeta;
                    bool found = false;
                    if (rng) {
                        for (const auto& [vstr, vmeta] : matched_pkg_meta.at_or_null("versions").as_object()) {
                            if (vmeta.get_bool("yanked", false)) continue;
                            auto sv = SemVer::parse(vstr);
                            if (!sv || !rng->matches(*sv)) continue;
                            if (!found || *sv > best_sv) {
                                found = true; best_sv = *sv; best_ver = vstr; best_vmeta = vmeta;
                            }
                        }
                    }
                    if (found) {
                        std::string dl_url = best_vmeta.get_string("download_url");
                        if (is_remote_origin_url(reg_url, rc.mirrors) && is_file_url(dl_url)) {
                            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
                                "Remote registry attempted local file:// gdx download for '" + matched_pkg_name + "'");
                        }
                        std::string expected_sha = best_vmeta.get_string("archive_sha256");
                        std::error_code ec;
                        fs::path tmp_base = ctx.project_root / ".godot_pm" / "tmp";
                        fs::create_directories(tmp_base, ec);
                        fs::path zip_tmp = tmp_base / (matched_pkg_name + "-" + best_ver + ".gdx.zip");
                        auto dl_resp = http_get(dl_url, {}, zip_tmp.string(), rc.mirrors, rc.request_timeout_sec, "", rc.max_retries);
                        std::string http_ec, http_msg;
                        if (map_http_response_error(dl_resp, "gdx archive " + matched_pkg_name, http_ec, http_msg)) {
                            fs::remove(zip_tmp, ec);
                            return CommandResult::fail(ctx.cmd, 4, http_ec, http_msg);
                        }
                        if (!expected_sha.empty() && dl_resp.file_sha256 != expected_sha) {
                            fs::remove(zip_tmp, ec);
                            return CommandResult::fail(ctx.cmd, 5, "ERR_HASH_MISMATCH", "gdx archive SHA-256 mismatch");
                        }
                        std::vector<ZipEntry> entries;
                        std::string zerr;
                        if (!read_and_audit_zip(zip_tmp.string(), entries, zerr)) {
                            fs::remove(zip_tmp, ec);
                            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", zerr);
                        }
                        fs::remove(zip_tmp, ec);

                        std::string root_prefix;
                        if (best_vmeta.get_bool("strip_single_root", true) && !entries.empty()) {
                            std::vector<std::string> names;
                            names.reserve(entries.size());
                            for (const auto& entry : entries) names.push_back(entry.name);
                            root_prefix = detect_single_root_prefix(names);
                        }

                        fs::path store_root = resolve_store_dir(ctx.project_root, manifest, ctx.store_override);
                        std::string short_sha = dl_resp.file_sha256.size() >= 12 ? dl_resp.file_sha256.substr(0, 12) : "local";
                        fs::path target_dir;
                        if (no_cache) {
                            temp_ephemeral_dir = tmp_base / ("gdx_" + matched_pkg_name + "_" + std::to_string(next_tmp_seq()));
                            target_dir = temp_ephemeral_dir;
                        } else {
                            ensure_gdignore(cache_root);
                            target_dir = cache_root / (matched_pkg_name + "@" + best_ver + "_" + short_sha);
                        }
                        std::string rerr;
                        safe_remove_path(target_dir, rerr);
                        fs::create_directories(target_dir, ec);
                        for (const auto& entry : entries) {
                            std::string rel = entry.name;
                            if (!root_prefix.empty() && rel.rfind(root_prefix, 0) == 0) {
                                rel = rel.substr(root_prefix.size());
                            }
                            if (rel.empty()) continue;
                            std::string blob_sha;
                            if (!cas_ingest_bytes(store_root, entry.data, blob_sha, rerr)) {
                                if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
                            }
                            std::string used_method;
                            if (!materialize_blob(cas_blob_path(store_root, blob_sha), target_dir / rel, "auto", false, used_method, rerr)) {
                                if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
                            }
                        }
                        std::string bin_rel;
                        if (best_vmeta.contains("bin") && best_vmeta.at_or_null("bin").contains(tool_name)) {
                            bin_rel = best_vmeta.at_or_null("bin").get_string(tool_name);
                        } else {
                            std::string tool_manifest_raw;
                            if (read_file_text(target_dir / "godot.json", tool_manifest_raw)) {
                                try {
                                    JsonValue tm = parse_json(tool_manifest_raw);
                                    if (tm.contains("bin") && tm.at_or_null("bin").contains(tool_name)) {
                                        bin_rel = tm.at_or_null("bin").get_string(tool_name);
                                    }
                                    if (tm.contains("requires_editor")) requires_editor = tm.get_bool("requires_editor", false);
                                    if (tm.contains("resource_pack")) resource_pack = tm.get_string("resource_pack");
                                } catch (...) {}
                            }
                        }
                        if (best_vmeta.contains("requires_editor")) requires_editor = best_vmeta.get_bool("requires_editor", requires_editor);
                        if (best_vmeta.contains("resource_pack") && resource_pack.empty()) resource_pack = best_vmeta.get_string("resource_pack");
                        if (bin_rel.empty()) {
                            if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                            return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Package '" + matched_pkg_name + "' does not declare bin '" + tool_name + "'");
                        }
                        std::string berr;
                        if (!validate_safe_rel_path(bin_rel, berr)) {
                            if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", "Unsafe bin path: " + berr);
                        }
                        tier = "tier3_remote";
                        resolved_version = best_ver;
                        tool_root = target_dir.string();
                        entry_script = (target_dir / bin_rel).string();
                        if (!no_cache) {
                            auto now_epoch = static_cast<int64_t>(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
                            update_fast_index_dedup(fast_index_path, tool_name, best_ver, tool_root, entry_script, requires_editor, now_epoch);
                        }
                    }
                }
            }
        }
    }

    if (tier == "remote" && ctx.cmd == "dlx" && !yes && !is_tty) {
        return CommandResult::fail(ctx.cmd, 5, "ERR_USER_REJECTED",
            "Remote gdx execution requires interactive confirmation or --yes in non-TTY environment");
    }
    std::string godot_bin = ctx.req.get_string("godot_bin", "");
    if (godot_bin.empty()) {
        if (const char* gb = std::getenv("GDPM_GODOT_BIN"); gb && *gb) godot_bin = gb;
        else if (const char* lg = std::getenv("GDPM_LIBGODOT_PATH"); lg && *lg) godot_bin = lg;
    }

    JsonValue d = JsonValue::object();
    d.as_object_mut()["tool"] = tool_spec;
    d.as_object_mut()["mode"] = ctx.cmd;
    d.as_object_mut()["tier"] = tier;
    d.as_object_mut()["tool_root"] = tool_root;
    d.as_object_mut()["entry_script"] = entry_script;
    d.as_object_mut()["version"] = resolved_version;
    d.as_object_mut()["requires_editor"] = requires_editor;
    if (!resource_pack.empty()) d.as_object_mut()["resource_pack"] = resource_pack;
    d.as_object_mut()["godot_bin"] = godot_bin;
    d.as_object_mut()["args"] = ctx.req.contains("args") ? ctx.req.at_or_null("args") : JsonValue::array();
    d.as_object_mut()["approved"] = true;

    if (should_execute && !entry_script.empty() && !godot_bin.empty()) {
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
        std::vector<std::string> argv_storage;
        argv_storage.push_back(godot_bin);
        argv_storage.push_back("--headless");
        if (requires_editor) argv_storage.push_back("--editor");
        argv_storage.push_back("--path");
        argv_storage.push_back(ctx.project_root.string());
        argv_storage.push_back("--script");
        argv_storage.push_back(entry_script);
        argv_storage.push_back("--");
        if (ctx.req.contains("args") && ctx.req.at_or_null("args").is_array()) {
            for (const auto& arg_item : ctx.req.at_or_null("args").as_array()) {
                argv_storage.push_back(arg_item.as_string());
            }
        }
        int tool_exit_code = 0;
        std::string tool_stdout;
        std::string tool_stderr;
        std::string spawn_err;
        if (!spawn_and_capture(argv_storage, tool_root, tool_exit_code, tool_stdout, tool_stderr, spawn_err)) {
            if (!temp_ephemeral_dir.empty()) {
                std::string cleanup_err;
                safe_remove_path(temp_ephemeral_dir, cleanup_err);
            }
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", spawn_err);
        }
        d.as_object_mut()["executed"] = true;
        d.as_object_mut()["tool_exit_code"] = int64_t(tool_exit_code);
        d.as_object_mut()["tool_stdout"] = tool_stdout;
        d.as_object_mut()["tool_stderr"] = tool_stderr;
#else
        if (!temp_ephemeral_dir.empty()) {
            std::string cleanup_err;
            safe_remove_path(temp_ephemeral_dir, cleanup_err);
        }
        return CommandResult::fail(
            ctx.cmd, 4, "ERR_UNSUPPORTED_OPERATION",
            "Spawning external Godot binary is unsupported on this platform"
        );
#endif
    }

    if (!temp_ephemeral_dir.empty()) {
        std::string cleanup_err;
        safe_remove_path(temp_ephemeral_dir, cleanup_err);
        d.as_object_mut()["ephemeral_cleaned"] = true;
    }
    return CommandResult::success(ctx.cmd, std::move(d));
}

}
