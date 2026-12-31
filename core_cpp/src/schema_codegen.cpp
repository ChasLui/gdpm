#include "engine_internal.hpp"
#include "embedded_schemas.hpp"

namespace gdpm {

std::string build_ts_types() {
    return R"(export type EngineFlavor = "any" | "standard" | "mono";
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
  libgodot_available: boolean;
  packages: Record<string, unknown>;
  total_count?: number;
  truncated?: boolean;
  next_cursor?: number | null;
}

export interface SearchResultItem {
  name: string;
  latest: string;
  description: string;
  tags?: string[];
  godot_versions?: string;
  bridge_source?: string;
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
    return R"(from typing import Any, Dict, List, Literal, Optional, TypedDict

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
    libgodot_available: bool
    packages: Dict[str, Any]
    total_count: int
    truncated: bool
    next_cursor: Optional[int]

class SearchResultItem(TypedDict, total=False):
    name: str
    latest: str
    description: str
    tags: List[str]
    godot_versions: str
    bridge_source: str

class SearchData(TypedDict):
    query: str
    results: List[SearchResultItem]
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

CommandResult cmd_schema(const RequestContext& ctx) {
    std::string fmt = ctx.req.get_string("format", "jsonschema");
    std::string target_name = ctx.req.get_string("target", "godot");
    if (target_name == "godot-lock") target_name = "lock";
    std::string out_dir = ctx.req.get_string("out", "");
    std::string content;
    JsonValue written = JsonValue::array();
    if (fmt == "ts") {
        content = build_ts_types();
        if (!out_dir.empty() && !ctx.dry_run) {
            std::string err;
            if (!write_file_atomic(fs::path(out_dir), content, err)) return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", err);
            written.as_array_mut().push_back(out_dir);
        }
    } else if (fmt == "pyi") {
        content = build_pyi_types();
        if (!out_dir.empty() && !ctx.dry_run) {
            std::string err;
            if (!write_file_atomic(fs::path(out_dir), content, err)) return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", err);
            written.as_array_mut().push_back(out_dir);
        }
    } else if (fmt == "jsonschema") {
        bool matched = false;
        JsonValue bundle = JsonValue::object();
        for (const auto& sd : embedded_schemas()) {
            if (target_name == "all" || target_name == sd.key) {
                matched = true;
                std::string schema_text(sd.content);
                if (target_name == "all") {
                    bundle.as_object_mut()[sd.filename] = schema_text;
                } else if (content.empty()) {
                    content = schema_text;
                }
                if (!out_dir.empty() && !ctx.dry_run) {
                    std::string err;
                    fs::path p = fs::path(out_dir) / sd.filename;
                    if (!write_file_atomic(p, schema_text, err)) return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", err);
                    written.as_array_mut().push_back(p.string());
                }
            }
        }
        if (!matched) return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Unknown schema target: " + target_name);
        if (target_name == "all") content = dump_json(bundle);
    } else {
        return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Unknown schema format: " + fmt);
    }
    JsonValue d = JsonValue::object();
    d.as_object_mut()["format"] = fmt;
    d.as_object_mut()["target"] = target_name;
    d.as_object_mut()["content"] = content;
    d.as_object_mut()["written"] = std::move(written);
    if (ctx.dry_run) d.as_object_mut()["dry_run"] = true;
    return CommandResult::success(ctx.cmd, std::move(d));
}

}
