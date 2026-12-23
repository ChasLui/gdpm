#include "engine.hpp"
#include "cas_linker.hpp"
#include "embedded_schemas.hpp"
#include "gdpmrc.hpp"
#include "http_client.hpp"
#include "resolver.hpp"
#include "schema_validator.hpp"
#include "semver.hpp"
#include "sha256.hpp"
#include "zip_guard.hpp"
#include "../targets/libgodot_host/libgodot_host.hpp"
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <iostream>
#if !defined(__EMSCRIPTEN__)
#include <mutex>
#endif
#include <set>
#if !defined(__EMSCRIPTEN__)
#include <thread>
#endif
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <csignal>
#include <sys/wait.h>
#endif

namespace gdpm {

namespace {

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
    return pid_value;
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

std::string build_manifest_hash_or_empty(const fs::path& project_root);

fs::path resolve_install_root(const fs::path& project_root, const JsonValue& manifest) {
    std::string ir = manifest.get_string("install_root", "res://addons");
    if (ir.rfind("res://", 0) == 0) ir = ir.substr(6);
    return project_root / ir;
}

fs::path resolve_store_dir(const fs::path& project_root, const JsonValue& manifest, const std::string& override_dir) {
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

// Compute canonical manifest_hash (strictly excluding $schema; including engine_flavor & install_root)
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

// Atomically add or remove a plugin.cfg res:// path inside project.godot [editor_plugins] enabled=PackedStringArray(...)
void sync_project_godot_plugin(const fs::path& project_root, const std::string& res_cfg_path, bool enable) {
    if (res_cfg_path.find('"') != std::string::npos || res_cfg_path.find('\n') != std::string::npos || res_cfg_path.find('\r') != std::string::npos) return;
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

std::string build_ts_types() {
    return R"(// Auto-generated by gdpm schema --format ts
export type EngineFlavor = "any" | "standard" | "mono";
export type PackageRuntime = "gdscript" | "csharp" | "cpp" | "wasm" | "hybrid";
export type ImportMethod = "auto" | "clone" | "hardlink" | "copy" | "virtual_link";

export interface DepSpec {
  source?: "registry" | "github" | "local" | "assetlib" | "asset_store";
  repo?: string;
  registry?: string;
  version?: string;
  asset_id?: string;
  store_url?: string;
  subfolder?: string;
  exclude?: string[];
  auto_enable?: boolean;
  path?: string;
  link?: boolean;
}

export interface GodotManifest {
  $schema?: string;
  name: string;
  version: string;
  godot_version?: string;
  engine_flavor?: EngineFlavor;
  runtime?: PackageRuntime;
  install_root?: string;
  cache_dir?: string;
  store_dir?: string;
  import_method?: ImportMethod;
  registries?: Record<string, string>;
  dependencies?: Record<string, DepSpec>;
  dev_dependencies?: Record<string, DepSpec>;
  overrides?: Record<string, string | DepSpec>;
  bin?: Record<string, string>;
  requires_editor?: boolean;
  executable_paths?: string[];
  resource_pack?: string;
  x_metadata?: Record<string, unknown>;
}

export interface PlanOperation {
  action: "add" | "keep" | "remove" | "update";
  pkg_id: string;
  version?: string;
  source?: string;
  installed?: boolean;
}

export interface RiskSummary {
  tool_scripts: string[];
  editor_plugins: string[];
  gdextensions: string[];
  executable_paths: string[];
  requires_editor: boolean;
}

export interface GdpmPlanData {
  plan_hash: string;
  manifest_hash: string;
  operations: PlanOperation[];
  risk_summary: RiskSummary;
}

export interface InspectData {
  name: string;
  version: string;
  manifest_hash: string;
  lockfile_synced: boolean;
  host_godot_version: string;
  host_engine_flavor: string;
  ejected_packages: string[];
  editor_running: boolean;
  packages: Record<string, unknown>;
  total_count?: number;
  truncated?: boolean;
  next_cursor?: number | null;
}

export interface SearchResultItem {
  name: string;
  latest: string;
  description: string;
}

export interface SearchData {
  query: string;
  results: SearchResultItem[];
  total_count: number;
  truncated: boolean;
  next_cursor: number | null;
}

export interface OutdatedItem {
  package: string;
  current: string;
  wanted: string;
}

export interface OutdatedData {
  outdated: OutdatedItem[];
  total_count: number;
  truncated: boolean;
  next_cursor: number | null;
}

export interface StoreStatusData {
  store_root: string;
  objects: number;
  total_bytes: number;
  registered_projects: number;
}

export interface ErrorCatalogEntry {
  code: string;
  exit_code: number;
  action: string;
  description: string;
  command?: string;
  safe_auto: boolean;
}

export interface GdpmEnvelope<T = unknown> {
  schema_version: 1;
  command: string;
  gdpm_version: string;
  ok: boolean;
  exit_code: 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 130;
  duration_ms: number;
  data: T | null;
  warnings: string[];
  error: null | {
    code: string;
    message: string;
    context: Record<string, unknown>;
    remediation: Array<{ action: string; description: string; command?: string; safe_auto: boolean }>;
  };
}
)";
}

std::string build_pyi_types() {
    return R"(# Auto-generated by gdpm schema --format pyi
from typing import Any, Dict, List, Literal, Optional, TypedDict

EngineFlavor = Literal["any", "standard", "mono"]
ImportMethod = Literal["auto", "clone", "hardlink", "copy", "virtual_link"]

class Remediation(TypedDict, total=False):
    action: str
    description: str
    command: str
    safe_auto: bool

class PlanOperation(TypedDict, total=False):
    action: Literal["add", "keep", "remove", "update"]
    pkg_id: str
    version: str
    source: str
    installed: bool

class RiskSummary(TypedDict):
    tool_scripts: List[str]
    editor_plugins: List[str]
    gdextensions: List[str]
    executable_paths: List[str]
    requires_editor: bool

class GdpmPlanData(TypedDict):
    plan_hash: str
    manifest_hash: str
    operations: List[PlanOperation]
    risk_summary: RiskSummary

class InspectData(TypedDict, total=False):
    name: str
    version: str
    manifest_hash: str
    lockfile_synced: bool
    host_godot_version: str
    host_engine_flavor: str
    ejected_packages: List[str]
    editor_running: bool
    packages: Dict[str, Any]
    total_count: int
    truncated: bool
    next_cursor: Optional[int]

class SearchData(TypedDict):
    query: str
    results: List[Dict[str, str]]
    total_count: int
    truncated: bool
    next_cursor: Optional[int]

class OutdatedData(TypedDict):
    outdated: List[Dict[str, str]]
    total_count: int
    truncated: bool
    next_cursor: Optional[int]

class StoreStatusData(TypedDict):
    store_root: str
    objects: int
    total_bytes: int
    registered_projects: int

class ErrorCatalogEntry(TypedDict, total=False):
    code: str
    exit_code: int
    action: str
    description: str
    command: str
    safe_auto: bool

class GdpmError(TypedDict):
    code: str
    message: str
    context: Dict[str, Any]
    remediation: List[Remediation]

class GdpmEnvelope(TypedDict):
    schema_version: Literal[1]
    command: str
    gdpm_version: str
    ok: bool
    exit_code: int
    duration_ms: int
    data: Optional[Any]
    warnings: List[str]
    error: Optional[GdpmError]
)";
}

}

Engine::Engine(const JsonValue& config) {
    if (config.is_object()) {
        host_godot_version_ = config.get_string("host_godot_version", "4.7.2");
        host_engine_flavor_ = config.get_string("host_engine_flavor", "standard");
    }
}

CommandResult Engine::execute(const JsonValue& req, gdpm_progress_cb cb, void* ud) {
    CommandResult result = execute_internal(req, cb, ud);
    if (result.ok && req.contains("fields") && !req.get_string("fields").empty() && result.data.is_object()) {
        result.data = project_json_fields(result.data, req.get_string("fields"));
    }
    return result;
}

CommandResult Engine::execute_internal(const JsonValue& req, gdpm_progress_cb cb, void* ud) {
    auto emit_progress = [&](const char* stage, uint64_t current, uint64_t total) {
        if (cb) cb(stage, current, total, ud);
    };
    std::string cmd = req.get_string("command", "");
    fs::path project_root = fs::path(req.get_string("project", "."));
    std::string store_override = req.get_string("store_dir", "");
    bool offline = req.get_bool("offline", false);
    bool dry_run = req.get_bool("dry_run", false);
    bool production = req.get_bool("production", false);
    bool force = req.get_bool("force", false);

    if (req.contains("host_godot_version")) host_godot_version_ = req.get_string("host_godot_version", host_godot_version_);
    if (req.contains("host_engine_flavor")) host_engine_flavor_ = req.get_string("host_engine_flavor", host_engine_flavor_);

    if (cmd.empty()) {
        return CommandResult::fail("unknown", 2, "ERR_INVALID_ARGS", "Missing command");
    }

    // 1. INIT
    if (cmd == "init") {
        std::error_code iec;
        if (!force && fs::exists(project_root / "godot.json", iec)) {
            return CommandResult::fail(cmd, 5, "ERR_USER_REJECTED", "godot.json already exists; pass --force to overwrite");
        }
        std::string name = req.get_string("name", "");
        if (name.empty()) {
            std::string pg_raw;
            if (read_file_text(project_root / "project.godot", pg_raw)) {
                std::stringstream pgss(pg_raw);
                std::string pl;
                while (std::getline(pgss, pl)) {
                    std::string t = GdpmRcConfig::trim(pl);
                    if (t.rfind("config/name=", 0) == 0) {
                        std::string raw_n = GdpmRcConfig::unquote(t.substr(12));
                        std::string slug;
                        for (unsigned char c : raw_n) {
                            if (std::isalnum(c)) slug.push_back(static_cast<char>(std::tolower(c)));
                            else if ((c == ' ' || c == '-' || c == '_') && !slug.empty() && slug.back() != '-') slug.push_back('-');
                        }
                        while (!slug.empty() && (slug.back() == '-' || slug.back() == '_')) slug.pop_back();
                        if (is_valid_pkg_id(slug)) name = slug;
                        break;
                    }
                }
            }
        }
        if (name.empty()) name = project_root.filename().string();
        if (name.empty() || !is_valid_pkg_id(name)) name = "my-godot-game";
        std::string template_kind = req.get_string("template", "game");
        bool write_git_config = req.get_bool("write_git_config", false);
        JsonValue m = JsonValue::object();
        auto& mo = m.as_object_mut();
        mo["$schema"] = std::string("./.godot_pm/schemas/godot.schema.json");
        mo["name"] = name;
        mo["version"] = std::string("0.1.0");
        mo["godot_version"] = std::string(">=4.7.0 <5.0.0");
        mo["engine_flavor"] = std::string("any");
        mo["runtime"] = std::string("gdscript");
        mo["install_root"] = std::string("res://addons");
        mo["cache_dir"] = std::string(".godot_pm/cache");
        mo["store_dir"] = std::string("");
        mo["import_method"] = std::string("auto");
        mo["registries"] = JsonValue::object();
        mo["dependencies"] = JsonValue::object();
        mo["dev_dependencies"] = JsonValue::object();
        mo["overrides"] = JsonValue::object();
        if (template_kind == "tool") {
            JsonValue bin_obj = JsonValue::object();
            bin_obj.as_object_mut()[name] = std::string("bin/cli.gd");
            mo["bin"] = std::move(bin_obj);
            mo["requires_editor"] = false;
        } else if (template_kind == "addon") {
            mo["executable_paths"] = JsonValue::array();
        }

        ensure_gdignore(project_root / ".godot_pm");
        std::string err;
        if (!write_file_atomic(project_root / "godot.json", dump_json(m), err)) {
            return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", err);
        }
        JsonValue d = JsonValue::object();
        d.as_object_mut()["manifest"] = (project_root / "godot.json").string();
        d.as_object_mut()["gdignore"] = (project_root / ".godot_pm" / ".gdignore").string();
        d.as_object_mut()["template"] = template_kind;
        if (write_git_config) {
            std::string existing_ignore;
            read_file_text(project_root / ".gitignore", existing_ignore);
            if (existing_ignore.find(".godot_pm/") == std::string::npos) {
                if (!existing_ignore.empty() && existing_ignore.back() != '\n') existing_ignore.push_back('\n');
                existing_ignore += ".godot_pm/\n.gdpmrc\naddons/*\n!addons/gdpm/\n";
                write_file_atomic(project_root / ".gitignore", existing_ignore, err);
            }
            std::string existing_attrs;
            read_file_text(project_root / ".gitattributes", existing_attrs);
            if (existing_attrs.find("godot-lock.json") == std::string::npos) {
                if (!existing_attrs.empty() && existing_attrs.back() != '\n') existing_attrs.push_back('\n');
                existing_attrs += "godot-lock.json text eol=lf linguist-generated=true\n";
                write_file_atomic(project_root / ".gitattributes", existing_attrs, err);
            }
            d.as_object_mut()["git_config_written"] = true;
        }
        return CommandResult::success(cmd, std::move(d));
    }

    if (cmd == "schema") {
        std::string fmt = req.get_string("format", "jsonschema");
        std::string target_name = req.get_string("target", "godot");
        std::string out_dir = req.get_string("out", "");
        std::string content;
        JsonValue written = JsonValue::array();
        if (fmt == "ts") {
            content = build_ts_types();
            if (!out_dir.empty()) {
                std::string err;
                if (!write_file_atomic(fs::path(out_dir), content, err)) return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", err);
                written.as_array_mut().push_back(out_dir);
            }
        } else if (fmt == "pyi") {
            content = build_pyi_types();
            if (!out_dir.empty()) {
                std::string err;
                if (!write_file_atomic(fs::path(out_dir), content, err)) return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", err);
                written.as_array_mut().push_back(out_dir);
            }
        } else {
            bool matched = false;
            for (const auto& sd : embedded_schemas()) {
                if (target_name == "all" || target_name == sd.key) {
                    matched = true;
                    std::string schema_text(sd.content);
                    if (content.empty()) content = schema_text;
                    if (!out_dir.empty()) {
                        std::string err;
                        fs::path p = fs::path(out_dir) / sd.filename;
                        if (!write_file_atomic(p, schema_text, err)) return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", err);
                        written.as_array_mut().push_back(p.string());
                    }
                }
            }
            if (!matched) return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Unknown schema target: " + target_name);
        }
        JsonValue d = JsonValue::object();
        d.as_object_mut()["format"] = fmt;
        d.as_object_mut()["target"] = target_name;
        d.as_object_mut()["content"] = content;
        d.as_object_mut()["written"] = std::move(written);
        return CommandResult::success(cmd, std::move(d));
    }

    if (cmd == "validate") {
        std::vector<std::string> targets;
        if (req.contains("files") && req.at_or_null("files").is_array() && !req.at_or_null("files").as_array().empty()) {
            for (const auto& item : req.at_or_null("files").as_array()) {
                if (item.is_string() && !item.as_string().empty()) targets.push_back(item.as_string());
            }
        }
        if (targets.empty()) {
            targets.push_back(req.get_string("file", (project_root / "godot.json").string()));
        }
        bool has_explicit_schema = req.contains("schema") && !req.get_string("schema").empty();
        std::string explicit_schema = has_explicit_schema ? req.get_string("schema") : "";

        if (targets.size() == 1) {
            const std::string& target_file = targets[0];
            std::string schema_kind = has_explicit_schema
                ? explicit_schema
                : detect_schema_kind_for_path(fs::path(target_file).filename().string());
            std::string raw;
            if (!read_file_text(target_file, raw)) {
                return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "Cannot read file: " + target_file);
            }
            JsonValue doc;
            try { doc = parse_json(raw); }
            catch (const std::exception& e) {
                return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", std::string("JSON parse error: ") + e.what());
            }
            bool known_kind = false;
            auto violations = validate_by_schema_kind(schema_kind, doc, known_kind);
            if (!known_kind) {
                return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Unknown schema kind: " + schema_kind);
            }
            if (!violations.empty()) {
                JsonValue ctx = JsonValue::object();
                ctx.as_object_mut()["file"] = target_file;
                ctx.as_object_mut()["schema"] = schema_kind;
                JsonValue arr = JsonValue::array();
                for (const auto& vi : violations) {
                    JsonValue vo = JsonValue::object();
                    vo.as_object_mut()["pointer"] = vi.pointer;
                    vo.as_object_mut()["keyword"] = vi.keyword;
                    vo.as_object_mut()["message"] = vi.message;
                    arr.as_array_mut().push_back(std::move(vo));
                }
                ctx.as_object_mut()["violations"] = std::move(arr);
                JsonValue rem = JsonValue::array();
                rem.as_array_mut().push_back(make_remediation("fix_manifest_field", "Fix the reported JSON Pointer violations in " + target_file, "", false));
                return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID",
                    "Schema validation failed for " + target_file + " (" + std::to_string(violations.size()) + " violations)",
                    std::move(ctx), std::move(rem));
            }
            JsonValue d = JsonValue::object();
            d.as_object_mut()["file"] = target_file;
            d.as_object_mut()["schema"] = schema_kind;
            d.as_object_mut()["valid"] = true;
            return CommandResult::success(cmd, std::move(d));
        }

