#include "engine_internal.hpp"
#include "gdpmrc.hpp"
#include "schema_validator.hpp"
#include "sha256.hpp"
#include "zip_guard.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <sstream>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <csignal>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace gdpm {

std::string iso8601_now() {
    auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm_utc{};
#if defined(_WIN32)
    gmtime_s(&tm_utc, &now);
#else
    gmtime_r(&now, &tm_utc);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
    return buf;
}

int64_t read_live_editor_pid(const fs::path& project_root) {
#if defined(__EMSCRIPTEN__)
    (void)project_root;
    return 0;
#else
    std::string raw_pid;
    if (!read_file_text(project_root / ".godot_pm" / "editor.pid", raw_pid)) {
        return 0;
    }
    std::string trimmed_pid = GdpmRcConfig::trim(raw_pid);
    if (trimmed_pid.empty()) {
        return 0;
    }
    int64_t pid_value = 0;
    try {
        size_t parsed_len = 0;
        long long parsed = std::stoll(trimmed_pid, &parsed_len, 10);
        if (parsed_len != trimmed_pid.size() || parsed <= 0) {
            return 0;
        }
        pid_value = static_cast<int64_t>(parsed);
    } catch (...) {
        return 0;
    }
#if !defined(_WIN32)
    if (::kill(static_cast<pid_t>(pid_value), 0) == 0 || errno == EPERM) {
        return pid_value;
    }
    return 0;
#else
    HANDLE proc = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid_value));
    if (!proc) return 0;
    DWORD exit_code = 0;
    bool alive = ::GetExitCodeProcess(proc, &exit_code) && exit_code == STILL_ACTIVE;
    ::CloseHandle(proc);
    return alive ? pid_value : 0;
#endif
#endif
}

void emit_editor_reload_signal(
    const fs::path& project_root,
    const std::string& command,
    const std::string& manifest_hash
) {
    int64_t editor_pid = read_live_editor_pid(project_root);
    if (editor_pid <= 0) {
        return;
    }
    JsonValue signal = JsonValue::object();
    auto& fields = signal.as_object_mut();
    fields["schema_version"] = int64_t(1);
    fields["command"] = command;
    fields["manifest_hash"] = manifest_hash;
    fields["timestamp"] = iso8601_now();
    fields["editor_pid"] = editor_pid;
    std::string write_error;
    write_file_atomic(project_root / ".godot_pm" / "reload_signal.json", dump_json(signal), write_error);
}

bool resolve_install_root_safe(
    const fs::path& project_root,
    const JsonValue& manifest,
    fs::path& out_path,
    std::string& err_out
) {
    std::string raw = manifest.get_string("install_root", "res://addons");
    if (!is_safe_res_install_root(raw)) {
        err_out = "Unsafe install_root '" + raw + "': must be a relative res:// path inside the project";
        return false;
    }
    std::string rel = raw.substr(6);
    std::error_code ec;
    fs::path base_canon = fs::weakly_canonical(project_root, ec);
    if (ec) base_canon = project_root.lexically_normal();
    fs::path target = (base_canon / rel).lexically_normal();
    auto base_it = base_canon.begin();
    auto target_it = target.begin();
    for (; base_it != base_canon.end(); ++base_it, ++target_it) {
        if (target_it == target.end() || *base_it != *target_it) {
            err_out = "install_root escapes project_root: " + raw;
            return false;
        }
    }
    out_path = target;
    return true;
}

fs::path resolve_store_dir(
    const fs::path& project_root,
    const JsonValue& manifest,
    const std::string& override_dir
) {
    if (!override_dir.empty()) return fs::path(override_dir);
    if (const char* env_store = std::getenv("GDPM_STORE_DIR"); env_store && *env_store) {
        return fs::path(env_store);
    }
    std::string ms = manifest.get_string("store_dir", "");
    if (!ms.empty()) return fs::path(ms);
    if (const char* home = std::getenv("HOME"); home && *home) {
#if defined(__APPLE__)
        return fs::path(home) / "Library" / "gdpm" / "store";
#else
        return fs::path(home) / ".local" / "share" / "gdpm" / "store";
#endif
    }
#if defined(_WIN32)
    if (const char* local_app_data = std::getenv("LOCALAPPDATA"); local_app_data && *local_app_data) {
        return fs::path(local_app_data) / "gdpm" / "store";
    }
    if (const char* user_profile = std::getenv("USERPROFILE"); user_profile && *user_profile) {
        return fs::path(user_profile) / "AppData" / "Local" / "gdpm" / "store";
    }
#endif
    return project_root / ".godot_pm" / "store";
}

