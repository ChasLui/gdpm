# JSON Schema specification and cross-runtime validation contract (Draft 2020-12)

> This document is part of the **`gdpm` and `gdx` (Godot 4.7.2 multi-entry package manager)** design documentation set. Navigation: [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [简体中文](./zh-CN/json-schema.md).
> Related documents: [Manifests and Resolution](./manifests-and-resolution.md) · [Multi-Registry Adapters](./registries.md) · [Storage and Linking Engine](./storage-and-linking.md) · [CLI and CI/CD](./cli-and-ci.md) · [Module Contracts](./module-contracts.md) · [AI Agent Integration](./agent-integration.md) · [Testing and Verification Matrix](./testing-and-verification.md)

This document defines the canonical **JSON Schema (Draft 2020-12)** suite for `gdpm` and `gdx`. It covers 7 core data contracts: manifests, lockfiles, registry protocols, the CLI `--json` envelope, MCP plan payloads, and CAS project reference indexes. One single source of truth serves **IDE autocompletion and live validation**, **offline validation in both C++20 and pure GDScript**, **CI static gates (`gdpm validate`)**, and **typed code generation for AI agents and Code Mode (`gdpm schema`)**.

---

## 1. Standard selection and global design principles

1. **Unified Draft 2020-12 version.** All 7 schemas declare `$schema: "https://json-schema.org/draft/2020-12/schema"`. They use `$defs`, `$dynamicRef`, `if/then/else` branches, and `unevaluatedProperties` to express source-specific dependency constraints cleanly.
2. **Offline with zero network calls (bundled first).**
   - Build-time embedding packs all 7 schemas into `libgdpm_core` (read-only static byte arrays) and into the pure GDScript package resources.
   - Running `gdpm validate`, pre-install static checks, or local IDE validation never issues an HTTP request. Air-gapped networks, offline CI runners, and WASI sandboxes work at 100%.
3. **Zero-config IDE integration.**
   - Project `godot.json` files accept an optional `"$schema"` field pointing to a published URI (such as `https://raw.githubusercontent.com/<org>/gdpm/main/schemas/v1/godot.schema.json`) or a local exported file (such as `./.godot_pm/schemas/godot.schema.json`).
   - Planned registration on [SchemaStore.org](https://www.schemastore.org/) will match `godot.json` and `godot-lock.json` automatically so VS Code, Cursor, JetBrains Rider, Neovim, and external Godot editors show hover docs, enum completions, and diagnostics out of the box.
4. **Strict exclusion of `$schema` from `manifest_hash`.**
   - Switching between a local relative schema path and a remote URI must not cause spurious lockfile drift. The `$schema` field never enters the `godot-lock.json` `manifest_hash` digest.
5. **Strict boundaries with explicit extension slots.**
   - Deterministic protocol objects (top-level `godot.json`, `DepSpec`, and `godot-lock.json`) set `additionalProperties: false` to catch typos immediately (for example, `autoEnable` instead of `auto_enable`).
   - Plugins or tools that need custom metadata use the dedicated `"x_metadata"` object slot instead of loosening the core contract.

---

## 2. Canonical schema catalog (7 core contracts)

Schemas are versioned by major protocol directory (`schemas/v1/<name>.schema.json`) and map one-to-one to their domain specifications:

| Schema ID (`--target`) | Canonical filename | Validated target | Strictness policy | Related specification |
| --- | --- | --- | --- | --- |
| `godot` | `godot.schema.json` | Project and plugin manifest `godot.json` | `additionalProperties: false` + `source` conditionals | [Manifests and Resolution](./manifests-and-resolution.md) §1 |
| `lock` | `godot-lock.schema.json` | Deterministic lockfile `godot-lock.json` (v1) | `additionalProperties: false` + two-layer SHA-256 format | [Manifests and Resolution](./manifests-and-resolution.md) §2 |
| `registry-index` | `registry-index.schema.json` | GitHub static registry index `index.json` | Allows forward-compatible `x_*` fields; strictly checks index shape | [Multi-Registry Adapters](./registries.md) §2 |
| `registry-package` | `registry-package.schema.json` | Per-package multi-version metadata `packages/<pkg>.json` | Strict SemVer, archive SHA-256, download URL, and `yanked` | [Multi-Registry Adapters](./registries.md) §2 |
| `cli-envelope` | `cli-envelope.schema.json` | All `gdpm ... --json` output envelopes | `oneOf` separates `ok: true` payloads from `ok: false` errors | [CLI and CI/CD](./cli-and-ci.md) §2 |
| `mcp-plan` | `mcp-plan.schema.json` | `gdpm --dry-run --json` and MCP `gdpm_plan` responses | Strict `plan_hash`, operation list, and risk file classification | [AI Agent Integration](./agent-integration.md) §3 |
| `cas-project-refs` | `cas-project-refs.schema.json` | Sharded CAS reference manifest `projects/<hash>.json` | Strict project-path hash, tree digests, and active timestamp | [Storage and Linking Engine](./storage-and-linking.md) §2 |

---

## 3. Key structural constraints of core schemas

The rules below describe the live Draft 2020-12 contracts in `schemas/v1/*.schema.json`, verbatim-embedded in `core_cpp/src/embedded_schemas.hpp`:

### 3.1 `godot.schema.json` (project and plugin manifest)

- **Required top-level fields:** `name` and `version`.
- **Identifier and version formats:**
  - `name` and keys in `dependencies`, `dev_dependencies`, and `overrides` match `^[a-z0-9][a-z0-9_-]{0,63}$` (lowercase only, preventing cross-platform case collisions #119526).
  - `version` matches SemVer 2.0.0; `godot_version` matches multi-clause SemVer range expressions.
- **Enum allowlists:**
  - `engine_flavor`: `["any", "standard", "mono"]` (default `"any"`).
  - `runtime`: `["gdscript", "csharp", "cpp", "wasm", "hybrid"]` (default `"gdscript"`).
  - `import_method`: `["auto", "clone", "hardlink", "copy", "virtual_link"]` (default `"auto"`).
- **Path sandbox and security patterns:**
  - `install_root` must start with `res://`. Its regex rejects parent-directory traversal segments and backslashes.
  - `subfolder`, `exclude[*]`, `bin.*`, `executable_paths[*]`, and `resource_pack` allow normalized relative paths only. Leading slashes, backslashes, and parent-directory escapes are rejected.
  - `registries.*` must use `https://` (or explicitly labeled local development URLs). Format validation rejects URLs with embedded usernames, passwords, or plaintext tokens.
- **`dependencies`, `dev_dependencies`, and `overrides`:**
  - `dev_dependencies` reuses the exact same `$defs/DepSpec` definition as `dependencies`.
  - `overrides.<pkg>` uses `oneOf`: either a SemVer range string shorthand or a full fork replacement object reusing `$defs/DepSpec`.
- **Conditional `if / then` validation on `DepSpec` by `source`:**
  - `source == "github"`: requires `repo` (matching `^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$`) and `version`. Forbids `path`, `registry`, `asset_id`, and `store_url`.
  - `source == "registry"` (or omitted `source`): requires `version` and allows optional `registry` (default `"default"`). Forbids `repo`, `path`, `asset_id`, and `store_url`.
  - `source == "local"`: requires `path` and allows optional boolean `link`. Forbids `repo`, `registry`, `version`, `asset_id`, `store_url`, `subfolder`, and `exclude`.
  - `source == "assetlib"`: requires numeric string `asset_id` and `version`. Forbids `repo`, `registry`, `path`, and `store_url`.
  - `source == "asset_store"`: requires `store_url` (matching the official store asset path prefix) and `version`. Forbids `repo`, `registry`, `path`, and `asset_id`.

### 3.2 `godot-lock.schema.json` (deterministic lockfile v1)

- **Pinned version:** `lockfile_version` must equal constant `1` (`const: 1`). Unknown major versions fail immediately with exit code `2`.
- **Unified digest formats:**
  - `manifest_hash` matches `^sha256:[0-9a-f]{64}$`.
  - `packages.<pkg>.download.archive_sha256` and `packages.<pkg>.files.<rel_path>.sha256` match lowercase 64-char hex `^[0-9a-f]{64}$`.
- **`local` versus remote package branches:**
  - `source == "local"` requires `local_path` and `link`. It does not require `download` or `files`.
  - Remote packages require `download`, `extraction`, `resolved_from`, and `files` (each file entry carries `sha256`, `size >= 0`, and boolean `executable`).

### 3.3 `cli-envelope.schema.json` and `mcp-plan.schema.json`

- **`cli-envelope`:**
  - Fixed top-level fields: `schema_version` (`const: 1`), `command`, `gdpm_version`, `ok`, `exit_code` (integer `0..7` or `130`), `duration_ms` (non-negative integer), `data`, `warnings` (array), and `error`.
  - When `ok: true`, `data` is non-null and `error` is `null`. When `ok: false`, `data` is `null` and `error` must be an object containing `code` (one of the 23 canonical `ERR_*` codes), `message`, `context`, and the `remediation` array.
- **`mcp-plan`:**
  - Requires `plan_hash` (`^sha256:[0-9a-f]{64}$`), `manifest_hash`, `operations` (`add`, `upgrade`, `downgrade`, `remove`, or `keep`), and `risk_summary` (classifying `@tool`, `EditorPlugin`, `.gdextension`, `executable_paths`, and `requires_editor` risk items).

---

## 4. Schema lifecycle, validation, and code generation architecture

```mermaid
flowchart TD
    Source["Canonical JSON Schema set (Draft 2020-12 / schemas/v1/*.schema.json)"] --> BuildEmbed["Build-time embedding (C++20 static byte arrays + GDScript resources)"]
    Source --> SchemaStore["Community publishing (GitHub Raw URI + SchemaStore.org auto-match)"]
    Source --> GenTypes["gdpm schema code generation (JSON Schema / TypeScript .d.ts / Python .pyi)"]

    BuildEmbed --> CoreVal["libgdpm_core offline validator (strict RFC 8259 + Draft 2020-12 rules)"]
    BuildEmbed --> GdVal["Pure GDScript fallback validator (100% rule parity)"]

    SchemaStore --> IDE["IDE live completion and hover docs (VS Code / Cursor / Rider / Neovim)"]
    GenTypes --> Agent["AI agent / Code Mode / CI static type checks"]

    CoreVal --> Diag["Unified diagnostic output (ERR_MANIFEST_INVALID / exit code 2 / RFC 6901 JSON Pointer)"]
    GdVal --> Diag
```

---

## 5. Cross-runtime offline validation and RFC 6901 diagnostics

To uphold **byte-level behavioral parity** across the 1-core, 11-target architecture, validation runs on two parity-checked paths:

1. **C++20 primary path (`libgdpm_core`).**
   - Uses the custom strict RFC 8259 JSON parser (`json_util.hpp`) and built-in validator (`schema_validator.hpp`) to enforce all 7 Draft 2020-12 schemas (all with `additionalProperties: false`) plus cross-field rules.
   - Exposed through `gdpm_c_api.h` to the runtime-free CLI, GDExtension, `libgodot`, `Godot_mono` C#, Rust, Node.js, Python, Golang, Docker images, and WASM.
2. **Pure GDScript fallback path.**
   - Godot 4.7.2 has no built-in JSON Schema engine. The pure GDScript fallback implements a structured validator with **100% rule parity** across all 7 schemas (required keys, types, enums, regexes, `additionalProperties`, and `source` conditionals) so platforms without native binaries (such as the Android editor) emit identical error codes and field paths.
3. **Runtime semantic checks (above schema validation).**
   - JSON Schema covers structure, types, formats, and conditional fields. Cross-field and filesystem checks (`registries` alias existence, case-insensitive package ID collisions, `godot-lock.json` `manifest_hash` match, and `local` path existence) run right after schema validation and return through the same diagnostic structure.
4. **RFC 6901 JSON Pointer diagnostics.**
   - Failures return `ERR_MANIFEST_INVALID` (exit code `2`) and populate `error.context.violations` with standard **RFC 6901 JSON Pointer** locations and remediation steps so humans, IDEs, and AI agents can pinpoint each line-level defect:

     <!-- gdpm:schema=cli-envelope -->

     ```json
     {
       "schema_version": 1,
       "command": "validate",
       "gdpm_version": "0.1.0",
       "ok": false,
       "exit_code": 2,
       "duration_ms": 8,
       "data": null,
       "warnings": [],
       "error": {
         "code": "ERR_MANIFEST_INVALID",
         "message": "Schema validation failed for godot.json (2 violations)",
         "context": {
           "file": "godot.json",
           "schema": "godot",
           "violations": [
             {
               "pointer": "/dependencies/dialogue_manager/autoEnable",
               "keyword": "additionalProperties",
               "message": "Unknown property 'autoEnable'; did you mean 'auto_enable'?"
             },
             {
               "pointer": "/dependencies/ai_core",
               "keyword": "required",
               "message": "Missing required property 'version' for source 'registry'"
             }
           ]
         },
         "remediation": [
           {
             "action": "fix_manifest_field",
             "description": "Rename 'autoEnable' to 'auto_enable' and declare 'version' for 'ai_core'",
             "safe_auto": false
           }
         ]
       }
     }
     ```

---

## 6. CLI, IDE, and AI agent integration workflows

### 6.1 Command-line static validation (`gdpm validate`)

```bash
# Validate godot.json and godot-lock.json (if present) in the project root
gdpm validate

# Validate explicit files in CI gates or registry PR checks with JSON output
gdpm validate godot.json godot-lock.json --json
gdpm validate --schema registry-index index.json --json
```

### 6.2 Offline schema export and derived types (`gdpm schema`)

```bash
# Export all 7 JSON Schemas to a local directory for offline IDEs or external tools
gdpm schema --target all --format jsonschema --out .godot_pm/schemas

# Print a single schema to stdout for agents or editor plugins
gdpm schema --target godot --format jsonschema

# Generate TypeScript (.d.ts) or Python (.pyi) type stubs for Code Mode
gdpm schema --target all --format ts --out .godot_pm/types/gdpm.d.ts
gdpm schema --target all --format pyi --out .godot_pm/types/gdpm.pyi
```

### 6.3 Integration with `gdpm init` and the MCP server

- **`gdpm init`:** Writes a `godot.json` containing `"$schema"` by default. Use `--template` and `--write-git-config` to customize starter files, `.gitignore`, and `.gitattributes`.
- **MCP server:** Agents fetch exact definitions via `gdpm schema --target <name> --format jsonschema` or read-only resources. MCP tool input schemas also reuse the same Draft 2020-12 `$defs` subset to prevent CLI-to-MCP field drift.

---

## 7. Version evolution policy and conformance acceptance

1. **Backward-compatible changes (minor updates inside `v1`).**
   - Inside `schemas/v1/`, only additive optional fields and widened enums are allowed. Never delete required fields, tighten valid formats, or change field types.
2. **Breaking upgrades (`v2` major version).**
   - Create `schemas/v2/` only when `godot-lock.json` `lockfile_version` or CLI `schema_version` increments to `2`. Keep `v1` schemas around for legacy project validation and migration diagnostics.
3. **Cross-runtime conformance and regression gates** (tracked in [Testing and Verification Matrix](./testing-and-verification.md)):
   - **Conformance fixtures:** Maintain valid and boundary-invalid fixtures for all 7 schemas (typos, missing required fields, invalid `source` combinations, path escapes, and non-64-char SHA-256 digests). Require the C++20 validator, pure GDScript validator, and external Draft 2020-12 validators (such as Python `jsonschema` or Node `ajv`) to return identical accept/reject decisions and JSON Pointer paths.
   - **CI docs and self-hosting checks:** All example `godot.json`, `godot-lock.json`, registry fixtures, and `--json` integration outputs are automatically validated against their matching schemas so documentation and code stay aligned.