        JsonValue all_violations = JsonValue::array();
        JsonValue validated_files = JsonValue::array();
        for (const auto& target_file : targets) {
            std::string schema_kind = has_explicit_schema
                ? explicit_schema
                : detect_schema_kind_for_path(fs::path(target_file).filename().string());
            std::string raw;
            if (!read_file_text(target_file, raw)) {
                JsonValue vo = JsonValue::object();
                vo.as_object_mut()["file"] = target_file;
                vo.as_object_mut()["pointer"] = std::string("");
                vo.as_object_mut()["keyword"] = std::string("io");
                vo.as_object_mut()["message"] = "Cannot read file: " + target_file;
                all_violations.as_array_mut().push_back(std::move(vo));
                continue;
            }
            JsonValue doc;
            try { doc = parse_json(raw); }
            catch (const std::exception& e) {
                JsonValue vo = JsonValue::object();
                vo.as_object_mut()["file"] = target_file;
                vo.as_object_mut()["pointer"] = std::string("");
                vo.as_object_mut()["keyword"] = std::string("parse");
                vo.as_object_mut()["message"] = std::string("JSON parse error: ") + e.what();
                all_violations.as_array_mut().push_back(std::move(vo));
                continue;
            }
            bool known_kind = false;
            auto violations = validate_by_schema_kind(schema_kind, doc, known_kind);
            if (!known_kind) {
                return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Unknown schema kind: " + schema_kind);
            }
            for (const auto& vi : violations) {
                JsonValue vo = JsonValue::object();
                vo.as_object_mut()["file"] = target_file;
                vo.as_object_mut()["pointer"] = vi.pointer;
                vo.as_object_mut()["keyword"] = vi.keyword;
                vo.as_object_mut()["message"] = vi.message;
                all_violations.as_array_mut().push_back(std::move(vo));
            }
            JsonValue entry = JsonValue::object();
            entry.as_object_mut()["file"] = target_file;
            entry.as_object_mut()["schema"] = schema_kind;
            entry.as_object_mut()["valid"] = violations.empty();
            validated_files.as_array_mut().push_back(std::move(entry));
        }
        if (!all_violations.as_array().empty()) {
            JsonValue ctx = JsonValue::object();
            ctx.as_object_mut()["files"] = std::move(validated_files);
            ctx.as_object_mut()["violations"] = std::move(all_violations);
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID",
                "Multi-file schema validation failed (" + std::to_string(ctx.at_or_null("violations").as_array().size()) + " violations)",
                std::move(ctx));
        }
        JsonValue d = JsonValue::object();
        d.as_object_mut()["valid"] = true;
        d.as_object_mut()["files"] = std::move(validated_files);
        return CommandResult::success(cmd, std::move(d));
    }

    // 4. OVERRIDE
    if (cmd == "override") {
        std::string pkg = req.get_string("pkg", "");
        std::string ver = req.get_string("version", "");
        bool remove_flag = req.get_bool("remove", false);
        if (!is_valid_pkg_id(pkg) || (!remove_flag && ver.empty())) {
            return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Usage: override <pkg> <version> [--remove]");
        }
        std::string raw;
        if (!read_file_text(project_root / "godot.json", raw)) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found");
        }
        JsonValue m = parse_json(raw);
        if (!m.contains("overrides") || !m.at_or_null("overrides").is_object()) {
            m.as_object_mut()["overrides"] = JsonValue::object();
        }
        if (remove_flag) m.as_object_mut()["overrides"].as_object_mut().erase(pkg);
        else m.as_object_mut()["overrides"].as_object_mut()[pkg] = ver;
        std::string err;
        if (!write_file_atomic(project_root / "godot.json", dump_json(m), err)) {
            return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", err);
        }
        JsonValue d = JsonValue::object();
        d.as_object_mut()["package"] = pkg;
        d.as_object_mut()["removed"] = remove_flag;
        if (!remove_flag) d.as_object_mut()["version"] = ver;
        return CommandResult::success(cmd, std::move(d));
    }

    // 5. STORE STATUS / VERIFY / PRUNE
    if (cmd == "store_status" || cmd == "store_verify" || cmd == "store_prune") {
        JsonValue manifest = JsonValue::object();
        std::string mraw;
        if (read_file_text(project_root / "godot.json", mraw)) {
            try { manifest = parse_json(mraw); } catch (...) {}
        }
        fs::path store_root = resolve_store_dir(project_root, manifest, store_override);
        std::string perm_err;
        if (!is_store_permission_safe(store_root, perm_err)) {
            return CommandResult::fail(cmd, 5, "ERR_STORE_PERMISSION_UNSAFE", perm_err);
        }
        std::error_code ec;
        if (cmd == "store_status") {
            uint64_t obj_count = 0, total_bytes = 0, proj_count = 0;
            if (fs::exists(store_root / "files", ec)) {
                for (const auto& entry : fs::recursive_directory_iterator(store_root / "files", ec)) {
                    if (entry.is_regular_file(ec)) {
                        ++obj_count;
                        total_bytes += entry.file_size(ec);
                    }
                }
            }
            if (fs::exists(store_root / "projects", ec)) {
                for (const auto& entry : fs::directory_iterator(store_root / "projects", ec)) {
                    if (entry.path().extension() == ".json") ++proj_count;
                }
            }
            JsonValue d = JsonValue::object();
            d.as_object_mut()["store_root"] = store_root.string();
            d.as_object_mut()["objects"] = int64_t(obj_count);
            d.as_object_mut()["total_bytes"] = int64_t(total_bytes);
            d.as_object_mut()["registered_projects"] = int64_t(proj_count);
            return CommandResult::success(cmd, std::move(d));
        }
        if (cmd == "store_verify") {
            bool fast = req.get_bool("fast", false);
            bool quarantine = req.get_bool("quarantine", false);
            bool repair = req.get_bool("repair", false);
            std::vector<fs::path> blobs;
            if (fs::exists(store_root / "files", ec)) {
                for (const auto& entry : fs::recursive_directory_iterator(store_root / "files", ec)) {
                    if (entry.is_regular_file(ec)) blobs.push_back(entry.path());
                }
            }
            std::vector<std::string> bad_list;
            if (!fast && !blobs.empty()) {
                emit_progress("verify", 0, static_cast<uint64_t>(blobs.size()));
#if defined(__EMSCRIPTEN__)
                for (const auto& bp : blobs) {
                    std::string expected = bp.parent_path().filename().string() + bp.filename().string();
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
                            std::string expected = bp.parent_path().filename().string() + bp.filename().string();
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
                emit_progress("verify", static_cast<uint64_t>(blobs.size()), static_cast<uint64_t>(blobs.size()));
            }
            if (!bad_list.empty()) {
                std::set<std::string> bad_set(bad_list.begin(), bad_list.end());
                JsonValue quarantined = JsonValue::array();
                if (quarantine || repair) {
                    fs::path qdir = store_root / "quarantine";
                    fs::create_directories(qdir, ec);
                    for (const auto& bad_sha : bad_list) {
                        fs::path src_blob = cas_blob_path(store_root, bad_sha);
                        fs::path dst_q = qdir / bad_sha;
                        std::error_code qec;
                        if (fs::exists(src_blob, qec)) {
#if !defined(_WIN32)
                            ::chmod(src_blob.c_str(), 0644);
#endif
                            fs::remove(dst_q, qec);
                            fs::rename(src_blob, dst_q, qec);
                            if (qec) {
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
                    if (read_file_text(project_root / "godot-lock.json", lock_raw)) {
                        try {
                            JsonValue lock_doc = parse_json(lock_raw);
                            GdpmRcConfig rc = GdpmRcConfig::load(project_root);
                            if (lock_doc.contains("packages") && lock_doc.at_or_null("packages").is_object()) {
                                for (const auto& [pkg_id, pkg_meta] : lock_doc.at_or_null("packages").as_object()) {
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
                                    if (dl_url.empty()) continue;
                                    fs::path tmp_zip = project_root / ".godot_pm" / "tmp" / (pkg_id + ".repair.zip");
                                    fs::create_directories(tmp_zip.parent_path(), ec);
                                    auto dl_resp = http_get(dl_url, {}, tmp_zip.string(), rc.mirrors, rc.request_timeout_sec, "", rc.max_retries);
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
                        emit_progress("done", static_cast<uint64_t>(blobs.size()), static_cast<uint64_t>(blobs.size()));
                        JsonValue d = JsonValue::object();
                        d.as_object_mut()["store_root"] = store_root.string();
                        d.as_object_mut()["checked"] = int64_t(blobs.size());
                        d.as_object_mut()["fast"] = fast;
                        d.as_object_mut()["corrupted"] = int64_t(0);
                        d.as_object_mut()["quarantined"] = std::move(quarantined);
                        d.as_object_mut()["repaired"] = repaired_count;
                        return CommandResult::success(cmd, std::move(d));
                    }
                }
                JsonValue corrupted = JsonValue::array();
                for (const auto& b : bad_list) corrupted.as_array_mut().push_back(b);
                JsonValue ctx = JsonValue::object();
                ctx.as_object_mut()["corrupted"] = std::move(corrupted);
                if (quarantine || repair) {
                    ctx.as_object_mut()["quarantined"] = std::move(quarantined);
                }
                if (repair) {
                    ctx.as_object_mut()["repaired"] = repaired_count;
                }
                return CommandResult::fail(cmd, 5, "ERR_HASH_MISMATCH", "Corrupted CAS blobs detected", std::move(ctx));
            }
            emit_progress("done", static_cast<uint64_t>(blobs.size()), static_cast<uint64_t>(blobs.size()));
            JsonValue d = JsonValue::object();
            d.as_object_mut()["store_root"] = store_root.string();
            d.as_object_mut()["checked"] = int64_t(blobs.size());
            d.as_object_mut()["fast"] = fast;
            d.as_object_mut()["corrupted"] = int64_t(0);
            return CommandResult::success(cmd, std::move(d));
        }
        // store_prune (files + trees + stale tmp cleanup)
        ScopedFileLock slock;
        std::string lerr;
        if (!slock.lock(store_root / ".lock", lerr)) {
            return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", lerr);
        }
        int64_t max_age_days = req.get_int("max_age_days", 14);
        int64_t ttl_sec = force ? 0 : (max_age_days * 86400);
        constexpr int64_t kActiveWindowSec = 600; // 10-min hard protection window

        std::set<std::string> live_hashes, live_trees;
        if (fs::exists(store_root / "projects", ec)) {
            for (const auto& pe : fs::directory_iterator(store_root / "projects", ec)) {
                std::string praw;
                if (!read_file_text(pe.path(), praw)) continue;
                try {
                    JsonValue pj = parse_json(praw);
                    fs::path lf = pj.get_string("lockfile");
                    if (!fs::exists(lf, ec)) {
                        if (!dry_run) fs::remove(pe.path(), ec);
                        continue;
                    }
                    if (pj.contains("referenced_hashes") && pj.at_or_null("referenced_hashes").is_array()) {
                        for (const auto& h : pj.at_or_null("referenced_hashes").as_array()) live_hashes.insert(h.as_string());
                    }
                    if (pj.contains("referenced_trees") && pj.at_or_null("referenced_trees").is_array()) {
                        for (const auto& t : pj.at_or_null("referenced_trees").as_array()) live_trees.insert(t.as_string());
                    }
                } catch (...) {}
            }
        }
        uint64_t pruned = 0, pruned_trees = 0, pruned_tmp = 0, pruned_dlx = 0, retained_window = 0, retained_nlink = 0;
        if (fs::exists(store_root / "files", ec)) {
            for (const auto& entry : fs::recursive_directory_iterator(store_root / "files", ec)) {
                if (!entry.is_regular_file(ec)) continue;
                std::string h = entry.path().parent_path().filename().string() + entry.path().filename().string();
                if (live_hashes.count(h)) continue;
                if (get_link_count(entry.path()) > 1) { ++retained_nlink; continue; }
                int64_t age = file_age_seconds(entry.path());
                if (age < kActiveWindowSec || age < ttl_sec) { ++retained_window; continue; }
                if (!dry_run) fs::remove(entry.path(), ec);
                ++pruned;
            }
        }
        if (fs::exists(store_root / "trees", ec)) {
            for (const auto& te : fs::directory_iterator(store_root / "trees", ec)) {
                std::string tname = te.path().filename().string();
                if (live_trees.count(tname)) continue;
                int64_t age = file_age_seconds(te.path());
                if (age < kActiveWindowSec || age < ttl_sec) { ++retained_window; continue; }
                std::string rerr;
                if (!dry_run) safe_remove_path(te.path(), rerr);
                ++pruned_trees;
            }
        }
        if (fs::exists(store_root / "tmp", ec)) {
            for (const auto& tmp_e : fs::directory_iterator(store_root / "tmp", ec)) {
                if (file_age_seconds(tmp_e.path()) >= kActiveWindowSec) {
                    std::string rerr;
                    if (!dry_run) safe_remove_path(tmp_e.path(), rerr);
                    ++pruned_tmp;
                }
            }
        }
        fs::path dlx_cache = req.contains("cache_dir") && !req.get_string("cache_dir").empty()
            ? fs::path(req.get_string("cache_dir"))
            : (project_root / ".godot_pm" / "dlx_cache");
        if (fs::exists(dlx_cache, ec) && fs::is_directory(dlx_cache, ec)) {
            for (const auto& dlx_entry : fs::directory_iterator(dlx_cache, ec)) {
                if (!dlx_entry.is_directory(ec)) continue;
                int64_t age = file_age_seconds(dlx_entry.path());
                if (age < kActiveWindowSec || age < ttl_sec) { ++retained_window; continue; }
                std::string rerr;
                if (!dry_run) safe_remove_path(dlx_entry.path(), rerr);
                ++pruned_dlx;
            }
        }
        JsonValue d = JsonValue::object();
        d.as_object_mut()["pruned"] = int64_t(pruned);
        d.as_object_mut()["pruned_trees"] = int64_t(pruned_trees);
        d.as_object_mut()["pruned_tmp"] = int64_t(pruned_tmp);
        d.as_object_mut()["pruned_dlx"] = int64_t(pruned_dlx);
        d.as_object_mut()["retained_active_window"] = int64_t(retained_window);
        d.as_object_mut()["retained_nlink"] = int64_t(retained_nlink);
        d.as_object_mut()["dry_run"] = dry_run;
        return CommandResult::success(cmd, std::move(d));
    }

    // 6. PACK (Plugin Author Bundler)
    if (cmd == "pack") {
        std::string mraw;
        if (!read_file_text(project_root / "godot.json", mraw)) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found");
        }
        JsonValue manifest = parse_json(mraw);
        auto v = validate_godot_manifest(manifest);
        if (!v.empty()) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", v[0].message);
        }
        bool strict = req.get_bool("strict", false);
        std::string out_dir = req.get_string("out", (project_root / "dist").string());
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
        if (read_file_text(project_root / "plugin.cfg", plugin_cfg_raw)) {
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
                            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "Strict pack failed: " + mismatch_msg);
                        }
                    }
                    break;
                }
            }
        }
        std::map<std::string, std::vector<uint8_t>> zip_files;
        JsonValue files_meta = JsonValue::object();
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(project_root, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            auto rel = fs::relative(entry.path(), project_root, ec).generic_string();
            if (rel.rfind(".git/", 0) == 0 || rel.rfind(".godot/", 0) == 0 ||
                rel.rfind(".godot_pm/", 0) == 0 || rel.rfind("dist/", 0) == 0) continue;
            if (entry.path().extension() == ".gd" && !fs::exists(entry.path().string() + ".uid", ec)) {
                warnings.push_back("Missing .uid companion for " + rel);
                if (strict) {
                    return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "Strict pack failed: missing .uid for " + rel);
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
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            std::string fsha = sha256_bytes(bytes.data(), bytes.size());
            JsonValue fm = JsonValue::object();
            fm.as_object_mut()["sha256"] = fsha;
            fm.as_object_mut()["size"] = int64_t(bytes.size());
            fm.as_object_mut()["executable"] = is_exec;
            files_meta.as_object_mut()[rel] = std::move(fm);
            zip_files[pkg_name + "-" + pkg_ver + "/" + rel] = std::move(bytes);
        }
        fs::path zip_out = fs::path(out_dir) / (pkg_name + "-" + pkg_ver + ".zip");
        std::string arch_sha;
        if (!dry_run) {
            fs::create_directories(out_dir, ec);
            std::string zerr;
            if (!write_zip_from_memory(zip_out.string(), zip_files, zerr)) {
                return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", zerr);
            }
            arch_sha = sha256_file(zip_out.string());
        }
        JsonValue d = JsonValue::object();
        d.as_object_mut()["archive"] = zip_out.string();
        d.as_object_mut()["archive_sha256"] = arch_sha;
        d.as_object_mut()["file_count"] = int64_t(zip_files.size());
        d.as_object_mut()["files"] = std::move(files_meta);
        if (dry_run) {
            d.as_object_mut()["dry_run"] = true;
        }
        return CommandResult::success(cmd, std::move(d), std::move(warnings));
    }

    // 7. EJECT
    if (cmd == "eject") {
        std::string pkg = req.get_string("pkg", "");
        if (!is_valid_pkg_id(pkg)) return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Invalid package id");
        std::string mraw;
        JsonValue manifest = JsonValue::object();
        if (read_file_text(project_root / "godot.json", mraw)) manifest = parse_json(mraw);
        fs::path pkg_dir = resolve_install_root(project_root, manifest) / pkg;
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(pkg_dir, ec))) {
            return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", "Package not installed: " + pkg);
        }
        if (dry_run) {
            JsonValue ejected = JsonValue::object();
            std::string eraw;
            if (read_file_text(project_root / ".godot_pm" / "ejected.json", eraw)) {
                try { ejected = parse_json(eraw); } catch (...) {}
            }
            JsonValue d = JsonValue::object();
            d.as_object_mut()["dry_run"] = true;
            d.as_object_mut()["action"] = std::string("eject");
            d.as_object_mut()["package"] = pkg;
            d.as_object_mut()["path"] = pkg_dir.string();
            d.as_object_mut()["already_ejected"] = ejected.contains(pkg);
            return CommandResult::success(cmd, std::move(d));
        }
        fs::path tmp_copy = project_root / ".godot_pm" / "tmp" / (pkg + "_eject_copy");
        std::string rerr;
        safe_remove_path(tmp_copy, rerr);
        fs::create_directories(tmp_copy.parent_path(), ec);
        fs::copy(pkg_dir, tmp_copy, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
        if (ec) return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", "Failed to copy for eject: " + ec.message());
#if !defined(_WIN32)
        for (const auto& e : fs::recursive_directory_iterator(tmp_copy, ec)) {
            if (e.is_regular_file(ec)) ::chmod(e.path().c_str(), 0644);
        }
#endif
        if (!safe_remove_path(pkg_dir, rerr)) return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", rerr);
        fs::rename(tmp_copy, pkg_dir, ec);
        if (ec) return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", "Rename failed on eject");

        JsonValue ejected = JsonValue::object();
        std::string eraw;
        if (read_file_text(project_root / ".godot_pm" / "ejected.json", eraw)) {
            try { ejected = parse_json(eraw); } catch (...) {}
        }
        ejected.as_object_mut()[pkg] = iso8601_now();
        write_file_atomic(project_root / ".godot_pm" / "ejected.json", dump_json(ejected), rerr);
        emit_editor_reload_signal(project_root, cmd, build_manifest_hash_or_empty(project_root));

        JsonValue d = JsonValue::object();
        d.as_object_mut()["ejected"] = pkg;
        d.as_object_mut()["path"] = pkg_dir.string();
        return CommandResult::success(cmd, std::move(d));
    }

    // 8. EXPORT-PREPARE (with --dereference, --restore modification guard, & .gdextension [libraries] audit)
    if (cmd == "export_prepare") {
        std::string mraw;
        JsonValue manifest = JsonValue::object();
        if (read_file_text(project_root / "godot.json", mraw)) manifest = parse_json(mraw);
        fs::path install_root = resolve_install_root(project_root, manifest);
        fs::path backup_file = project_root / ".godot_pm" / "export_backup.json";
        bool deref = req.get_bool("dereference", false);
        bool check_only = req.get_bool("check_only", false);
        std::string platform_filter = to_lower_ascii(req.get_string("platform", ""));
        bool restore = req.get_bool("restore", false);
        std::error_code ec;

        if (restore) {
            std::string braw;
            if (!read_file_text(backup_file, braw)) {
                return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", "No export_backup.json found to restore");
            }
            JsonValue bdoc = parse_json(braw);
            if (dry_run) {
                JsonValue d = JsonValue::object();
                d.as_object_mut()["dry_run"] = true;
                d.as_object_mut()["symlinks"] = JsonValue::array();
                d.as_object_mut()["case_conflicts"] = JsonValue::array();
                d.as_object_mut()["missing_gdextension_libs"] = JsonValue::array();
                d.as_object_mut()["would_restore"] = int64_t(bdoc.as_object().size());
                d.as_object_mut()["dereferenced"] = false;
                return CommandResult::success(cmd, std::move(d));
            }
            int64_t restored = 0;
            for (const auto& [name, entry] : bdoc.as_object()) {
                fs::path link_path = entry.get_string("link_path");
                fs::path target_path = entry.get_string("target_path");
                if (!force && entry.contains("file_hashes") && entry.at_or_null("file_hashes").is_object()) {
                    for (const auto& [rel, old_sha] : entry.at_or_null("file_hashes").as_object()) {
                        bool ok_r = false;
                        std::string cur_sha = sha256_file((link_path / rel).string(), &ok_r);
                        if (!ok_r || cur_sha != old_sha.as_string()) {
                            return CommandResult::fail(cmd, 5, "ERR_USER_REJECTED",
                                "Dereferenced package '" + name + "' was modified locally ('" + rel + "'); pass --force to discard edits and restore symlink");
                        }
                    }
                }
                std::string rerr;
                safe_remove_path(link_path, rerr);
                fs::create_directory_symlink(target_path, link_path, ec);
                ++restored;
            }
            fs::remove(backup_file, ec);
            emit_editor_reload_signal(project_root, cmd, build_manifest_hash_or_empty(project_root));
            JsonValue d = JsonValue::object();
            d.as_object_mut()["restored"] = restored;
            return CommandResult::success(cmd, std::move(d));
        }

        bool apply_deref = deref && !dry_run && !check_only;
        JsonValue symlinks = JsonValue::array();
        JsonValue case_conflicts = JsonValue::array();
        JsonValue missing_libs = JsonValue::array();
        JsonValue backup_map = JsonValue::object();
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
                        fs::path target = fs::read_symlink(e.path(), ec);
                        fs::path tmp = project_root / ".godot_pm" / "tmp" / (name + "_deref");
                        std::string rerr;
                        safe_remove_path(tmp, rerr);
                        fs::create_directories(tmp.parent_path(), ec);
                        fs::copy(target, tmp, fs::copy_options::recursive, ec);
                        if (ec) return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", "Dereference copy failed: " + ec.message());
                        safe_remove_path(e.path(), rerr);
                        fs::rename(tmp, e.path(), ec);
                        JsonValue bentry = JsonValue::object();
                        bentry.as_object_mut()["link_path"] = e.path().string();
                        bentry.as_object_mut()["target_path"] = target.string();
                        JsonValue fhashes = JsonValue::object();
                        for (const auto& fe : fs::recursive_directory_iterator(e.path(), ec)) {
                            if (fe.is_regular_file(ec)) {
                                auto rel = fs::relative(fe.path(), e.path(), ec).generic_string();
                                fhashes.as_object_mut()[rel] = sha256_file(fe.path().string());
                            }
                        }
                        bentry.as_object_mut()["file_hashes"] = std::move(fhashes);
                        backup_map.as_object_mut()[name] = std::move(bentry);
                    }
                }
                // Audit .gdextension [libraries] entries for missing binaries
                if (fs::is_directory(e.path(), ec)) {
                    for (const auto& fe : fs::recursive_directory_iterator(e.path(), ec)) {
                        if (fe.is_regular_file(ec) && fe.path().extension() == ".gdextension") {
                            std::ifstream gf(fe.path());
                            std::string line;
                            bool in_libs = false;
                            while (std::getline(gf, line)) {
                                auto t = GdpmRcConfig::trim(line);
                                if (t == "[libraries]") { in_libs = true; continue; }
                                if (!t.empty() && t.front() == '[') { in_libs = false; continue; }
                                if (in_libs) {
                                    auto eq = t.find('=');
                                    if (eq == std::string::npos) continue;
                                    std::string lib_key = to_lower_ascii(GdpmRcConfig::trim(t.substr(0, eq)));
                                    if (!platform_filter.empty() && lib_key.find(platform_filter) == std::string::npos) {
                                        continue;
                                    }
                                    std::string lib_ref = GdpmRcConfig::unquote(t.substr(eq + 1));
                                    fs::path lib_p = (lib_ref.rfind("res://", 0) == 0)
                                        ? (project_root / lib_ref.substr(6))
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
        if (apply_deref && !backup_map.as_object().empty()) {
            std::string werr;
            write_file_atomic(backup_file, dump_json(backup_map), werr);
            emit_editor_reload_signal(project_root, cmd, build_manifest_hash_or_empty(project_root));
        }
        JsonValue d = JsonValue::object();
        if (dry_run) {
            d.as_object_mut()["dry_run"] = true;
        }
        if (check_only) {
            d.as_object_mut()["check_only"] = true;
        }
        if (!platform_filter.empty()) {
            d.as_object_mut()["platform"] = platform_filter;
        }
        d.as_object_mut()["symlinks"] = std::move(symlinks);
        d.as_object_mut()["case_conflicts"] = std::move(case_conflicts);
        d.as_object_mut()["missing_gdextension_libs"] = std::move(missing_libs);
        d.as_object_mut()["dereferenced"] = apply_deref;
        return CommandResult::success(cmd, std::move(d));
    }

    if (cmd == "search") {
        std::string query = to_lower_ascii(req.get_string("query", ""));
        int64_t limit = std::max<int64_t>(0, req.get_int("limit", 50));
        int64_t cursor = std::max<int64_t>(0, req.get_int("cursor", 0));
        std::string alias = req.get_string("registry", "default");
        std::string mraw;
        if (!read_file_text(project_root / "godot.json", mraw)) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found");
        }
        JsonValue manifest = parse_json(mraw);
        if (!manifest.at_or_null("registries").contains(alias)) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "Unknown registry alias: " + alias);
        }
        GdpmRcConfig rc = GdpmRcConfig::load(project_root);
        std::map<std::string, std::string> shdrs = {{"Accept", "application/json"}};
        if (auto it = rc.registry_tokens.find(alias); it != rc.registry_tokens.end() && !it->second.empty()) {
            shdrs["Authorization"] = "Bearer " + it->second;
        }
        std::string ca_b = rc.registry_ca_bundles.count(alias) ? rc.registry_ca_bundles[alias] : "";
        auto resp = http_get(
            manifest.at_or_null("registries").get_string(alias),
            shdrs,
            "",
            rc.mirrors,
            rc.request_timeout_sec,
            ca_b,
            rc.max_retries,
            (project_root / ".godot_pm" / "http_cache").string()
        );
        if (!resp.error.empty() || resp.status_code != 200) {
            return CommandResult::fail(cmd, 4, "ERR_NETWORK_TIMEOUT", "Registry search failed: " + resp.error);
        }
        JsonValue idx = parse_json(resp.body);
        std::vector<JsonValue> matched;
        for (const auto& [pname, pinfo] : idx.at_or_null("packages").as_object()) {
            std::string hay = to_lower_ascii(pname + " " + pinfo.get_string("description"));
            if (query.empty() || hay.find(query) != std::string::npos) {
                JsonValue item = JsonValue::object();
                item.as_object_mut()["name"] = pname;
                item.as_object_mut()["latest"] = pinfo.get_string("latest");
                item.as_object_mut()["description"] = pinfo.get_string("description");
                matched.push_back(std::move(item));
            }
        }
        int64_t total_count = static_cast<int64_t>(matched.size());
        int64_t start_index = std::min<int64_t>(cursor, total_count);
        int64_t end_index = std::min<int64_t>(start_index + limit, total_count);
        JsonValue results = JsonValue::array();
        for (int64_t idx_item = start_index; idx_item < end_index; ++idx_item) {
            results.as_array_mut().push_back(std::move(matched[static_cast<size_t>(idx_item)]));
        }
        bool truncated = end_index < total_count;
        JsonValue d = JsonValue::object();
        d.as_object_mut()["query"] = query;
        d.as_object_mut()["results"] = std::move(results);
        d.as_object_mut()["total_count"] = total_count;
        d.as_object_mut()["truncated"] = truncated;
        d.as_object_mut()["next_cursor"] = truncated ? JsonValue(end_index) : JsonValue(nullptr);
        return CommandResult::success(cmd, std::move(d));
    }

    if (cmd == "list" || cmd == "inspect") {
        std::string mraw;
        if (!read_file_text(project_root / "godot.json", mraw)) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found");
        }
        JsonValue manifest = parse_json(mraw);
        std::string mhash = compute_manifest_hash(manifest);
        bool lock_synced = false;
        JsonValue lock_pkgs = JsonValue::object();
        std::string lraw;
        if (read_file_text(project_root / "godot-lock.json", lraw)) {
            try {
                JsonValue lock = parse_json(lraw);
                lock_synced = (lock.get_string("manifest_hash") == mhash);
                if (lock.contains("packages") && lock.at_or_null("packages").is_object()) {
                    lock_pkgs = lock.at_or_null("packages");
                }
            } catch (...) {}
        }
        JsonValue ejected_packages = JsonValue::array();
        std::string eraw;
        if (read_file_text(project_root / ".godot_pm" / "ejected.json", eraw)) {
            try {
                JsonValue ej = parse_json(eraw);
                if (ej.is_object()) {
                    for (const auto& [pkg_name, _] : ej.as_object()) {
                        ejected_packages.as_array_mut().push_back(pkg_name);
                    }
                }
            } catch (...) {}
        }
        bool has_pagination = req.contains("limit") || req.contains("cursor");
        std::string libgodot_path;
        JsonValue d = JsonValue::object();
        d.as_object_mut()["name"] = manifest.get_string("name");
        d.as_object_mut()["version"] = manifest.get_string("version");
        d.as_object_mut()["manifest_hash"] = mhash;
        d.as_object_mut()["lockfile_synced"] = lock_synced;
        d.as_object_mut()["host_godot_version"] = host_godot_version_;
        d.as_object_mut()["host_engine_flavor"] = host_engine_flavor_;
        d.as_object_mut()["ejected_packages"] = std::move(ejected_packages);
        d.as_object_mut()["editor_running"] = (read_live_editor_pid(project_root) > 0);
        d.as_object_mut()["libgodot_available"] = LibGodotHost::is_available(libgodot_path);
        if (has_pagination) {
            int64_t limit = std::max<int64_t>(0, req.get_int("limit", 50));
            int64_t cursor = std::max<int64_t>(0, req.get_int("cursor", 0));
            const auto& pkg_map = lock_pkgs.as_object();
            std::vector<std::string> pkg_keys;
            pkg_keys.reserve(pkg_map.size());
            for (const auto& [k, _] : pkg_map) pkg_keys.push_back(k);
            int64_t total_count = static_cast<int64_t>(pkg_keys.size());
            int64_t start_index = std::min<int64_t>(cursor, total_count);
            int64_t end_index = std::min<int64_t>(start_index + limit, total_count);
            JsonValue paged_pkgs = JsonValue::object();
            for (int64_t idx_item = start_index; idx_item < end_index; ++idx_item) {
                const std::string& key = pkg_keys[static_cast<size_t>(idx_item)];
                paged_pkgs.as_object_mut()[key] = pkg_map.at(key);
            }
            bool truncated = end_index < total_count;
            d.as_object_mut()["packages"] = std::move(paged_pkgs);
            d.as_object_mut()["total_count"] = total_count;
            d.as_object_mut()["truncated"] = truncated;
            d.as_object_mut()["next_cursor"] = truncated ? JsonValue(end_index) : JsonValue(nullptr);
        } else {
            d.as_object_mut()["packages"] = std::move(lock_pkgs);
        }
        return CommandResult::success(cmd, std::move(d));
    }

    if (cmd == "remove") {
        std::string pkg = req.get_string("pkg", "");
        if (!is_valid_pkg_id(pkg)) return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Invalid package id");
        if (pkg == "gdpm" && req.get_bool("is_editor", false)) {
            return CommandResult::fail(cmd, 6, "ERR_SELF_UPDATE_IN_EDITOR", "Cannot remove gdpm while running inside Godot Editor");
        }
        std::string mraw;
        if (!read_file_text(project_root / "godot.json", mraw)) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found");
        }
        JsonValue manifest = parse_json(mraw);
        bool in_deps = manifest.contains("dependencies") && manifest.at_or_null("dependencies").is_object() &&
                       manifest.at_or_null("dependencies").contains(pkg);
        bool in_dev_deps = manifest.contains("dev_dependencies") && manifest.at_or_null("dev_dependencies").is_object() &&
                           manifest.at_or_null("dev_dependencies").contains(pkg);
        fs::path pkg_dir = resolve_install_root(project_root, manifest) / pkg;
        if (dry_run) {
            std::error_code ec;
            JsonValue d = JsonValue::object();
            d.as_object_mut()["dry_run"] = true;
            d.as_object_mut()["action"] = std::string("remove");
            d.as_object_mut()["package"] = pkg;
            d.as_object_mut()["installed"] = fs::exists(fs::symlink_status(pkg_dir, ec));
            d.as_object_mut()["in_dependencies"] = in_deps;
            d.as_object_mut()["in_dev_dependencies"] = in_dev_deps;
            return CommandResult::success(cmd, std::move(d));
        }
        if (in_deps) {
            manifest.as_object_mut()["dependencies"].as_object_mut().erase(pkg);
        }
        if (in_dev_deps) {
            manifest.as_object_mut()["dev_dependencies"].as_object_mut().erase(pkg);
        }
        std::string rerr;
        if (!safe_remove_path(pkg_dir, rerr)) {
            return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", rerr);
        }
        std::string ir_rel = manifest.get_string("install_root", "res://addons");
        if (!ir_rel.empty() && ir_rel.back() == '/') ir_rel.pop_back();
        sync_project_godot_plugin(project_root, ir_rel + "/" + pkg + "/plugin.cfg", false);
        write_file_atomic(project_root / "godot.json", dump_json(manifest), rerr);
        std::string updated_manifest_hash = compute_manifest_hash(manifest);
        std::string lock_raw;
        if (read_file_text(project_root / "godot-lock.json", lock_raw)) {
            try {
                JsonValue lock_doc = parse_json(lock_raw);
                lock_doc.as_object_mut()["manifest_hash"] = updated_manifest_hash;
                if (lock_doc.contains("root_dependencies") && lock_doc.at_or_null("root_dependencies").is_object()) {
                    lock_doc.as_object_mut()["root_dependencies"].as_object_mut().erase(pkg);
                }
                if (lock_doc.contains("packages") && lock_doc.at_or_null("packages").is_object()) {
                    lock_doc.as_object_mut()["packages"].as_object_mut().erase(pkg);
                }
                write_file_atomic(project_root / "godot-lock.json", dump_json(lock_doc, 2, true), rerr);
            } catch (...) {}
        }
        std::string state_raw;
        if (read_file_text(project_root / ".godot_pm" / "install-state.json", state_raw)) {
            try {
                JsonValue state_doc = parse_json(state_raw);
                state_doc.as_object_mut()["manifest_hash"] = updated_manifest_hash;
                if (state_doc.contains("managed_packages") && state_doc.at_or_null("managed_packages").is_array()) {
                    JsonValue filtered = JsonValue::array();
                    for (const auto& mp : state_doc.at_or_null("managed_packages").as_array()) {
                        if (mp.as_string() != pkg) filtered.as_array_mut().push_back(mp);
                    }
                    state_doc.as_object_mut()["managed_packages"] = std::move(filtered);
                }
                write_file_atomic(project_root / ".godot_pm" / "install-state.json", dump_json(state_doc), rerr);
            } catch (...) {}
        }
        std::string eject_raw;
        if (read_file_text(project_root / ".godot_pm" / "ejected.json", eject_raw)) {
            try {
                JsonValue eject_doc = parse_json(eject_raw);
                if (eject_doc.is_object() && eject_doc.contains(pkg)) {
                    eject_doc.as_object_mut().erase(pkg);
                    write_file_atomic(project_root / ".godot_pm" / "ejected.json", dump_json(eject_doc), rerr);
                }
            } catch (...) {}
        }
        emit_editor_reload_signal(project_root, cmd, updated_manifest_hash);
        JsonValue d = JsonValue::object();
        d.as_object_mut()["removed"] = pkg;
        return CommandResult::success(cmd, std::move(d));
    }

    if (cmd == "add") {
        std::string spec_str = req.get_string("spec", "");
        std::string local_p = req.get_string("local", "");
        std::string explicit_name = req.get_string("name", "");
        bool is_dev = req.get_bool("dev", false);
        bool exact = req.get_bool("exact", false);
        if (spec_str.empty()) return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Usage: add <pkg>[@range] [--dev] [--local <path>]");

        auto sanitize_pkg_id = [](const std::string& raw) -> std::string {
            std::string slug;
            for (unsigned char ch : raw) {
                if (std::isalnum(ch)) slug.push_back(static_cast<char>(std::tolower(ch)));
                else if ((ch == '-' || ch == '_' || ch == ' ') && !slug.empty()) slug.push_back('_');
            }
            while (!slug.empty() && (slug.back() == '_' || slug.back() == '-')) slug.pop_back();
            if (slug.size() > 64) slug.resize(64);
            return slug;
        };

        std::string dep_source = "registry";
        std::string pkg_id;
        std::string ver_range = "^1.0.0";
        std::string github_repo;
        std::string asset_id;
        std::string resolved_local_path = local_p;

        if (!local_p.empty()) {
            dep_source = "local";
            auto at_pos = spec_str.find('@');
            pkg_id = (at_pos != std::string::npos) ? spec_str.substr(0, at_pos) : spec_str;
        } else if (spec_str.rfind("local:", 0) == 0) {
            dep_source = "local";
            resolved_local_path = spec_str.substr(6);
            pkg_id = !explicit_name.empty() ? explicit_name : sanitize_pkg_id(fs::path(resolved_local_path).filename().string());
        } else if (spec_str.rfind("assetlib:", 0) == 0) {
            dep_source = "assetlib";
            std::string body = spec_str.substr(9);
            auto at_pos = body.find('@');
            if (at_pos != std::string::npos) {
                asset_id = body.substr(0, at_pos);
                ver_range = body.substr(at_pos + 1);
            } else {
                asset_id = body;
                ver_range = "1.0.0";
            }
            pkg_id = !explicit_name.empty() ? explicit_name : ("asset_" + asset_id);
        } else if (spec_str.rfind("registry:", 0) == 0) {
            dep_source = "registry";
            std::string body = spec_str.substr(9);
            auto at_pos = body.find('@');
            if (at_pos != std::string::npos) {
                pkg_id = body.substr(0, at_pos);
                ver_range = body.substr(at_pos + 1);
            } else {
                pkg_id = body;
            }
        } else {
            auto at_pos = spec_str.find('@');
            std::string head = (at_pos != std::string::npos) ? spec_str.substr(0, at_pos) : spec_str;
            if (at_pos != std::string::npos) {
                ver_range = spec_str.substr(at_pos + 1);
            }
            if (head.find('/') != std::string::npos) {
                dep_source = "github";
                github_repo = head;
                std::string repo_leaf = head.substr(head.rfind('/') + 1);
                pkg_id = !explicit_name.empty() ? explicit_name : sanitize_pkg_id(repo_leaf);
            } else {
                dep_source = "registry";
                pkg_id = !explicit_name.empty() ? explicit_name : head;
            }
        }
        if (exact && !ver_range.empty() && (ver_range[0] == '^' || ver_range[0] == '~')) {
            ver_range = ver_range.substr(1);
        }
        if (!is_valid_pkg_id(pkg_id)) return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Invalid package id: " + pkg_id);
        std::string mraw;
        if (!read_file_text(project_root / "godot.json", mraw)) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found");
        }
        std::string target_field = is_dev ? "dev_dependencies" : "dependencies";
        if (dry_run) {
            JsonValue d = JsonValue::object();
            d.as_object_mut()["dry_run"] = true;
            d.as_object_mut()["action"] = std::string("add");
            d.as_object_mut()["package"] = pkg_id;
            d.as_object_mut()["version_range"] = ver_range;
            d.as_object_mut()["target_field"] = target_field;
            d.as_object_mut()["source"] = dep_source;
            if (!github_repo.empty()) d.as_object_mut()["repo"] = github_repo;
            if (!asset_id.empty()) d.as_object_mut()["asset_id"] = asset_id;
            if (!resolved_local_path.empty()) d.as_object_mut()["path"] = resolved_local_path;
            return CommandResult::success(cmd, std::move(d));
        }
        JsonValue manifest = parse_json(mraw);
        if (!manifest.contains(target_field) || !manifest.at_or_null(target_field).is_object()) {
            manifest.as_object_mut()[target_field] = JsonValue::object();
        }
        JsonValue dep = JsonValue::object();
        if (dep_source == "local") {
            dep.as_object_mut()["source"] = std::string("local");
            dep.as_object_mut()["path"] = resolved_local_path;
            dep.as_object_mut()["link"] = req.get_bool("link", false);
        } else if (dep_source == "github") {
            dep.as_object_mut()["source"] = std::string("github");
            dep.as_object_mut()["repo"] = github_repo;
            dep.as_object_mut()["version"] = ver_range;
            if (req.contains("subfolder")) dep.as_object_mut()["subfolder"] = req.get_string("subfolder");
        } else if (dep_source == "assetlib") {
            dep.as_object_mut()["source"] = std::string("assetlib");
            dep.as_object_mut()["asset_id"] = asset_id;
            dep.as_object_mut()["version"] = ver_range;
            if (req.contains("subfolder")) dep.as_object_mut()["subfolder"] = req.get_string("subfolder");
        } else {
            dep.as_object_mut()["source"] = std::string("registry");
            dep.as_object_mut()["version"] = ver_range;
            if (req.contains("registry")) dep.as_object_mut()["registry"] = req.get_string("registry");
            if (req.contains("subfolder")) dep.as_object_mut()["subfolder"] = req.get_string("subfolder");
        }
        dep.as_object_mut()["auto_enable"] = false;
        manifest.as_object_mut()[target_field].as_object_mut()[pkg_id] = std::move(dep);
        std::string werr;
        if (!write_file_atomic(project_root / "godot.json", dump_json(manifest), werr)) {
            return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", werr);
        }
        JsonValue inst_req = req;
        inst_req.as_object_mut()["command"] = std::string("install");
        auto res = execute_internal(inst_req, cb, ud);
        if (!res.ok) {
            std::string rb_err;
            write_file_atomic(project_root / "godot.json", mraw, rb_err);
        }
        return res;
    }

    if (cmd == "outdated") {
        int64_t limit = std::max<int64_t>(0, req.get_int("limit", 50));
        int64_t cursor = std::max<int64_t>(0, req.get_int("cursor", 0));
        std::string mraw;
        if (!read_file_text(project_root / "godot.json", mraw)) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found");
        }
        JsonValue manifest = parse_json(mraw);
        JsonValue lock = JsonValue::object();
        std::string lraw;
        if (read_file_text(project_root / "godot-lock.json", lraw)) {
            try { lock = parse_json(lraw); } catch (...) {}
        }
        GdpmRcConfig rc = GdpmRcConfig::load(project_root);
        FlatResolver resolver(
            host_godot_version_,
            host_engine_flavor_,
            rc.mirrors,
            rc.github_token,
            rc.registry_tokens,
            rc.request_timeout_sec,
            rc.registry_ca_bundles,
            rc.max_retries,
            (project_root / ".godot_pm" / "http_cache").string()
        );
        auto latest_res = resolver.resolve(project_root, manifest, JsonValue::object(), false, offline);
        if (!latest_res.ok) {
            return CommandResult::fail(cmd, latest_res.exit_code, latest_res.error_code, latest_res.error_message);
        }
        std::vector<JsonValue> all_items;
        for (const auto& [pid, rp] : latest_res.packages) {
            if (rp.source != "registry") continue;
            std::string current = lock.at_or_null("packages").at_or_null(pid).get_string("version", "none");
            if (current != rp.version) {
                JsonValue it = JsonValue::object();
                it.as_object_mut()["package"] = pid;
                it.as_object_mut()["current"] = current;
                it.as_object_mut()["wanted"] = rp.version;
                all_items.push_back(std::move(it));
            }
        }
        int64_t total_count = static_cast<int64_t>(all_items.size());
        int64_t start_index = std::min<int64_t>(cursor, total_count);
        int64_t end_index = std::min<int64_t>(start_index + limit, total_count);
        JsonValue items = JsonValue::array();
        for (int64_t idx_item = start_index; idx_item < end_index; ++idx_item) {
            items.as_array_mut().push_back(std::move(all_items[static_cast<size_t>(idx_item)]));
        }
        bool truncated = end_index < total_count;
        JsonValue d = JsonValue::object();
        d.as_object_mut()["outdated"] = std::move(items);
        d.as_object_mut()["total_count"] = total_count;
        d.as_object_mut()["truncated"] = truncated;
        d.as_object_mut()["next_cursor"] = truncated ? JsonValue(end_index) : JsonValue(nullptr);
        return CommandResult::success(cmd, std::move(d));
    }

    if (cmd == "install" || cmd == "ci-install" || cmd == "update" || cmd == "plan") {
        bool is_ci = (cmd == "ci-install") || req.get_bool("frozen_lockfile", false);
        bool is_plan = (cmd == "plan") || dry_run;
        std::string plan_mode = req.get_string("mode", "install");
        bool is_update = (cmd == "update") || (is_plan && plan_mode == "update");

        std::string mraw;
        if (!read_file_text(project_root / "godot.json", mraw)) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found in " + project_root.string());
        }
        JsonValue manifest;
        try { manifest = parse_json(mraw); }
        catch (const std::exception& e) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", std::string("Invalid godot.json: ") + e.what());
        }
        auto violations = validate_godot_manifest(manifest);
        if (!violations.empty()) {
            return CommandResult::fail(cmd, 2, "ERR_MANIFEST_INVALID", violations[0].message);
        }

        if (is_plan && plan_mode == "remove") {
            std::string remove_pkg = req.get_string("pkg", "");
            if (!is_valid_pkg_id(remove_pkg)) {
                return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Invalid package id for remove plan");
            }
            fs::path install_root = resolve_install_root(project_root, manifest);
            std::string mhash = compute_manifest_hash(manifest);
            JsonValue ejected = JsonValue::object();
            std::string eraw;
            if (read_file_text(project_root / ".godot_pm" / "ejected.json", eraw)) {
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
            plan.as_object_mut()["operations"] = plan_ops;
            plan.as_object_mut()["risk_summary"] = risk_summary;
            JsonValue hash_input = plan;
            hash_input.as_object_mut()["plan_mode"] = std::string("remove");
            hash_input.as_object_mut()["production"] = production;
            hash_input.as_object_mut()["pkg"] = remove_pkg;
            hash_input.as_object_mut()["ejected_sha256"] = sha256_string(dump_json_compact(ejected));
            hash_input.as_object_mut()["host_godot_version"] = host_godot_version_;
            hash_input.as_object_mut()["host_engine_flavor"] = host_engine_flavor_;
            plan.as_object_mut()["plan_hash"] = "sha256:" + sha256_string(dump_json_compact(hash_input));
            return CommandResult::success(cmd, std::move(plan));
        }

        if (is_plan && plan_mode != "install" && plan_mode != "update") {
            return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Invalid plan mode: " + plan_mode);
        }

        // Check engine_flavor compatibility
        std::string req_flavor = manifest.get_string("engine_flavor", "any");
        if (req_flavor != "any" && req_flavor != host_engine_flavor_) {
            return CommandResult::fail(cmd, 3, "ERR_ENGINE_FLAVOR_MISMATCH",
                "Project requires engine_flavor='" + req_flavor + "' but host is '" + host_engine_flavor_ + "'");
        }

        // Acquire project.lock & run Startup Crash Recovery
        ScopedFileLock proj_lock;
        std::string lerr;
        ensure_gdignore(project_root / ".godot_pm");
        if (!is_plan) {
            if (!proj_lock.lock(project_root / ".godot_pm" / "project.lock", lerr)) {
                return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", lerr);
            }
        }
        fs::path install_root = resolve_install_root(project_root, manifest);
        fs::path store_root = resolve_store_dir(project_root, manifest, store_override);
        std::string perm_err;
        if (!is_plan && !is_store_permission_safe(store_root, perm_err)) {
            return CommandResult::fail(cmd, 5, "ERR_STORE_PERMISSION_UNSAFE", perm_err);
        }
        std::string import_method = req.get_string("import_method", manifest.get_string("import_method", "auto"));
        std::vector<std::string> warnings;
        if (!is_plan) run_startup_crash_recovery(project_root, install_root, warnings);

        std::string mhash = compute_manifest_hash(manifest);
        JsonValue existing_lock = JsonValue::object();
        bool has_lock = false;
        std::string lraw;
        if (read_file_text(project_root / "godot-lock.json", lraw)) {
            try { existing_lock = parse_json(lraw); has_lock = true; } catch (...) {}
        }
        if (has_lock && existing_lock.get_int("lockfile_version", 1) > 1) {
            return CommandResult::fail(cmd, 2, "ERR_LOCKFILE_UNSUPPORTED",
                "Unsupported lockfile_version=" + std::to_string(existing_lock.get_int("lockfile_version")) + "; upgrade gdpm");
        }

        if (is_ci) {
            if (!has_lock) {
                return CommandResult::fail(cmd, 7, "ERR_LOCKFILE_DRIFT", "ci-install requires godot-lock.json");
            }
            if (existing_lock.get_string("manifest_hash") != mhash) {
                JsonValue rem = JsonValue::array();
                rem.as_array_mut().push_back(make_remediation("run_install", "Run gdpm install locally to update godot-lock.json", "gdpm install", false));
                return CommandResult::fail(cmd, 7, "ERR_LOCKFILE_DRIFT",
                    "manifest_hash mismatch between godot.json and godot-lock.json", JsonValue::object(), std::move(rem));
            }
        }

        // Load ejected.json & previous install-state.json
        JsonValue ejected = JsonValue::object();
        std::string eraw;
        if (read_file_text(project_root / ".godot_pm" / "ejected.json", eraw)) {
            try { ejected = parse_json(eraw); } catch (...) {}
        }
        JsonValue prev_state = JsonValue::object();
        std::string sraw;
        bool has_prev_state = false;
        if (read_file_text(project_root / ".godot_pm" / "install-state.json", sraw)) {
            try { prev_state = parse_json(sraw); has_prev_state = true; } catch (...) {}
        }

        // O(1) Hot-Install Fast Path (skipped on --force, update, plan, or crash recovery warning)
        if (!is_plan && !is_update && !force && warnings.empty() && has_prev_state && has_lock &&
            prev_state.get_string("manifest_hash") == mhash &&
            prev_state.get_bool("production_mode") == production &&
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
                return CommandResult::success(cmd, std::move(d), std::move(warnings));
            }
        }

        // Load .gdpmrc ([auth], [mirrors], [network]) and run Flat Transitive Dependency Resolver
        GdpmRcConfig rc = GdpmRcConfig::load(project_root);
        FlatResolver resolver(
            host_godot_version_,
            host_engine_flavor_,
            rc.mirrors,
            rc.github_token,
            rc.registry_tokens,
            rc.request_timeout_sec,
            rc.registry_ca_bundles,
            rc.max_retries,
            (project_root / ".godot_pm" / "http_cache").string()
        );
        std::set<std::string> update_targets;
        if (is_update && req.contains("packages") && req.at_or_null("packages").is_array()) {
            for (const auto& item : req.at_or_null("packages").as_array()) {
                if (item.is_string() && !item.as_string().empty()) update_targets.insert(item.as_string());
            }
        }
        emit_progress("resolve", 0, 1);
        auto rres = resolver.resolve(project_root, manifest, existing_lock, !is_update, offline || is_ci, update_targets);
        emit_progress("resolve", 1, 1);
        if (!rres.ok) {
            return CommandResult::fail(cmd, rres.exit_code, rres.error_code, rres.error_message,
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

        // Populate root_dependencies snapshot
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

        JsonValue plan_ops = JsonValue::array();
        JsonValue risk_summary = JsonValue::object();
        risk_summary.as_object_mut()["tool_scripts"] = JsonValue::array();
        risk_summary.as_object_mut()["editor_plugins"] = JsonValue::array();
        risk_summary.as_object_mut()["gdextensions"] = JsonValue::array();
        risk_summary.as_object_mut()["executable_paths"] = JsonValue::array();
        risk_summary.as_object_mut()["requires_editor"] = false;

        std::vector<std::string> all_cas_hashes;
        std::vector<std::string> all_cas_trees;
        std::set<std::string> target_managed;
        int64_t installed_count = 0, cas_hits = 0, downloaded_count = 0, skipped_ejected = 0;
        uint64_t total_pkgs = static_cast<uint64_t>(rres.packages.size());
        uint64_t processed_pkgs = 0;

        for (const auto& [pkg_id, rp] : rres.packages) {
            emit_progress("install", processed_pkgs, total_pkgs);
            ++processed_pkgs;
            if (is_cancelled()) return CommandResult::fail(cmd, 130, "ERR_CANCELLED", "Cancelled");
            if (production && rp.is_dev) continue;
            target_managed.insert(pkg_id);

            if (!is_plan && !force && ejected.contains(pkg_id)) {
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

                JsonValue op = JsonValue::object();
                op.as_object_mut()["action"] = std::string("add");
                op.as_object_mut()["pkg_id"] = pkg_id;
                op.as_object_mut()["version"] = std::string("0.0.0-local");
                op.as_object_mut()["source"] = std::string("local");
                plan_ops.as_array_mut().push_back(std::move(op));

                if (!is_plan) {
                    fs::path dst = install_root / pkg_id;
                    std::string rerr;
                    if (!safe_remove_path(dst, rerr)) return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", rerr);
                    std::error_code ec;
                    fs::create_directories(install_root, ec);
                    if (rp.link) fs::create_directory_symlink(rp.abs_local_path, dst, ec);
                    else fs::copy(rp.abs_local_path, dst, fs::copy_options::recursive, ec);
                    if (ec) return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", ec.message());
                    if (rp.auto_enable && fs::exists(dst / "plugin.cfg", ec)) {
                        std::string ir_rel = manifest.get_string("install_root", "res://addons");
                        if (!ir_rel.empty() && ir_rel.back() == '/') ir_rel.pop_back();
                        sync_project_godot_plugin(project_root, ir_rel + "/" + pkg_id + "/plugin.cfg", true);
                    }
                    ++installed_count;
                }
                continue;
            }

            // Registry package: check CAS zero-download fast path if locked with matching version
            bool cas_fast = false;
            JsonValue locked_entry;
            if (has_lock && existing_lock.at_or_null("packages").contains(pkg_id)) {
                locked_entry = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                if (locked_entry.get_string("version") == rp.version &&
                    locked_entry.contains("files") && locked_entry.at_or_null("files").is_object()) {
                    bool all_present = true;
                    for (const auto& [rel, fmeta] : locked_entry.at_or_null("files").as_object()) {
                        std::string perr;
                        std::string fsha = fmeta.get_string("sha256");
                        if (!validate_safe_rel_path(rel, perr) || !is_hex64(fsha)) {
                            return CommandResult::fail(cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
                                "Tampered lockfile entry in '" + pkg_id + "': unsafe path or sha256");
                        }
                        if (!fs::exists(cas_blob_path(store_root, fsha))) {
                            all_present = false; break;
                        }
                    }
                    cas_fast = all_present;
                }
            }

            JsonValue op = JsonValue::object();
            op.as_object_mut()["action"] = std::string(cas_fast ? "keep" : "add");
            op.as_object_mut()["pkg_id"] = pkg_id;
            op.as_object_mut()["version"] = rp.version;
            op.as_object_mut()["source"] = std::string("registry");
            plan_ops.as_array_mut().push_back(std::move(op));
            if (is_plan) continue;

            if (cas_fast) {
                lo["packages"].as_object_mut()[pkg_id] = locked_entry;
                fs::path staging = project_root / ".godot_pm" / "staging" / (pkg_id + "_nonce_1");
                fs::path backup = project_root / ".godot_pm" / "backup" / (pkg_id + "_nonce_1");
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
                            return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", rerr);
                        }
                    }
                }
                for (const auto& [rel, _] : files_obj) {
                    if (rel.size() > 3 && rel.substr(rel.size() - 3) == ".gd" && !files_obj.count(rel + ".uid")) {
                        write_file_atomic(staging / (rel + ".uid"), synthesize_godot_uid(pkg_id, rel) + "\n", rerr);
                    }
                }
                fs::path dest = install_root / pkg_id;
                fs::create_directories(install_root, ec);
                if (fs::exists(fs::symlink_status(dest, ec))) {
                    if (fs::is_symlink(fs::symlink_status(dest, ec))) safe_remove_path(dest, rerr);
                    else { fs::create_directories(backup.parent_path(), ec); safe_remove_path(backup, rerr); fs::rename(dest, backup, ec); }
                }
                fs::rename(staging, dest, ec);
                if (ec) { if (fs::exists(backup)) fs::rename(backup, dest, ec); return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", "Swap failed"); }
                safe_remove_path(backup, rerr);
                if (rp.auto_enable && fs::exists(dest / "plugin.cfg", ec)) {
                    std::string ir_rel = manifest.get_string("install_root", "res://addons");
                    if (!ir_rel.empty() && ir_rel.back() == '/') ir_rel.pop_back();
                    sync_project_godot_plugin(project_root, ir_rel + "/" + pkg_id + "/plugin.cfg", true);
                }
                ++cas_hits;
                ++installed_count;
                continue;
            }

            if (offline) {
                return CommandResult::fail(cmd, 4, "ERR_NETWORK_TIMEOUT",
                    "Offline mode enabled and package '" + pkg_id + "' not fully cached in CAS");
            }

            // Security guard: truly remote http(s) registry (after local .gdpmrc mirror rewrite) must NEVER coerce a local file:// archive download
            bool reg_crossed = false;
            std::string eff_reg_url = rewrite_mirror_url(rp.registry_url, rc.mirrors, reg_crossed);
            bool remote_origin = (eff_reg_url.rfind("https://", 0) == 0 || eff_reg_url.rfind("http://", 0) == 0);
            if (remote_origin && rp.download_url.rfind("file://", 0) == 0) {
                return CommandResult::fail(cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
                    "Remote registry attempted local file:// archive download for '" + pkg_id + "'");
            }
            // Download ZIP archive & verify archive_sha256
            fs::path dl_tmp = project_root / ".godot_pm" / "tmp" / (pkg_id + "-" + rp.version + ".zip");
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
            auto dl_resp = http_get(rp.download_url, dl_hdrs, dl_tmp.string(), rc.mirrors, rc.request_timeout_sec, dl_ca);
            if (!dl_resp.error.empty() || dl_resp.status_code != 200) {
                return CommandResult::fail(cmd, 4, "ERR_NETWORK_TIMEOUT",
                    "Archive download failed (" + std::to_string(dl_resp.status_code) + "): " + dl_resp.error);
            }
            if (!rp.archive_sha256.empty() && dl_resp.file_sha256 != rp.archive_sha256) {
                fs::remove(dl_tmp, ec);
                return CommandResult::fail(cmd, 5, "ERR_HASH_MISMATCH",
                    "Archive SHA-256 mismatch for " + pkg_id + ": expected " + rp.archive_sha256 + ", got " + dl_resp.file_sha256);
            }
            ++downloaded_count;

            std::vector<ZipEntry> entries;
            std::string zerr;
            if (!read_and_audit_zip(dl_tmp.string(), entries, zerr)) {
                fs::remove(dl_tmp, ec);
                return CommandResult::fail(cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", zerr);
            }
            fs::remove(dl_tmp, ec);

            std::string root_prefix;
            if (rp.strip_single_root && !entries.empty()) {
                auto slash = entries[0].name.find('/');
                if (slash != std::string::npos) {
                    std::string cand = entries[0].name.substr(0, slash + 1);
                    bool all_share = true;
                    for (const auto& e : entries) {
                        if (e.name.rfind(cand, 0) != 0) { all_share = false; break; }
                    }
                    if (all_share) root_prefix = cand;
                }
            }

            fs::path staging = project_root / ".godot_pm" / "staging" / (pkg_id + "_nonce_1");
            fs::path backup = project_root / ".godot_pm" / "backup" / (pkg_id + "_nonce_1");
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
                    return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", rerr);
                }
                all_cas_hashes.push_back(blob_sha);

                bool is_exec = false;
                for (const auto& ep : rp.executable_paths) {
                    if (ep == rel || glob_match(ep, rel)) { is_exec = true; break; }
                }
                std::string used_method;
                if (!materialize_blob(cas_blob_path(store_root, blob_sha), staging / rel, import_method, is_exec, used_method, rerr)) {
                    return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", rerr);
                }
                JsonValue fm = JsonValue::object();
                fm.as_object_mut()["sha256"] = blob_sha;
                fm.as_object_mut()["size"] = int64_t(e.data.size());
                fm.as_object_mut()["executable"] = is_exec;
                files_map.as_object_mut()[rel] = std::move(fm);
            }

            // Deterministic .uid synthesis (local only)
            for (const auto& [rel, _] : files_map.as_object()) {
                bool is_script = (rel.size() > 3 && rel.substr(rel.size() - 3) == ".gd") ||
                                 (rel.size() > 9 && rel.substr(rel.size() - 9) == ".gdshader");
                if (is_script && !files_map.contains(rel + ".uid")) {
                    write_file_atomic(staging / (rel + ".uid"), synthesize_godot_uid(pkg_id, rel) + "\n", rerr);
                }
            }

            // Staging + Swap atomic replacement
            fs::path dest = install_root / pkg_id;
            fs::create_directories(install_root, ec);
            if (fs::exists(fs::symlink_status(dest, ec))) {
                if (fs::is_symlink(fs::symlink_status(dest, ec))) safe_remove_path(dest, rerr);
                else { fs::create_directories(backup.parent_path(), ec); safe_remove_path(backup, rerr); fs::rename(dest, backup, ec); }
            }
            fs::rename(staging, dest, ec);
            if (ec) {
                if (fs::exists(backup)) fs::rename(backup, dest, ec);
                return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", "Atomic swap failed for " + pkg_id);
            }
            safe_remove_path(backup, rerr);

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
                std::string ir_rel = manifest.get_string("install_root", "res://addons");
                if (!ir_rel.empty() && ir_rel.back() == '/') ir_rel.pop_back();
                sync_project_godot_plugin(project_root, ir_rel + "/" + pkg_id + "/plugin.cfg", true);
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

        if (is_plan) {
            for (const auto& [pid, rp] : rres.packages) {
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
            JsonValue plan = JsonValue::object();
            plan.as_object_mut()["manifest_hash"] = mhash;
            plan.as_object_mut()["operations"] = plan_ops;
            plan.as_object_mut()["risk_summary"] = risk_summary;
            JsonValue hash_input = plan;
            hash_input.as_object_mut()["plan_mode"] = plan_mode;
            hash_input.as_object_mut()["production"] = production;
            hash_input.as_object_mut()["ejected_sha256"] = sha256_string(dump_json_compact(ejected));
            hash_input.as_object_mut()["host_godot_version"] = host_godot_version_;
            hash_input.as_object_mut()["host_engine_flavor"] = host_engine_flavor_;
            std::string phash = "sha256:" + sha256_string(dump_json_compact(hash_input));
            plan.as_object_mut()["plan_hash"] = phash;
            return CommandResult::success(cmd, std::move(plan), std::move(warnings));
        }

        // Prune orphaned managed packages (NEVER touch unmanaged internal plugins or ejected packages!)
        int64_t pruned_orphans = 0;
        if (has_prev_state && prev_state.contains("managed_packages") && prev_state.at_or_null("managed_packages").is_array()) {
            std::string ir_rel = manifest.get_string("install_root", "res://addons");
            if (!ir_rel.empty() && ir_rel.back() == '/') ir_rel.pop_back();
            for (const auto& prev_mp : prev_state.at_or_null("managed_packages").as_array()) {
                std::string old_pkg = prev_mp.as_string();
                if (!target_managed.count(old_pkg) && !ejected.contains(old_pkg) && old_pkg != "gdpm") {
                    std::string rerr;
                    if (safe_remove_path(install_root / old_pkg, rerr)) {
                        sync_project_godot_plugin(project_root, ir_rel + "/" + old_pkg + "/plugin.cfg", false);
                        ++pruned_orphans;
                    }
                }
            }
        }

        // Write deterministic godot-lock.json (not in ci-install)
        std::string lock_text = dump_json(new_lock, 2, true);
        if (!is_ci) {
            std::string werr;
            if (!write_file_atomic(project_root / "godot-lock.json", lock_text, werr)) {
                return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", werr);
            }
        }

        // Persist .godot_pm/install-state.json for O(1) hot-install fast path & orphan tracking
        {
            JsonValue st = JsonValue::object();
            st.as_object_mut()["manifest_hash"] = mhash;
            st.as_object_mut()["production_mode"] = production;
            st.as_object_mut()["import_method"] = import_method;
            JsonValue marr = JsonValue::array();
            for (const auto& pid : target_managed) marr.as_array_mut().push_back(pid);
            st.as_object_mut()["managed_packages"] = std::move(marr);
            std::string werr;
            write_file_atomic(project_root / ".godot_pm" / "install-state.json", dump_json(st), werr);
        }

        // Register sharded project refs in CAS (<store>/projects/<proj_hash>.json)
        if (!all_cas_hashes.empty()) {
            std::string canon_proj = fs::weakly_canonical(project_root).string();
            std::string proj_hash = sha256_string(canon_proj);
            JsonValue pref = JsonValue::object();
            pref.as_object_mut()["schema_version"] = int64_t(1);
            pref.as_object_mut()["project_root"] = canon_proj;
            pref.as_object_mut()["lockfile"] = (fs::weakly_canonical(project_root) / "godot-lock.json").string();
            pref.as_object_mut()["lockfile_sha256"] = sha256_string(lock_text);
            pref.as_object_mut()["last_seen_at"] = iso8601_now();
            JsonValue harr = JsonValue::array();
            for (const auto& h : all_cas_hashes) harr.as_array_mut().push_back(h);
            pref.as_object_mut()["referenced_hashes"] = std::move(harr);
            JsonValue tarr = JsonValue::array();
            for (const auto& t : all_cas_trees) tarr.as_array_mut().push_back(t);
            pref.as_object_mut()["referenced_trees"] = std::move(tarr);
            std::string werr;
            write_file_atomic(store_root / "projects" / (proj_hash + ".json"), dump_json(pref), werr);
        }

        emit_editor_reload_signal(project_root, cmd, mhash);
        emit_progress("done", total_pkgs, total_pkgs);

        JsonValue d = JsonValue::object();
        d.as_object_mut()["installed"] = installed_count;
        d.as_object_mut()["skipped_up_to_date"] = int64_t(0);
        d.as_object_mut()["skipped_ejected"] = skipped_ejected;
        d.as_object_mut()["pruned_orphans"] = pruned_orphans;
        d.as_object_mut()["cas_hits"] = cas_hits;
        d.as_object_mut()["downloaded"] = downloaded_count;
        d.as_object_mut()["manifest_hash"] = mhash;
        return CommandResult::success(cmd, std::move(d), std::move(warnings));
    }

    if (cmd == "exec" || cmd == "dlx") {
        std::string tool_spec = req.get_string("tool", "");
        bool yes = req.get_bool("yes", false);
        bool is_tty = req.get_bool("is_tty", false);
        bool no_cache = req.get_bool("no_cache", false);
        bool should_execute = req.get_bool("execute", false);
        if (tool_spec.empty()) return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Missing tool name");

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
        std::string pkg_spec = req.get_string("package", "");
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

        if (cmd == "exec") {
            std::error_code ec;
            fs::path addons_dir = project_root / "addons";
            if (fs::exists(addons_dir, ec) && fs::is_directory(addons_dir, ec)) {
                for (const auto& pkg_entry : fs::directory_iterator(addons_dir, ec)) {
                    std::string praw;
                    if (!read_file_text(pkg_entry.path() / "godot.json", praw)) continue;
                    try {
                        JsonValue pm = parse_json(praw);
                        if (pm.contains("bin") && pm.at_or_null("bin").contains(tool_name)) {
                            std::string bin_rel = pm.at_or_null("bin").get_string(tool_name);
                            std::string berr;
                            if (!validate_safe_rel_path(bin_rel, berr)) {
                                return CommandResult::fail(cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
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

        fs::path cache_root = req.contains("cache_dir") && !req.get_string("cache_dir").empty()
            ? fs::path(req.get_string("cache_dir"))
            : (project_root / ".godot_pm" / "dlx_cache");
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

        if (tier == "remote") {
            std::string mraw;
            if (read_file_text(project_root / "godot.json", mraw)) {
                try {
                    JsonValue manifest = parse_json(mraw);
                    if (manifest.contains("registries") && manifest.at_or_null("registries").is_object() &&
                        manifest.at_or_null("registries").contains("default")) {
                        GdpmRcConfig rc = GdpmRcConfig::load(project_root);
                        std::string reg_url = manifest.at_or_null("registries").get_string("default");
                        std::string cache_dir_http = (project_root / ".godot_pm" / "http_cache").string();
                        std::map<std::string, std::string> hdrs = {{"Accept", "application/json"}};
                        if (auto it = rc.registry_tokens.find("default"); it != rc.registry_tokens.end() && !it->second.empty()) {
                            hdrs["Authorization"] = "Bearer " + it->second;
                        }
                        auto idx_resp = http_get(reg_url, hdrs, "", rc.mirrors, rc.request_timeout_sec, "", rc.max_retries, cache_dir_http);
                        if (idx_resp.error.empty() && idx_resp.status_code == 200) {
                            JsonValue idx_doc = parse_json(idx_resp.body);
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
                                std::string base_url = reg_url.substr(0, reg_url.rfind('/') + 1);
                                std::string tmpl = idx_doc.get_string("packages_path_template", "packages/{name}.json");
                                auto placeholder = tmpl.find("{name}");
                                if (placeholder != std::string::npos) tmpl.replace(placeholder, 6, shard_pkg);
                                auto shard_resp = http_get(base_url + tmpl, hdrs, "", rc.mirrors, rc.request_timeout_sec, "", rc.max_retries, cache_dir_http);
                                if (shard_resp.error.empty() && shard_resp.status_code == 200) {
                                    matched_pkg_name = shard_pkg;
                                    matched_pkg_meta = parse_json(shard_resp.body);
                                }
                            }
                            if (!matched_pkg_name.empty() && matched_pkg_meta.contains("versions")) {
                                if (cmd == "dlx" && !yes && !is_tty) {
                                    return CommandResult::fail(cmd, 5, "ERR_USER_REJECTED",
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
                                    std::string expected_sha = best_vmeta.get_string("archive_sha256");
                                    std::error_code ec;
                                    fs::path tmp_base = project_root / ".godot_pm" / "tmp";
                                    fs::create_directories(tmp_base, ec);
                                    fs::path zip_tmp = tmp_base / (matched_pkg_name + "-" + best_ver + ".gdx.zip");
                                    auto dl_resp = http_get(dl_url, {}, zip_tmp.string(), rc.mirrors, rc.request_timeout_sec, "", rc.max_retries);
                                    if (!dl_resp.error.empty() || dl_resp.status_code != 200) {
                                        fs::remove(zip_tmp, ec);
                                        return CommandResult::fail(cmd, 4, "ERR_NETWORK_TIMEOUT", "gdx download failed: " + dl_resp.error);
                                    }
                                    if (!expected_sha.empty() && dl_resp.file_sha256 != expected_sha) {
                                        fs::remove(zip_tmp, ec);
                                        return CommandResult::fail(cmd, 5, "ERR_HASH_MISMATCH", "gdx archive SHA-256 mismatch");
                                    }
                                    std::vector<ZipEntry> entries;
                                    std::string zerr;
                                    if (!read_and_audit_zip(zip_tmp.string(), entries, zerr)) {
                                        fs::remove(zip_tmp, ec);
                                        return CommandResult::fail(cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", zerr);
                                    }
                                    fs::remove(zip_tmp, ec);

                                    std::string root_prefix;
                                    if (best_vmeta.get_bool("strip_single_root", true) && !entries.empty()) {
                                        auto slash = entries[0].name.find('/');
                                        if (slash != std::string::npos) {
                                            std::string cand = entries[0].name.substr(0, slash + 1);
                                            bool all_share = true;
                                            for (const auto& entry : entries) {
                                                if (entry.name.rfind(cand, 0) != 0) { all_share = false; break; }
                                            }
                                            if (all_share) root_prefix = cand;
                                        }
                                    }

                                    fs::path store_root = resolve_store_dir(project_root, manifest, store_override);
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
                                            return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", rerr);
                                        }
                                        std::string used_method;
                                        if (!materialize_blob(cas_blob_path(store_root, blob_sha), target_dir / rel, "auto", false, used_method, rerr)) {
                                            return CommandResult::fail(cmd, 6, "ERR_FS_IO_FAILED", rerr);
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
                                                if (tm.contains("requires_editor")) {
                                                    requires_editor = tm.get_bool("requires_editor", false);
                                                }
                                                if (tm.contains("resource_pack")) {
                                                    resource_pack = tm.get_string("resource_pack");
                                                }
                                            } catch (...) {}
                                        }
                                    }
                                    if (best_vmeta.contains("requires_editor")) {
                                        requires_editor = best_vmeta.get_bool("requires_editor", requires_editor);
                                    }
                                    if (best_vmeta.contains("resource_pack") && resource_pack.empty()) {
                                        resource_pack = best_vmeta.get_string("resource_pack");
                                    }
                                    if (bin_rel.empty()) {
                                        if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                                        return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Package '" + matched_pkg_name + "' does not declare bin '" + tool_name + "'");
                                    }
                                    std::string berr;
                                    if (!validate_safe_rel_path(bin_rel, berr)) {
                                        if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                                        return CommandResult::fail(cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", "Unsafe bin path: " + berr);
                                    }
                                    tier = "tier3_remote";
                                    resolved_version = best_ver;
                                    tool_root = target_dir.string();
                                    entry_script = (target_dir / bin_rel).string();
                                    if (!no_cache) {
                                        std::string old_index;
                                        read_file_text(fast_index_path, old_index);
                                        auto now_epoch = static_cast<int64_t>(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
                                        std::string new_row = tool_name + "\t" + best_ver + "\t" + tool_root + "\t" + entry_script + "\t" +
                                                              (requires_editor ? "1" : "0") + "\t" + std::to_string(now_epoch) + "\n";
                                        write_file_atomic(fast_index_path, old_index + new_row, rerr);
                                    }
                                }
                            }
                        }
                    }
                } catch (...) {}
            }
        }

        if (tier == "remote" && cmd == "dlx" && !yes && !is_tty) {
            return CommandResult::fail(cmd, 5, "ERR_USER_REJECTED",
                "Remote gdx execution requires interactive confirmation or --yes in non-TTY environment");
        }
        std::string godot_bin = req.get_string("godot_bin", "");
        if (godot_bin.empty()) {
            if (const char* gb = std::getenv("GDPM_GODOT_BIN"); gb && *gb) godot_bin = gb;
            else if (const char* lg = std::getenv("GDPM_LIBGODOT_PATH"); lg && *lg) godot_bin = lg;
        }

        JsonValue d = JsonValue::object();
        d.as_object_mut()["tool"] = tool_spec;
        d.as_object_mut()["mode"] = cmd;
        d.as_object_mut()["tier"] = tier;
        d.as_object_mut()["tool_root"] = tool_root;
        d.as_object_mut()["entry_script"] = entry_script;
        d.as_object_mut()["version"] = resolved_version;
        d.as_object_mut()["requires_editor"] = requires_editor;
        if (!resource_pack.empty()) d.as_object_mut()["resource_pack"] = resource_pack;
        d.as_object_mut()["godot_bin"] = godot_bin;
        d.as_object_mut()["args"] = req.contains("args") ? req.at_or_null("args") : JsonValue::array();
        d.as_object_mut()["approved"] = true;

        if (should_execute && !entry_script.empty() && !godot_bin.empty()) {
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
            int out_pipe[2] = {-1, -1};
            int err_pipe[2] = {-1, -1};
            if (::pipe(out_pipe) == 0 && ::pipe(err_pipe) == 0) {
                std::vector<std::string> argv_storage;
                argv_storage.push_back(godot_bin);
                argv_storage.push_back("--headless");
                if (requires_editor) argv_storage.push_back("--editor");
                argv_storage.push_back("--path");
                argv_storage.push_back(project_root.string());
                argv_storage.push_back("--script");
                argv_storage.push_back(entry_script);
                argv_storage.push_back("--");
                if (req.contains("args") && req.at_or_null("args").is_array()) {
                    for (const auto& arg_item : req.at_or_null("args").as_array()) {
                        argv_storage.push_back(arg_item.as_string());
                    }
                }
                std::vector<char*> argv_ptrs;
                argv_ptrs.reserve(argv_storage.size() + 1);
                for (auto& s : argv_storage) argv_ptrs.push_back(s.data());
                argv_ptrs.push_back(nullptr);

                pid_t child_pid = ::fork();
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
                    ::execvp(godot_bin.c_str(), argv_ptrs.data());
                    ::_exit(127);
                }
                ::close(out_pipe[1]);
                ::close(err_pipe[1]);
                auto read_all_fd = [](int fd) -> std::string {
                    std::string result;
                    char buf[4096];
                    ssize_t count = 0;
                    while ((count = ::read(fd, buf, sizeof(buf))) > 0) {
                        result.append(buf, static_cast<size_t>(count));
                    }
                    ::close(fd);
                    return result;
                };
                std::string tool_stdout = read_all_fd(out_pipe[0]);
                std::string tool_stderr = read_all_fd(err_pipe[0]);
                int status = 0;
                ::waitpid(child_pid, &status, 0);
                int tool_exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
                d.as_object_mut()["executed"] = true;
                d.as_object_mut()["tool_exit_code"] = int64_t(tool_exit_code);
                d.as_object_mut()["tool_stdout"] = tool_stdout;
                d.as_object_mut()["tool_stderr"] = tool_stderr;
            }
#elif defined(__EMSCRIPTEN__)
            if (!temp_ephemeral_dir.empty()) {
                std::string cleanup_err;
                safe_remove_path(temp_ephemeral_dir, cleanup_err);
            }
            return CommandResult::fail(
                cmd,
                4,
                "ERR_UNSUPPORTED_OPERATION",
                "Spawning external Godot binary is unsupported inside browser WASM sandbox"
            );
#endif
        }

        if (!temp_ephemeral_dir.empty()) {
            std::string cleanup_err;
            safe_remove_path(temp_ephemeral_dir, cleanup_err);
            d.as_object_mut()["ephemeral_cleaned"] = true;
        }
        return CommandResult::success(cmd, std::move(d));
    }

    return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Unknown command: " + cmd);
}

int Engine::run_mcp_stdio(const std::string& project_dir, bool read_only) {
    std::string line;
    std::string last_plan_hash;
    JsonValue last_plan_req = JsonValue::object();

    auto make_schema_obj = [](JsonValue properties, const std::vector<std::string>& required_fields = {}) {
        JsonValue schema = JsonValue::object();
        schema.as_object_mut()["type"] = std::string("object");
        schema.as_object_mut()["properties"] = std::move(properties);
        if (!required_fields.empty()) {
            JsonValue required_arr = JsonValue::array();
            for (const auto& field : required_fields) {
                required_arr.as_array_mut().push_back(field);
            }
            schema.as_object_mut()["required"] = std::move(required_arr);
        }
        schema.as_object_mut()["additionalProperties"] = false;
        return schema;
    };

    auto make_prop = [](const std::string& type_name, const std::string& description) {
        JsonValue prop = JsonValue::object();
        prop.as_object_mut()["type"] = type_name;
        prop.as_object_mut()["description"] = description;
        return prop;
    };

    auto make_enum_prop = [](const std::vector<std::string>& values, const std::string& description) {
        JsonValue prop = JsonValue::object();
        prop.as_object_mut()["type"] = std::string("string");
        JsonValue enum_arr = JsonValue::array();
        for (const auto& val : values) {
            enum_arr.as_array_mut().push_back(val);
        }
        prop.as_object_mut()["enum"] = std::move(enum_arr);
        prop.as_object_mut()["description"] = description;
        return prop;
    };

    auto make_annotations = [](bool is_read_only, bool is_destructive, bool is_idempotent, bool is_open_world) {
        JsonValue ann = JsonValue::object();
        ann.as_object_mut()["readOnlyHint"] = is_read_only;
        ann.as_object_mut()["destructiveHint"] = is_destructive;
        ann.as_object_mut()["idempotentHint"] = is_idempotent;
        ann.as_object_mut()["openWorldHint"] = is_open_world;
        return ann;
    };

    while (std::getline(std::cin, line)) {
        if (line.empty() || line.size() > 1048576) continue;
        JsonValue req;
        try { req = parse_json(line); }
        catch (...) { continue; }

        if (!req.contains("id")) continue;
        JsonValue id = req.at_or_null("id");
        std::string method = req.get_string("method");
        JsonValue params = req.contains("params") ? req.at_or_null("params") : JsonValue::object();

        JsonValue resp = JsonValue::object();
        resp.as_object_mut()["jsonrpc"] = std::string("2.0");
        resp.as_object_mut()["id"] = id;

        if (method == "initialize") {
            JsonValue res = JsonValue::object();
            res.as_object_mut()["protocolVersion"] = std::string("2024-11-05");
            JsonValue info = JsonValue::object();
            info.as_object_mut()["name"] = std::string("gdpm");
            info.as_object_mut()["version"] = std::string(kGdpmVersion);
            res.as_object_mut()["serverInfo"] = std::move(info);
            JsonValue caps = JsonValue::object();
            caps.as_object_mut()["tools"] = JsonValue::object();
            caps.as_object_mut()["resources"] = JsonValue::object();
            caps.as_object_mut()["prompts"] = JsonValue::object();
            res.as_object_mut()["capabilities"] = std::move(caps);
            res.as_object_mut()["instructions"] = std::string(
                "Use gdpm_inspect first, then gdpm_plan to review risk_summary and obtain plan_hash before calling gdpm_apply. "
                "Keep auto_enable false for third-party plugins and inspect gdpm://project/lockfile-summary instead of raw lockfiles."
            );
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "ping") {
            resp.as_object_mut()["result"] = JsonValue::object();
        } else if (method == "tools/list") {
            JsonValue tools = JsonValue::array();
            auto add_tool = [&](const std::string& name, const std::string& desc, bool ro,
                                JsonValue input_schema, JsonValue annotations) {
                if (read_only && !ro) return;
                JsonValue t = JsonValue::object();
                t.as_object_mut()["name"] = name;
                t.as_object_mut()["description"] = desc;
                t.as_object_mut()["inputSchema"] = std::move(input_schema);
                t.as_object_mut()["annotations"] = std::move(annotations);
                tools.as_array_mut().push_back(std::move(t));
            };

            JsonValue inspect_props = JsonValue::object();
            inspect_props.as_object_mut()["limit"] = make_prop("integer", "Maximum number of packages to return.");
            inspect_props.as_object_mut()["cursor"] = make_prop("integer", "Offset cursor for package pagination.");
            inspect_props.as_object_mut()["fields"] = make_prop("string", "Comma-separated dotted fields to project.");
            add_tool("gdpm_inspect", "Inspect godot.json, lockfile sync, ejected packages, editor state, and host flavor", true,
                     make_schema_obj(std::move(inspect_props)), make_annotations(true, false, true, false));

            JsonValue search_props = JsonValue::object();
            search_props.as_object_mut()["query"] = make_prop("string", "Case-insensitive keyword filter.");
            search_props.as_object_mut()["limit"] = make_prop("integer", "Maximum results to return (default 50).");
            search_props.as_object_mut()["cursor"] = make_prop("integer", "Offset cursor for pagination.");
            search_props.as_object_mut()["registry"] = make_prop("string", "Registry alias from godot.json.");
            add_tool("gdpm_search", "Search configured Godot package registries", true,
                     make_schema_obj(std::move(search_props)), make_annotations(true, false, true, true));

            JsonValue outdated_props = JsonValue::object();
            outdated_props.as_object_mut()["limit"] = make_prop("integer", "Maximum outdated items to return.");
            outdated_props.as_object_mut()["cursor"] = make_prop("integer", "Offset cursor for pagination.");
            outdated_props.as_object_mut()["offline"] = make_prop("boolean", "Use offline lockfile data only.");
            add_tool("gdpm_outdated", "Check outdated dependencies", true,
                     make_schema_obj(std::move(outdated_props)), make_annotations(true, false, true, true));

            JsonValue plan_props = JsonValue::object();
            plan_props.as_object_mut()["mode"] = make_enum_prop({"install", "update", "remove"}, "Planned operation mode.");
            plan_props.as_object_mut()["pkg"] = make_prop("string", "Target package ID when mode is remove.");
            plan_props.as_object_mut()["production"] = make_prop("boolean", "Exclude dev_dependencies from the plan.");
            plan_props.as_object_mut()["offline"] = make_prop("boolean", "Resolve offline from existing lockfile and CAS.");
            plan_props.as_object_mut()["store_dir"] = make_prop("string", "Optional CAS store directory override.");
            add_tool("gdpm_plan", "Generate dry-run dependency plan with plan_hash and risk_summary", true,
                     make_schema_obj(std::move(plan_props)), make_annotations(true, false, true, true));

            JsonValue store_status_props = JsonValue::object();
            store_status_props.as_object_mut()["store_dir"] = make_prop("string", "Optional CAS store directory override.");
            add_tool("gdpm_store_status", "Inspect CAS store health and deduplication", true,
                     make_schema_obj(std::move(store_status_props)), make_annotations(true, false, true, false));

            JsonValue apply_props = JsonValue::object();
            apply_props.as_object_mut()["plan_hash"] = make_prop("string", "Exact plan_hash returned by the latest gdpm_plan call.");
            add_tool("gdpm_apply", "Apply a previously planned change using single-use plan_hash", false,
                     make_schema_obj(std::move(apply_props), {"plan_hash"}), make_annotations(false, false, true, true));

            JsonValue eject_props = JsonValue::object();
            eject_props.as_object_mut()["pkg"] = make_prop("string", "Installed package ID to eject.");
            eject_props.as_object_mut()["dry_run"] = make_prop("boolean", "Preview eject without modifying disk.");
            add_tool("gdpm_eject", "Eject a hardlinked package to a local writable copy", false,
                     make_schema_obj(std::move(eject_props), {"pkg"}), make_annotations(false, false, true, false));

            JsonValue export_props = JsonValue::object();
            export_props.as_object_mut()["dereference"] = make_prop("boolean", "Convert symlinked packages to real directories.");
            export_props.as_object_mut()["restore"] = make_prop("boolean", "Restore symlinks saved by a prior dereference.");
            export_props.as_object_mut()["force"] = make_prop("boolean", "Discard local edits when restoring symlinks.");
            export_props.as_object_mut()["dry_run"] = make_prop("boolean", "Audit without changing disk state.");
            add_tool("gdpm_export_prepare", "Audit and dereference symlinks before export", false,
                     make_schema_obj(std::move(export_props)), make_annotations(false, false, true, false));

            JsonValue prune_props = JsonValue::object();
            prune_props.as_object_mut()["dry_run"] = make_prop("boolean", "Preview removals without deleting blobs (default true).");
            prune_props.as_object_mut()["max_age_days"] = make_prop("integer", "Minimum unreferenced blob age in days.");
            prune_props.as_object_mut()["force"] = make_prop("boolean", "Ignore max_age_days while keeping active window guard.");
            prune_props.as_object_mut()["store_dir"] = make_prop("string", "Optional CAS store directory override.");
            add_tool("gdpm_store_prune", "Prune orphaned CAS objects respecting TTL", false,
                     make_schema_obj(std::move(prune_props)), make_annotations(false, true, false, false));

            JsonValue gdx_props = JsonValue::object();
            gdx_props.as_object_mut()["tool"] = make_prop("string", "Tool name or tool@version identifier.");
            gdx_props.as_object_mut()["yes"] = make_prop("boolean", "Explicitly approve remote execution.");
            gdx_props.as_object_mut()["no_cache"] = make_prop("boolean", "Use an isolated temporary directory.");
            gdx_props.as_object_mut()["godot_bin"] = make_prop("string", "Optional Godot executable override.");
            add_tool("gdpm_gdx_run", "Run an approved gdx ephemeral tool", false,
                     make_schema_obj(std::move(gdx_props), {"tool"}), make_annotations(false, true, false, true));

            JsonValue res = JsonValue::object();
            res.as_object_mut()["tools"] = std::move(tools);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "prompts/list") {
            JsonValue prompts = JsonValue::array();
            auto add_prompt = [&](const std::string& name, const std::string& desc, JsonValue args_arr) {
                JsonValue p = JsonValue::object();
                p.as_object_mut()["name"] = name;
                p.as_object_mut()["description"] = desc;
                p.as_object_mut()["arguments"] = std::move(args_arr);
                prompts.as_array_mut().push_back(std::move(p));
            };
            auto make_arg = [](const std::string& name, const std::string& desc, bool required) {
                JsonValue arg = JsonValue::object();
                arg.as_object_mut()["name"] = name;
                arg.as_object_mut()["description"] = desc;
                arg.as_object_mut()["required"] = required;
                return arg;
            };
            add_prompt("gdpm_safe_upgrade", "Inspect outdated dependencies, plan update, audit risk_summary, and apply via plan_hash.", JsonValue::array());
            add_prompt("gdpm_security_audit", "Audit project health, CAS permissions, @tool/EditorPlugin/.gdextension risk files, and symlinks.", JsonValue::array());
            JsonValue conflict_args = JsonValue::array();
            conflict_args.as_array_mut().push_back(make_arg("package", "Conflicting package ID from ERR_SEMVER_CONFLICT.", true));
            add_prompt("gdpm_resolve_conflict", "Diagnose dependency conflict chains and propose a minimal root override.", std::move(conflict_args));
            add_prompt("gdpm_ci_setup", "Verify deterministic lockfile readiness and emit the two-step headless CI workflow.", JsonValue::array());
            JsonValue res = JsonValue::object();
            res.as_object_mut()["prompts"] = std::move(prompts);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "prompts/get") {
            std::string prompt_name = params.get_string("name");
            JsonValue prompt_args = params.contains("arguments") ? params.at_or_null("arguments") : JsonValue::object();
            std::string prompt_desc;
            std::string prompt_text;
            if (prompt_name == "gdpm_safe_upgrade") {
                prompt_desc = "Safe two-phase dependency upgrade workflow";
                prompt_text = "Call gdpm_inspect, then gdpm_outdated, then gdpm_plan with mode='update'. "
                              "Summarize risk_summary (tool_scripts, editor_plugins, gdextensions, executable_paths) before calling gdpm_apply with plan_hash.";
            } else if (prompt_name == "gdpm_security_audit") {
                prompt_desc = "Security and export readiness audit workflow";
                prompt_text = "Read gdpm://project/health, gdpm://project/lockfile-summary, and gdpm://store/status. "
                              "Run gdpm_plan to surface @tool, EditorPlugin, .gdextension, and executable_paths risks, and confirm auto_enable remains false.";
            } else if (prompt_name == "gdpm_resolve_conflict") {
                std::string pkg = prompt_args.get_string("package", "<pkg>");
                prompt_desc = "SemVer diamond conflict remediation workflow";
                prompt_text = "Inspect the ERR_SEMVER_CONFLICT chains for '" + pkg + "'. "
                              "Propose the smallest compatible version pin via gdpm override " + pkg + " <version>, then re-run gdpm_plan.";
            } else if (prompt_name == "gdpm_ci_setup") {
                prompt_desc = "Two-step headless CI readiness workflow";
                prompt_text = "Verify godot-lock.json matches manifest_hash using gdpm_inspect. "
                              "Configure CI Step 1 as 'gdpm ci-install' and Step 2 as 'godot --headless --import'. Never combine --headless --editor --script.";
            } else {
                JsonValue err = JsonValue::object();
                err.as_object_mut()["code"] = int64_t(-32602);
                err.as_object_mut()["message"] = "Unknown prompt name: " + prompt_name;
                resp.as_object_mut()["error"] = std::move(err);
                std::cout << dump_json_compact(resp) << "\n" << std::flush;
                continue;
            }
            JsonValue messages = JsonValue::array();
            JsonValue msg = JsonValue::object();
            msg.as_object_mut()["role"] = std::string("user");
            JsonValue content = JsonValue::object();
            content.as_object_mut()["type"] = std::string("text");
            content.as_object_mut()["text"] = prompt_text;
            msg.as_object_mut()["content"] = std::move(content);
            messages.as_array_mut().push_back(std::move(msg));
            JsonValue res = JsonValue::object();
            res.as_object_mut()["description"] = prompt_desc;
            res.as_object_mut()["messages"] = std::move(messages);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "resources/list") {
            JsonValue resources = JsonValue::array();
            for (const char* uri : {"gdpm://project/manifest", "gdpm://project/lockfile-summary",
                                    "gdpm://project/health", "gdpm://store/status", "gdpm://errors/catalog"}) {
                JsonValue r = JsonValue::object();
                r.as_object_mut()["uri"] = std::string(uri);
                r.as_object_mut()["mimeType"] = std::string("application/json");
                resources.as_array_mut().push_back(std::move(r));
            }
            JsonValue res = JsonValue::object();
            res.as_object_mut()["resources"] = std::move(resources);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "resources/read") {
            std::string uri = params.get_string("uri");
            std::string text = "{}";
            if (uri == "gdpm://project/manifest") {
                read_file_text(fs::path(project_dir) / "godot.json", text);
                text = redact_secrets(text);
            } else if (uri == "gdpm://project/lockfile-summary") {
                std::string lraw;
                if (read_file_text(fs::path(project_dir) / "godot-lock.json", lraw)) {
                    try {
                        JsonValue lk = parse_json(lraw);
                        JsonValue sum = JsonValue::object();
                        sum.as_object_mut()["lockfile_version"] = lk.get_int("lockfile_version", 1);
                        sum.as_object_mut()["manifest_hash"] = lk.get_string("manifest_hash");
                        JsonValue pkgs = JsonValue::object();
                        for (const auto& [k, v] : lk.at_or_null("packages").as_object()) {
                            JsonValue p = JsonValue::object();
                            p.as_object_mut()["version"] = v.get_string("version");
                            p.as_object_mut()["source"] = v.get_string("source");
                            p.as_object_mut()["dependencies"] = v.at_or_null("dependencies");
                            pkgs.as_object_mut()[k] = std::move(p);
                        }
                        sum.as_object_mut()["packages"] = std::move(pkgs);
                        text = dump_json_compact(sum);
                    } catch (...) {}
                }
            } else if (uri == "gdpm://project/health") {
                JsonValue q = JsonValue::object();
                q.as_object_mut()["command"] = std::string("inspect");
                q.as_object_mut()["project"] = project_dir;
                text = dump_json_compact(execute(q).to_envelope(0));
            } else if (uri == "gdpm://store/status") {
                JsonValue q = JsonValue::object();
                q.as_object_mut()["command"] = std::string("store_status");
                q.as_object_mut()["project"] = project_dir;
                text = dump_json_compact(execute(q).to_envelope(0));
            } else if (uri == "gdpm://errors/catalog") {
                text = dump_json_compact(build_error_catalog_json());
            } else {
                JsonValue err = JsonValue::object();
                err.as_object_mut()["code"] = int64_t(-32602);
                err.as_object_mut()["message"] = "Unknown resource URI: " + uri;
                resp.as_object_mut()["error"] = std::move(err);
                std::cout << dump_json_compact(resp) << "\n" << std::flush;
                continue;
            }
            JsonValue contents = JsonValue::array();
            JsonValue cobj = JsonValue::object();
            cobj.as_object_mut()["uri"] = uri;
            cobj.as_object_mut()["mimeType"] = std::string("application/json");
            cobj.as_object_mut()["text"] = text;
            contents.as_array_mut().push_back(std::move(cobj));
            JsonValue res = JsonValue::object();
            res.as_object_mut()["contents"] = std::move(contents);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "tools/call") {
            std::string tname = params.get_string("name");
            JsonValue args = params.contains("arguments") ? params.at_or_null("arguments") : JsonValue::object();
            JsonValue cmd_req = JsonValue::object();
            cmd_req.as_object_mut()["project"] = project_dir;
            CommandResult cr;
            if (tname == "gdpm_inspect") {
                cmd_req.as_object_mut()["command"] = std::string("inspect");
                if (args.contains("limit")) cmd_req.as_object_mut()["limit"] = args.get_int("limit", 50);
                if (args.contains("cursor")) cmd_req.as_object_mut()["cursor"] = args.get_int("cursor", 0);
                if (args.contains("fields")) cmd_req.as_object_mut()["fields"] = args.get_string("fields");
                cr = execute(cmd_req);
            } else if (tname == "gdpm_search") {
                cmd_req.as_object_mut()["command"] = std::string("search");
                cmd_req.as_object_mut()["query"] = args.get_string("query", "");
                if (args.contains("limit")) cmd_req.as_object_mut()["limit"] = args.get_int("limit", 50);
                if (args.contains("cursor")) cmd_req.as_object_mut()["cursor"] = args.get_int("cursor", 0);
                if (args.contains("registry")) cmd_req.as_object_mut()["registry"] = args.get_string("registry");
                cr = execute(cmd_req);
            } else if (tname == "gdpm_outdated") {
                cmd_req.as_object_mut()["command"] = std::string("outdated");
                if (args.contains("limit")) cmd_req.as_object_mut()["limit"] = args.get_int("limit", 50);
                if (args.contains("cursor")) cmd_req.as_object_mut()["cursor"] = args.get_int("cursor", 0);
                if (args.contains("offline")) cmd_req.as_object_mut()["offline"] = args.get_bool("offline", false);
                cr = execute(cmd_req);
            } else if (tname == "gdpm_plan") {
                cmd_req.as_object_mut()["command"] = std::string("plan");
                cmd_req.as_object_mut()["mode"] = args.get_string("mode", "install");
                if (args.contains("pkg")) cmd_req.as_object_mut()["pkg"] = args.get_string("pkg");
                if (args.contains("production")) cmd_req.as_object_mut()["production"] = args.get_bool("production", false);
                if (args.contains("offline")) cmd_req.as_object_mut()["offline"] = args.get_bool("offline", false);
                if (args.contains("store_dir")) cmd_req.as_object_mut()["store_dir"] = args.get_string("store_dir");
                cr = execute(cmd_req);
                if (cr.ok) {
                    last_plan_hash = cr.data.get_string("plan_hash");
                    last_plan_req = cmd_req;
                }
            } else if (tname == "gdpm_apply") {
                if (read_only) {
                    cr = CommandResult::fail("apply", 5, "ERR_USER_REJECTED", "MCP server is in --read-only mode");
                } else {
                    std::string ph = args.get_string("plan_hash");
                    if (ph.empty() || last_plan_hash.empty() || ph != last_plan_hash) {
                        cr = CommandResult::fail("apply", 7, "ERR_LOCKFILE_DRIFT", "plan_hash mismatch or already consumed; run gdpm_plan first");
                    } else {
                        auto live_plan = execute(last_plan_req);
                        std::string live_ph = live_plan.ok ? live_plan.data.get_string("plan_hash") : "";
                        if (live_ph != ph) {
                            last_plan_hash.clear();
                            cr = CommandResult::fail("apply", 7, "ERR_LOCKFILE_DRIFT", "State drifted since gdpm_plan; re-run gdpm_plan");
                        } else {
                            JsonValue apply_req = last_plan_req;
                            std::string planned_mode = last_plan_req.get_string("mode", "install");
                            apply_req.as_object_mut()["command"] = planned_mode;
                            apply_req.as_object_mut()["dry_run"] = false;
                            last_plan_hash.clear();
                            cr = execute(apply_req);
                        }
                    }
                }
            } else if (tname == "gdpm_store_status") {
                cmd_req.as_object_mut()["command"] = std::string("store_status");
                if (args.contains("store_dir")) cmd_req.as_object_mut()["store_dir"] = args.get_string("store_dir");
                cr = execute(cmd_req);
            } else if (!read_only && tname == "gdpm_eject") {
                cmd_req.as_object_mut()["command"] = std::string("eject");
                cmd_req.as_object_mut()["pkg"] = args.get_string("pkg");
                cmd_req.as_object_mut()["dry_run"] = args.get_bool("dry_run", false);
                cr = execute(cmd_req);
            } else if (!read_only && tname == "gdpm_export_prepare") {
                cmd_req.as_object_mut()["command"] = std::string("export_prepare");
                cmd_req.as_object_mut()["dereference"] = args.get_bool("dereference", false);
                cmd_req.as_object_mut()["restore"] = args.get_bool("restore", false);
                cmd_req.as_object_mut()["force"] = args.get_bool("force", false);
                cmd_req.as_object_mut()["dry_run"] = args.get_bool("dry_run", false);
                cr = execute(cmd_req);
            } else if (!read_only && tname == "gdpm_store_prune") {
                cmd_req.as_object_mut()["command"] = std::string("store_prune");
                cmd_req.as_object_mut()["dry_run"] = args.get_bool("dry_run", true);
                if (args.contains("max_age_days")) cmd_req.as_object_mut()["max_age_days"] = args.get_int("max_age_days", 14);
                cmd_req.as_object_mut()["force"] = args.get_bool("force", false);
                if (args.contains("store_dir")) cmd_req.as_object_mut()["store_dir"] = args.get_string("store_dir");
                cr = execute(cmd_req);
            } else if (!read_only && tname == "gdpm_gdx_run") {
                cmd_req.as_object_mut()["command"] = std::string("dlx");
                cmd_req.as_object_mut()["tool"] = args.get_string("tool");
                cmd_req.as_object_mut()["yes"] = args.get_bool("yes", false);
                cmd_req.as_object_mut()["no_cache"] = args.get_bool("no_cache", false);
                if (args.contains("godot_bin")) cmd_req.as_object_mut()["godot_bin"] = args.get_string("godot_bin");
                cr = execute(cmd_req);
            } else {
                cr = CommandResult::fail(tname, read_only ? 5 : 2, read_only ? "ERR_USER_REJECTED" : "ERR_INVALID_ARGS", "Unsupported or read-only blocked tool: " + tname);
            }
            JsonValue content = JsonValue::array();
            JsonValue item = JsonValue::object();
            item.as_object_mut()["type"] = std::string("text");
            item.as_object_mut()["text"] = dump_json_compact(cr.to_envelope(0));
            content.as_array_mut().push_back(std::move(item));
            JsonValue res = JsonValue::object();
            res.as_object_mut()["content"] = std::move(content);
            res.as_object_mut()["isError"] = !cr.ok;
            resp.as_object_mut()["result"] = std::move(res);
        } else {
            JsonValue err = JsonValue::object();
            err.as_object_mut()["code"] = int64_t(-32601);
            err.as_object_mut()["message"] = "Method not found: " + method;
            resp.as_object_mut()["error"] = std::move(err);
        }

        std::cout << dump_json_compact(resp) << "\n" << std::flush;
    }
    return 0;
}

} // namespace gdpm