std::string compute_manifest_hash(const JsonValue& manifest) {
    JsonValue sub = JsonValue::object();
    auto& o = sub.as_object_mut();
    o["godot_version"] = manifest.get_string("godot_version", ">=4.7.0 <5.0.0");
    o["engine_flavor"] = manifest.get_string("engine_flavor", "any");
    o["install_root"] = manifest.get_string("install_root", "res://addons");
    o["registries"] = manifest.contains("registries") ? manifest.at_or_null("registries") : JsonValue::object();
    o["dependencies"] = manifest.contains("dependencies") ? manifest.at_or_null("dependencies") : JsonValue::object();
    o["dev_dependencies"] = manifest.contains("dev_dependencies") ? manifest.at_or_null("dev_dependencies") : JsonValue::object();
    o["overrides"] = manifest.contains("overrides") ? manifest.at_or_null("overrides") : JsonValue::object();
    return "sha256:" + sha256_string(dump_json_compact(sub));
}

std::string build_manifest_hash_or_empty(const fs::path& project_root) {
    std::string raw_manifest;
    if (!read_file_text(project_root / "godot.json", raw_manifest)) {
        return "";
    }
    try {
        return compute_manifest_hash(parse_json(raw_manifest));
    } catch (...) {
        return "";
    }
}

void sync_project_godot_plugin(const fs::path& project_root, const std::string& res_cfg_path, bool enable) {
    if (res_cfg_path.find('"') != std::string::npos || res_cfg_path.find('\n') != std::string::npos ||
        res_cfg_path.find('\r') != std::string::npos) {
        return;
    }
    fs::path pg = project_root / "project.godot";
    std::string raw;
    if (!read_file_text(pg, raw)) return;

    std::vector<std::string> lines;
    std::stringstream ss(raw);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }

    int sec_idx = -1, enabled_idx = -1, sec_end = static_cast<int>(lines.size());
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        std::string t = GdpmRcConfig::trim(lines[i]);
        if (t == "[editor_plugins]") { sec_idx = i; continue; }
        if (sec_idx >= 0 && !t.empty() && t.front() == '[') { sec_end = i; break; }
        if (sec_idx >= 0 && t.rfind("enabled=", 0) == 0) { enabled_idx = i; }
    }

    std::vector<std::string> items;
    if (enabled_idx >= 0) {
        const std::string& el = lines[enabled_idx];
        auto lp = el.find('('), rp = el.rfind(')');
        if (lp != std::string::npos && rp != std::string::npos && rp > lp + 1) {
            std::string inner = el.substr(lp + 1, rp - lp - 1);
            std::stringstream iss(inner);
            std::string tok;
            while (std::getline(iss, tok, ',')) {
                std::string u = GdpmRcConfig::unquote(tok);
                if (!u.empty()) items.push_back(u);
            }
        }
    }

    bool changed = false;
    if (enable) {
        if (std::find(items.begin(), items.end(), res_cfg_path) == items.end()) {
            items.push_back(res_cfg_path);
            changed = true;
        }
    } else {
        auto it = std::remove(items.begin(), items.end(), res_cfg_path);
        if (it != items.end()) { items.erase(it, items.end()); changed = true; }
    }
    if (!changed) return;

    std::string new_line = "enabled=PackedStringArray(";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) new_line += ", ";
        new_line += "\"" + items[i] + "\"";
    }
    new_line += ")";

    if (enabled_idx >= 0) {
        lines[enabled_idx] = new_line;
    } else if (sec_idx >= 0) {
        lines.insert(lines.begin() + sec_end, new_line);
    } else {
        if (!lines.empty() && !lines.back().empty()) lines.push_back("");
        lines.push_back("[editor_plugins]");
        lines.push_back(new_line);
    }

    std::string out;
    for (const auto& l : lines) { out += l; out.push_back('\n'); }
    std::string werr;
    write_file_atomic(pg, out, werr);
}

JsonValue make_remediation(const std::string& action, const std::string& desc, const std::string& cmd, bool safe_auto) {
    JsonValue r = JsonValue::object();
    r.as_object_mut()["action"] = action;
    r.as_object_mut()["description"] = desc;
    if (!cmd.empty()) r.as_object_mut()["command"] = cmd;
    r.as_object_mut()["safe_auto"] = safe_auto;
    return r;
}

bool load_and_parse_json_file(const fs::path& path, JsonValue& out_doc, std::string& err_out) {
    std::string raw;
    if (!read_file_text(path, raw)) {
        err_out = "Cannot read file: " + path.string();
        return false;
    }
    try {
        out_doc = parse_json(raw);
        return true;
    } catch (const std::exception& e) {
        err_out = std::string("JSON parse error in ") + path.string() + ": " + e.what();
        return false;
    }
}

