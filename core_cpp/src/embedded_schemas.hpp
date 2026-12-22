#pragma once
#include <array>
#include <string>

namespace gdpm {

struct EmbeddedSchema {
    const char* key;
    const char* filename;
    const char* content;
};

inline const std::array<EmbeddedSchema, 7>& embedded_schemas() {
    static constexpr std::array<EmbeddedSchema, 7> kSchemas = {{
        {"godot", "godot.schema.json", R"GDPM_SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "urn:gdpm:schema:v1:godot",
  "title": "gdpm Project & Plugin Manifest (godot.json)",
  "type": "object",
  "additionalProperties": false,
  "required": ["name", "version"],
  "properties": {
    "$schema": { "type": "string", "minLength": 1 },
    "name": { "type": "string", "pattern": "^[a-z0-9][a-z0-9_-]{0,63}$" },
    "version": { "type": "string", "minLength": 5 },
    "godot_version": { "type": "string", "default": ">=4.7.0 <5.0.0" },
    "engine_flavor": { "type": "string", "enum": ["any", "standard", "mono"], "default": "any" },
    "runtime": { "type": "string", "enum": ["gdscript", "csharp", "cpp", "wasm", "hybrid"], "default": "gdscript" },
    "install_root": { "type": "string", "default": "res://addons" },
    "cache_dir": { "type": "string", "default": ".godot_pm/cache" },
    "store_dir": { "type": "string", "default": "" },
    "import_method": { "type": "string", "enum": ["auto", "clone", "hardlink", "copy", "virtual_link"], "default": "auto" },
    "registries": { "type": "object", "additionalProperties": { "type": "string" } },
    "dependencies": { "type": "object", "additionalProperties": { "$ref": "#/$defs/DepSpec" } },
    "dev_dependencies": { "type": "object", "additionalProperties": { "$ref": "#/$defs/DepSpec" } },
    "overrides": {
      "type": "object",
      "additionalProperties": { "oneOf": [{ "type": "string", "minLength": 1 }, { "$ref": "#/$defs/DepSpec" }] }
    },
    "bin": { "type": "object", "additionalProperties": { "type": "string" } },
    "requires_editor": { "type": "boolean", "default": false },
    "executable_paths": { "type": "array", "items": { "type": "string" }, "default": [] },
    "resource_pack": { "type": "string", "default": "" },
    "x_metadata": { "type": "object" }
  },
  "$defs": {
    "DepSpec": {
      "type": "object",
      "additionalProperties": false,
      "properties": {
        "source": { "type": "string", "enum": ["registry", "github", "local", "assetlib", "asset_store"], "default": "registry" },
        "repo": { "type": "string" },
        "registry": { "type": "string", "minLength": 1 },
        "version": { "type": "string", "minLength": 1 },
        "asset_id": { "type": "string" },
        "store_url": { "type": "string" },
        "subfolder": { "type": "string" },
        "exclude": { "type": "array", "items": { "type": "string" } },
        "auto_enable": { "type": "boolean", "default": false },
        "path": { "type": "string", "minLength": 1 },
        "link": { "type": "boolean", "default": false }
      }
    }
  }
}
)GDPM_SCHEMA"},
        {"lock", "godot-lock.schema.json", R"GDPM_SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "urn:gdpm:schema:v1:godot-lock",
  "title": "gdpm Deterministic Lockfile (godot-lock.json v1)",
  "type": "object",
  "additionalProperties": false,
  "required": ["lockfile_version", "gdpm_version", "godot_version_constraint", "manifest_hash", "root_dependencies", "packages"],
  "properties": {
    "lockfile_version": { "const": 1 },
    "gdpm_version": { "type": "string", "minLength": 1 },
    "godot_version_constraint": { "type": "string", "minLength": 1 },
    "manifest_hash": { "type": "string", "pattern": "^sha256:[0-9a-f]{64}$" },
    "root_dependencies": { "type": "object", "additionalProperties": { "type": "string" } },
    "packages": { "type": "object" }
  }
}
)GDPM_SCHEMA"},
        {"registry-index", "registry-index.schema.json", R"GDPM_SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "urn:gdpm:schema:v1:registry-index",
  "title": "gdpm Static Registry Root Index (index.json)",
  "type": "object",
  "required": ["index_version", "name", "layout", "packages"],
  "properties": {
    "index_version": { "const": 1 },
    "name": { "type": "string", "minLength": 1 },
    "generated_at": { "type": "string" },
    "layout": { "type": "string", "enum": ["inline", "sharded"] },
    "packages_path_template": { "type": "string" },
    "packages": { "type": "object" },
    "package_details": { "type": "object" }
  }
}
)GDPM_SCHEMA"},
        {"registry-package", "registry-package.schema.json", R"GDPM_SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "urn:gdpm:schema:v1:registry-package",
  "title": "gdpm Static Registry Package Metadata (packages/<name>.json)",
  "type": "object",
  "required": ["schema_version", "name", "versions"],
  "properties": {
    "schema_version": { "const": 1 },
    "name": { "type": "string", "pattern": "^[a-z0-9][a-z0-9_-]{0,63}$" },
    "homepage": { "type": "string" },
    "license": { "type": "string" },
    "bridge": { "type": "object" },
    "versions": { "type": "object" }
  }
}
)GDPM_SCHEMA"},
        {"cli-envelope", "cli-envelope.schema.json", R"GDPM_SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "urn:gdpm:schema:v1:cli-envelope",
  "title": "gdpm CLI --json Envelope",
  "type": "object",
  "additionalProperties": false,
  "required": ["schema_version", "command", "gdpm_version", "ok", "exit_code", "duration_ms", "data", "warnings", "error"],
  "properties": {
    "schema_version": { "const": 1 },
    "command": { "type": "string", "minLength": 1 },
    "gdpm_version": { "type": "string", "minLength": 1 },
    "ok": { "type": "boolean" },
    "exit_code": { "type": "integer", "enum": [0, 1, 2, 3, 4, 5, 6, 7, 130] },
    "duration_ms": { "type": "integer", "minimum": 0 },
    "data": {},
    "warnings": { "type": "array", "items": { "type": "string" } },
    "error": { "type": ["object", "null"] }
  }
}
)GDPM_SCHEMA"},
        {"mcp-plan", "mcp-plan.schema.json", R"GDPM_SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "urn:gdpm:schema:v1:mcp-plan",
  "title": "gdpm MCP / Dry-Run Execution Plan",
  "type": "object",
  "additionalProperties": false,
  "required": ["plan_hash", "manifest_hash", "operations", "risk_summary"],
  "properties": {
    "plan_hash": { "type": "string", "pattern": "^sha256:[0-9a-f]{64}$" },
    "manifest_hash": { "type": "string", "pattern": "^sha256:[0-9a-f]{64}$" },
    "operations": { "type": "array" },
    "risk_summary": { "type": "object" }
  }
}
)GDPM_SCHEMA"},
        {"cas-project-refs", "cas-project-refs.schema.json", R"GDPM_SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "urn:gdpm:schema:v1:cas-project-refs",
  "title": "gdpm CAS Sharded Project Reference Entry",
  "type": "object",
  "additionalProperties": false,
  "required": ["schema_version", "project_root", "lockfile", "lockfile_sha256", "last_seen_at", "referenced_hashes", "referenced_trees"],
  "properties": {
    "schema_version": { "const": 1 },
    "project_root": { "type": "string", "minLength": 1 },
    "lockfile": { "type": "string", "minLength": 1 },
    "lockfile_sha256": { "type": "string", "pattern": "^[0-9a-f]{64}$" },
    "last_seen_at": { "type": "string", "minLength": 1 },
    "referenced_hashes": { "type": "array", "items": { "type": "string" } },
    "referenced_trees": { "type": "array", "items": { "type": "string" } }
  }
}
)GDPM_SCHEMA"},
    }};
    return kSchemas;
}

inline const EmbeddedSchema* find_embedded_schema(const std::string& key) {
    for (const auto& entry : embedded_schemas()) {
        if (key == entry.key) return &entry;
    }
    return nullptr;
}

}
