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
    "version": {
      "type": "string",
      "pattern": "^[vV]?(?:0|[1-9][0-9]*)\\.(?:0|[1-9][0-9]*)(?:\\.(?:0|[1-9][0-9]*))?(?:-(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*)(?:\\.(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*))*)?(?:\\+[0-9A-Za-z-]+(?:\\.[0-9A-Za-z-]+)*)?$"
    },
    "godot_version": { "type": "string", "minLength": 1, "default": ">=4.7.0 <5.0.0" },
    "engine_flavor": { "type": "string", "enum": ["any", "standard", "mono"], "default": "any" },
    "runtime": { "type": "string", "enum": ["gdscript", "csharp", "cpp", "wasm", "hybrid"], "default": "gdscript" },
    "install_root": {
      "type": "string",
      "pattern": "^res://(?!/)(?!.*\\\\)(?!\\.\\.(?:/|$))(?!\\.(?:/|$))(?!.*/\\.\\.(?:/|$))(?!.*/\\.(?:/|$))(?!.*//).+$",
      "default": "res://addons"
    },
    "cache_dir": { "type": "string", "default": ".godot_pm/cache" },
    "store_dir": { "type": "string", "default": "" },
    "import_method": { "type": "string", "enum": ["auto", "clone", "hardlink", "copy", "virtual_link"], "default": "auto" },
    "registries": {
      "type": "object",
      "additionalProperties": {
        "type": "string",
        "pattern": "^(?:https?|file)://[^@\\s]+$"
      }
    },
    "dependencies": {
      "type": "object",
      "propertyNames": { "pattern": "^[a-z0-9][a-z0-9_-]{0,63}$" },
      "additionalProperties": { "$ref": "#/$defs/DepSpec" }
    },
    "dev_dependencies": {
      "type": "object",
      "propertyNames": { "pattern": "^[a-z0-9][a-z0-9_-]{0,63}$" },
      "additionalProperties": { "$ref": "#/$defs/DepSpec" }
    },
    "overrides": {
      "type": "object",
      "propertyNames": { "pattern": "^[a-z0-9][a-z0-9_-]{0,63}$" },
      "additionalProperties": { "oneOf": [{ "type": "string", "minLength": 1 }, { "$ref": "#/$defs/DepSpec" }] }
    },
    "bin": {
      "type": "object",
      "propertyNames": { "minLength": 1 },
      "additionalProperties": { "type": "string", "minLength": 1 }
    },
    "requires_editor": { "type": "boolean", "default": false },
    "executable_paths": { "type": "array", "items": { "type": "string", "minLength": 1 }, "default": [] },
    "resource_pack": { "type": "string", "default": "" },
    "x_metadata": { "type": "object" }
  },
  "$defs": {
    "DepSpec": {
      "type": "object",
      "additionalProperties": false,
      "properties": {
        "source": { "type": "string", "enum": ["registry", "github", "local", "assetlib", "asset_store"], "default": "registry" },
        "repo": { "type": "string", "pattern": "^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$" },
        "registry": { "type": "string", "minLength": 1 },
        "version": { "type": "string", "minLength": 1 },
        "asset_id": { "type": "string", "pattern": "^[0-9]+$" },
        "store_url": { "type": "string", "pattern": "^https://\\S+$" },
        "subfolder": { "type": "string" },
        "exclude": { "type": "array", "items": { "type": "string", "minLength": 1 } },
        "auto_enable": { "type": "boolean", "default": false },
        "path": { "type": "string", "minLength": 1 },
        "link": { "type": "boolean", "default": false }
      },
      "allOf": [
        {
          "if": { "properties": { "source": { "const": "github" } }, "required": ["source"] },
          "then": {
            "required": ["repo", "version"],
            "not": { "anyOf": [{ "required": ["path"] }, { "required": ["registry"] }, { "required": ["asset_id"] }, { "required": ["store_url"] }] }
          }
        },
        {
          "if": { "properties": { "source": { "const": "local" } }, "required": ["source"] },
          "then": {
            "required": ["path"],
            "not": { "anyOf": [{ "required": ["repo"] }, { "required": ["registry"] }, { "required": ["version"] }, { "required": ["asset_id"] }, { "required": ["store_url"] }, { "required": ["subfolder"] }, { "required": ["exclude"] }] }
          }
        },
        {
          "if": { "properties": { "source": { "const": "assetlib" } }, "required": ["source"] },
          "then": {
            "required": ["asset_id", "version"],
            "not": { "anyOf": [{ "required": ["repo"] }, { "required": ["registry"] }, { "required": ["path"] }, { "required": ["store_url"] }] }
          }
        },
        {
          "if": { "properties": { "source": { "const": "asset_store" } }, "required": ["source"] },
          "then": {
            "required": ["store_url", "version"],
            "not": { "anyOf": [{ "required": ["repo"] }, { "required": ["path"] }, { "required": ["asset_id"] }] }
          }
        },
        {
          "if": { "not": { "required": ["source"] } },
          "then": {
            "required": ["version"],
            "not": { "anyOf": [{ "required": ["repo"] }, { "required": ["path"] }, { "required": ["asset_id"] }, { "required": ["store_url"] }] }
          }
        },
        {
          "if": { "properties": { "source": { "const": "registry" } }, "required": ["source"] },
          "then": {
            "required": ["version"],
            "not": { "anyOf": [{ "required": ["repo"] }, { "required": ["path"] }, { "required": ["asset_id"] }, { "required": ["store_url"] }] }
          }
        }
      ]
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
    "packages": {
      "type": "object",
      "propertyNames": { "pattern": "^[a-z0-9][a-z0-9_-]{0,63}$" },
      "additionalProperties": { "$ref": "#/$defs/LockedPackage" }
    }
  },
  "$defs": {
    "FileMeta": {
      "type": "object",
      "additionalProperties": false,
      "required": ["sha256", "size"],
      "properties": {
        "sha256": { "type": "string", "pattern": "^[0-9a-f]{64}$" },
        "size": { "type": "integer", "minimum": 0 },
        "executable": { "type": "boolean" }
      }
    },
    "LockedPackage": {
      "type": "object",
      "additionalProperties": false,
      "required": ["source", "version"],
      "properties": {
        "source": { "type": "string", "enum": ["registry", "github", "local", "assetlib", "asset_store"] },
        "version": { "type": "string", "minLength": 1 },
        "local_path": { "type": "string" },
        "link": { "type": "boolean" },
        "auto_enable": { "type": "boolean" },
        "dev": { "type": "boolean" },
        "overridden": { "type": "boolean" },
        "requires_editor": { "type": "boolean" },
        "godot_version": { "type": "string" },
        "bin": { "type": "object", "additionalProperties": { "type": "string" } },
        "dependencies": { "type": "object", "additionalProperties": { "type": "string" } },
        "resolved_from": { "type": "object" },
        "download": {
          "type": "object",
          "additionalProperties": false,
          "required": ["url"],
          "properties": {
            "url": { "type": "string" },
            "archive_sha256": { "type": "string", "pattern": "^(?:[0-9a-f]{64})?$" }
          }
        },
        "extraction": {
          "type": "object",
          "additionalProperties": false,
          "properties": {
            "strip_single_root": { "type": "boolean" },
            "subfolder": { "type": "string" },
            "exclude": { "type": "array", "items": { "type": "string" } },
            "executable_paths": { "type": "array", "items": { "type": "string" } }
          }
        },
        "files": {
          "type": "object",
          "additionalProperties": { "$ref": "#/$defs/FileMeta" }
        }
      }
    }
  }
}
)GDPM_SCHEMA"},
        {"registry-index", "registry-index.schema.json", R"GDPM_SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "urn:gdpm:schema:v1:registry-index",
  "title": "gdpm Static Registry Root Index (index.json)",
  "type": "object",
  "additionalProperties": false,
  "required": ["index_version", "name", "layout", "packages"],
  "properties": {
    "index_version": { "const": 1 },
    "name": { "type": "string", "minLength": 1 },
    "generated_at": { "type": "string", "format": "date-time" },
    "layout": { "type": "string", "enum": ["inline", "sharded"] },
    "packages_path_template": { "type": "string", "minLength": 1 },
    "packages": {
      "type": "object",
      "propertyNames": { "pattern": "^[a-z0-9][a-z0-9_-]{0,63}$" },
      "additionalProperties": {
        "type": "object",
        "properties": {
          "latest": { "type": "string" },
          "description": { "type": "string" },
          "godot_versions": { "type": "string" },
          "bridge_source": { "type": "string" },
          "tags": { "type": "array", "items": { "type": "string" } }
        }
      }
    },
    "package_details": {
      "type": "object",
      "propertyNames": { "pattern": "^[a-z0-9][a-z0-9_-]{0,63}$" },
      "additionalProperties": { "$ref": "urn:gdpm:schema:v1:registry-package" }
    }
  },
  "if": { "properties": { "layout": { "const": "sharded" } }, "required": ["layout"] },
  "then": { "required": ["packages_path_template"] }
}
)GDPM_SCHEMA"},
        {"registry-package", "registry-package.schema.json", R"GDPM_SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "urn:gdpm:schema:v1:registry-package",
  "title": "gdpm Static Registry Package Metadata (packages/<name>.json)",
  "type": "object",
  "additionalProperties": false,
  "required": ["schema_version", "name", "versions"],
  "properties": {
    "schema_version": { "const": 1 },
    "name": { "type": "string", "pattern": "^[a-z0-9][a-z0-9_-]{0,63}$" },
    "description": { "type": "string" },
    "latest": { "type": "string" },
    "homepage": { "type": "string" },
    "license": { "type": "string" },
    "store_url": { "type": "string", "pattern": "^https://\\S+$" },
    "bridge": { "type": "object" },
    "versions": {
      "type": "object",
      "additionalProperties": { "$ref": "#/$defs/VersionEntry" }
    }
  },
  "$defs": {
    "VersionEntry": {
      "type": "object",
      "additionalProperties": false,
      "required": ["download_url"],
      "properties": {
        "download_url": { "type": "string", "minLength": 1 },
        "archive_sha256": { "type": "string", "pattern": "^(?:[0-9a-f]{64})?$" },
        "godot_version": { "type": "string" },
        "engine_flavor": { "type": "string", "enum": ["any", "standard", "mono"] },
        "dependencies": { "type": "object", "additionalProperties": { "type": "string" } },
        "bin": { "type": "object", "additionalProperties": { "type": "string" } },
        "executable_paths": { "type": "array", "items": { "type": "string" } },
        "requires_editor": { "type": "boolean" },
        "resource_pack": { "type": "string" },
        "strip_single_root": { "type": "boolean" },
        "subfolder": { "type": "string" },
        "yanked": { "type": "boolean" }
      }
    }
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
    "error": {
      "oneOf": [
        { "type": "null" },
        { "$ref": "#/$defs/EnvelopeError" }
      ]
    }
  },
  "allOf": [
    {
      "if": { "properties": { "ok": { "const": true } }, "required": ["ok"] },
      "then": {
        "properties": {
          "exit_code": { "const": 0 },
          "error": { "type": "null" }
        }
      },
      "else": {
        "properties": {
          "exit_code": { "not": { "const": 0 } },
          "data": { "type": "null" },
          "error": { "$ref": "#/$defs/EnvelopeError" }
        }
      }
    }
  ],
  "$defs": {
    "RemediationItem": {
      "type": "object",
      "additionalProperties": false,
      "required": ["action", "description", "safe_auto"],
      "properties": {
        "action": { "type": "string", "minLength": 1 },
        "description": { "type": "string", "minLength": 1 },
        "command": { "type": "string" },
        "safe_auto": { "type": "boolean" }
      }
    },
    "EnvelopeError": {
      "type": "object",
      "additionalProperties": false,
      "required": ["code", "message", "context", "remediation"],
      "properties": {
        "code": {
          "type": "string",
          "enum": [
            "ERR_INVALID_ARGS",
            "ERR_MANIFEST_INVALID",
            "ERR_LOCKFILE_UNSUPPORTED",
            "ERR_SEMVER_CONFLICT",
            "ERR_SOURCE_CONFLICT",
            "ERR_GODOT_VERSION_INCOMPATIBLE",
            "ERR_ENGINE_FLAVOR_MISMATCH",
            "ERR_REGISTRY_NOT_FOUND",
            "ERR_AUTH_REQUIRED",
            "ERR_RATE_LIMITED",
            "ERR_UPSTREAM_5XX",
            "ERR_NETWORK_TIMEOUT",
            "ERR_SCHEMA_INVALID",
            "ERR_UNSUPPORTED_OPERATION",
            "ERR_HASH_MISMATCH",
            "ERR_ZIP_SECURITY_VIOLATION",
            "ERR_USER_REJECTED",
            "ERR_STORE_PERMISSION_UNSAFE",
            "ERR_FS_IO_FAILED",
            "ERR_LOCAL_DEP_MISSING",
            "ERR_SELF_UPDATE_IN_EDITOR",
            "ERR_LOCKFILE_DRIFT",
            "ERR_CANCELLED"
          ]
        },
        "message": { "type": "string" },
        "context": { "type": "object" },
        "remediation": { "type": "array", "items": { "$ref": "#/$defs/RemediationItem" } }
      }
    }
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
    "operations": {
      "type": "array",
      "items": {
        "type": "object",
        "additionalProperties": false,
        "required": ["action", "pkg_id"],
        "properties": {
          "action": { "type": "string", "enum": ["add", "keep", "remove", "update"] },
          "pkg_id": { "type": "string", "minLength": 1 },
          "version": { "type": "string" },
          "source": { "type": "string" },
          "installed": { "type": "boolean" }
        }
      }
    },
    "risk_summary": {
      "type": "object",
      "additionalProperties": false,
      "required": ["tool_scripts", "editor_plugins", "gdextensions", "executable_paths", "requires_editor"],
      "properties": {
        "tool_scripts": { "type": "array", "items": { "type": "string" } },
        "editor_plugins": { "type": "array", "items": { "type": "string" } },
        "gdextensions": { "type": "array", "items": { "type": "string" } },
        "executable_paths": { "type": "array", "items": { "type": "string" } },
        "requires_editor": { "type": "boolean" }
      }
    }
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
    "last_seen_at": { "type": "string", "format": "date-time", "minLength": 1 },
    "referenced_hashes": { "type": "array", "items": { "type": "string", "pattern": "^[0-9a-f]{64}$" } },
    "referenced_trees": { "type": "array", "items": { "type": "string", "pattern": "^[0-9a-f]{64}$" } }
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