bool load_validated_manifest(const fs::path& project_root, JsonValue& out_manifest, std::string& err_out) {
    if (!load_and_parse_json_file(project_root / "godot.json", out_manifest, err_out)) {
        return false;
    }
    auto violations = validate_godot_manifest(out_manifest);
    if (!violations.empty()) {
        err_out = violations[0].message;
        return false;
    }
    return true;
}

bool atomic_swap_directory(
    const fs::path& staging,
    const fs::path& dest,
    const fs::path& backup,
    std::string& err_out
) {
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    bool backed_up = false;
    auto st = fs::symlink_status(dest, ec);
    if (!ec && fs::exists(st)) {
        std::string rerr;
        if (fs::is_symlink(st)) {
            if (!safe_remove_path(dest, rerr)) {
                err_out = rerr;
                return false;
            }
        } else {
            fs::create_directories(backup.parent_path(), ec);
            safe_remove_path(backup, rerr);
            fs::rename(dest, backup, ec);
            if (ec) {
                err_out = "Failed moving existing directory to backup: " + ec.message();
                return false;
            }
            backed_up = true;
        }
    }
    fs::rename(staging, dest, ec);
    if (ec) {
        std::error_code restore_ec;
        if (backed_up && fs::exists(fs::symlink_status(backup, restore_ec))) {
            fs::rename(backup, dest, restore_ec);
        }
        err_out = "Atomic swap failed: " + ec.message();
        return false;
    }
    if (backed_up) {
        std::string rerr;
        safe_remove_path(backup, rerr);
    }
    return true;
}

void synthesize_missing_uids(const fs::path& pkg_dir, const std::string& pkg_id, const JsonValue& files_map) {
    if (!files_map.is_object()) return;
    std::string rerr;
    for (const auto& [rel, _] : files_map.as_object()) {
        bool is_script = (rel.size() > 3 && rel.substr(rel.size() - 3) == ".gd") ||
                         (rel.size() > 9 && rel.substr(rel.size() - 9) == ".gdshader");
        if (is_script && !files_map.contains(rel + ".uid")) {
            write_file_atomic(pkg_dir / (rel + ".uid"), synthesize_godot_uid(pkg_id, rel) + "\n", rerr);
        }
    }
}

std::string detect_single_root_prefix(const std::vector<std::string>& entry_names) {
    if (entry_names.empty()) return "";
    auto slash = entry_names[0].find('/');
    if (slash == std::string::npos) return "";
    std::string cand = entry_names[0].substr(0, slash + 1);
    for (const auto& name : entry_names) {
        if (name.rfind(cand, 0) != 0) return "";
    }
    return cand;
}

bool is_file_url(const std::string& url) {
    return extract_scheme_lower(url) == "file";
}

bool is_remote_origin_url(const std::string& url, const std::map<std::string, std::string>& mirrors) {
    if (url.empty()) return false;
    bool crossed = false;
    std::string effective = rewrite_mirror_url(url, mirrors, crossed);
    std::string scheme = extract_scheme_lower(effective);
    return scheme == "http" || scheme == "https";
}

void apply_pagination_array(
    JsonValue& out_obj,
    const std::string& items_key,
    std::vector<JsonValue> all_items,
    int64_t limit,
    int64_t cursor
) {
    int64_t safe_limit = std::max<int64_t>(0, limit);
    int64_t safe_cursor = std::max<int64_t>(0, cursor);
    int64_t total_count = static_cast<int64_t>(all_items.size());
    int64_t start_index = std::min<int64_t>(safe_cursor, total_count);
    int64_t end_index = std::min<int64_t>(start_index + safe_limit, total_count);
    JsonValue page = JsonValue::array();
    for (int64_t i = start_index; i < end_index; ++i) {
        page.as_array_mut().push_back(std::move(all_items[static_cast<size_t>(i)]));
    }
    bool truncated = end_index < total_count;
    out_obj.as_object_mut()[items_key] = std::move(page);
    out_obj.as_object_mut()["total_count"] = total_count;
    out_obj.as_object_mut()["truncated"] = truncated;
    out_obj.as_object_mut()["next_cursor"] = truncated ? JsonValue(end_index) : JsonValue(nullptr);
}

std::string sanitize_pkg_slug(const std::string& raw) {
    std::string slug;
    for (unsigned char ch : raw) {
        if (std::isalnum(ch)) slug.push_back(static_cast<char>(std::tolower(ch)));
        else if ((ch == '-' || ch == '_' || ch == ' ') && !slug.empty()) slug.push_back('_');
    }
    while (!slug.empty() && (slug.back() == '_' || slug.back() == '-')) slug.pop_back();
    if (slug.size() > 64) slug.resize(64);
    return slug;
}

}
