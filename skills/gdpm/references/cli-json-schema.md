# gdpm CLI `--json` Envelope, Pagination & MCP Reference

All `gdpm ... --json` commands print a single JSON object to `stdout`:

<!-- gdpm:schema=cli-envelope -->

```json
{
  "schema_version": 1,
  "command": "inspect",
  "gdpm_version": "0.1.0",
  "ok": true,
  "exit_code": 0,
  "duration_ms": 2,
  "data": {},
  "warnings": [],
  "error": null
}
```

All `warnings`, `error.message`, and `error.context` strings pass through the built-in secret redaction gate (`Authorization`, `Cookie`, `Set-Cookie`, URL userinfo, sensitive query parameters, and known token prefixes).

## Agent-First CLI Flags

- `--dry-run --json`: Preview `install`, `add`, `remove`, `eject`, `export-prepare`, `pack`, and `store prune` without touching disk.
- `--fields <csv>`: Project top-level or nested dotted keys from `data` (for example `plan_hash,risk_summary.tool_scripts`). Works identically in CLI, GDScript fallback, and C ABI bindings.
- `--limit <n>`: Cap `list`/`inspect`, `search`, and `outdated` results (default `50`).
- `--cursor <n>`: Offset cursor for paginating `list`/`inspect`, `search`, and `outdated` results. Paginated responses include `total_count`, `truncated`, and `next_cursor` (`integer | null`).
- `--template <game|addon|tool>`, `--no-default-registry` & `--write-git-config`: Scaffold project manifests (defaulting `registries.default` to `https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json`) and recommended `.gitignore`/`.gitattributes` rules on `init`.
- `--tag <tag>`, `--source <asset_store|assetlib|native>`, `--compatible`, `--host-godot-version <ver>` & `--host-engine-flavor <standard|mono>`: Filter `search` results and override target engine compatibility checks. Standalone `gdpm search` falls back to the default community registry when `godot.json` is absent.
- `--exact`: Strip leading `^`/`~` range prefixes when running `add` (omitting `@version` auto-resolves the highest compatible version from the registry; `asset_store:<pkg>` bridges `store_url`).
- `--quarantine` & `--repair`: Isolate or re-download corrupted CAS blobs during `store verify`.
- `--check-only` & `--platform <macos|windows|linux>`: Filter `.gdextension` audits during `export-prepare`.
- `--package <spec>`: Resolve a `bin` entry from a specific package in `gdx`/`dlx` (supports `inline` and `sharded` registries).
- Multi-file `validate`: Pass multiple files (`gdpm validate godot.json godot-lock.json --json`) or `--schema <target>` across all 7 Draft 2020-12 schemas.
- Selective `update`: Pass package IDs (`gdpm update pkg_one`) to refresh only target packages while keeping others locked.
- Non-interactive detection: Setting `CI=true` or `GDPM_NON_INTERACTIVE=1` (or piping `stdin`) disables prompts and fails closed with exit `5` when approval is required.

## Exit Codes

`0` OK | `1` Runtime Error | `2` Invalid Args/Manifest | `3` SemVer/Flavor Conflict | `4` Registry/Network | `5` Security/Integrity | `6` FS/Link Error | `7` Lockfile Drift | `130` Cancelled

## Built-in MCP Server (`gdpm mcp`)

Start via `gdpm mcp --project <dir>` (add `--read-only` for audit sandboxes). Supports `initialize` (with `instructions`), `ping`, `tools/list`, `tools/call`, `resources/list`, `resources/read`, `prompts/list`, and `prompts/get`.

### Tools (10 total; 5 exposed in `--read-only`)

| Tool | `readOnlyHint` | `destructiveHint` | `idempotentHint` | `openWorldHint` | Key Inputs |
| --- | :---: | :---: | :---: | :---: | --- |
| `gdpm_inspect` | `true` | `false` | `true` | `false` | `limit`, `cursor`, `fields` |
| `gdpm_search` | `true` | `false` | `true` | `true` | `query`, `tag`, `bridge_source`, `compatible_only`, `limit`, `cursor`, `registry` |
| `gdpm_outdated` | `true` | `false` | `true` | `true` | `limit`, `cursor`, `offline` |
| `gdpm_plan` | `true` | `false` | `true` | `true` | `mode` (`install`/`update`/`remove`), `pkg`, `production`, `offline`, `store_dir` |
| `gdpm_store_status` | `true` | `false` | `true` | `false` | `store_dir` |
| `gdpm_apply` | `false` | `false` | `true` | `true` | `plan_hash` (required, single-use TOCTOU check) |
| `gdpm_eject` | `false` | `false` | `true` | `false` | `pkg` (required), `dry_run` |
| `gdpm_export_prepare` | `false` | `false` | `true` | `false` | `dereference`, `restore`, `force`, `dry_run` |
| `gdpm_store_prune` | `false` | `true` | `false` | `false` | `dry_run` (default `true`), `max_age_days`, `force`, `store_dir` |
| `gdpm_gdx_run` | `false` | `true` | `false` | `true` | `tool` (required), `yes`, `no_cache`, `godot_bin` |

### Resources (5 URIs)

- `gdpm://project/manifest`: Secret-redacted `godot.json`.
- `gdpm://project/lockfile-summary`: Compact package versions, sources, and dependency edges without verbose `files` maps.
- `gdpm://project/health`: Live `inspect` envelope including `lockfile_synced`, `ejected_packages`, and `editor_running`.
- `gdpm://store/status`: CAS object count, total bytes, and registered projects.
- `gdpm://errors/catalog`: Structured array of all 23 canonical `ERR_*` codes with `exit_code`, `action`, `description`, optional `command`, and `safe_auto`.

### Prompts (4 built-in workflows)

- `gdpm_safe_upgrade`: Two-phase outdated check, risk review, and `plan_hash` apply.
- `gdpm_security_audit`: Health, CAS permissions, `@tool`/`EditorPlugin`/`.gdextension`/`executable_paths`, and symlink audit.
- `gdpm_resolve_conflict`: Diagnose `ERR_SEMVER_CONFLICT` chains for `package` and propose minimal override.
- `gdpm_ci_setup`: Confirm lockfile sync and configure two-step headless CI.
