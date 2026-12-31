---
name: gdpm
description: Manage Godot 4.7.2 dependencies, lockfiles, CAS storage, and ephemeral gdx tools safely via MCP, Agent-First CLI, or Code Mode SDKs.
---

# gdpm Agent Workflow

Choose the narrowest safe interface before taking action:

```text
Task shape
├── IDE / MCP host available       -> Use gdpm MCP tools & gdpm:// resources
├── Single shell command           -> Use gdpm CLI with --json (+ --fields / --limit / --cursor)
└── Batch audit / filtered upgrade -> Use Code Mode SDK (Python GdpmClient / Node.js GdpmClient)
```

## Standard Execution Loop

1. **Inspect first**: Call `gdpm_inspect` (or `gdpm list --json --fields name,manifest_hash,lockfile_synced,ejected_packages,editor_running`). Prefer `gdpm://project/lockfile-summary` over reading raw `godot-lock.json`.
2. **Discover packages**: `gdpm init` configures the default community static index (`https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json`); override with `GDPM_DEFAULT_REGISTRY` or skip via `--no-default-registry`. Use `gdpm_search` (or `gdpm search --tag <t> --source <asset_store|assetlib> --compatible`) to inspect tags and compatibility, and omit `@version` in `gdpm add <pkg>` to resolve the highest compatible version automatically.
3. **Plan before write**: Call `gdpm_plan` with `mode` (`install` | `update` | `remove`) or pass `--dry-run --json` to `install`, `add`, `remove`, `eject`, `export-prepare`, or `store prune`.
4. **Audit risk summary**: Review `risk_summary.tool_scripts`, `risk_summary.editor_plugins`, `risk_summary.gdextensions`, `risk_summary.executable_paths`, and `risk_summary.requires_editor`.
5. **Apply atomically**: In MCP, pass the exact single-use `plan_hash` to `gdpm_apply`. In Code Mode, use `plan_and_apply()` / `planAndApply()` with explicit risk allowances.
6. **Follow structured remediation**: Every failure envelope includes `error.remediation[]` (`action`, `description`, optional `command`, `safe_auto`). Only auto-execute steps with `safe_auto: true`.

## Non-Negotiable Safety Rules

1. **Never auto-enable untrusted plugins**: Keep `auto_enable: false` for third-party packages; surface risk files before enabling.
2. **Never bypass integrity or security gates**: Do not override `ERR_HASH_MISMATCH`, `ERR_ZIP_SECURITY_VIOLATION`, or `ERR_STORE_PERMISSION_UNSAFE`.
3. **Respect `is_link()` and `ejected.json`**: Never delete `res://addons/<pkg>` via raw `rm -rf`; always use `gdpm remove` or `gdpm eject`.
4. **Never commit credentials**: Store tokens in env vars (`GITHUB_TOKEN`) or ignored `.gdpmrc`. Never put tokens in `godot.json` or `godot-lock.json`.
5. **Respect Godot 4.7.2 constraints**:
   - Split headless CI into two steps: `gdpm ci-install`, then `godot --headless --import` (never combine `--headless --editor --script`).
   - Do not modify or remove `gdpm` while running inside the Godot Editor (`ERR_SELF_UPDATE_IN_EDITOR`).
   - Place `gdx` flags before `<tool>` and tool flags after `--`.
6. **Non-interactive safety**: In CI or automated shells, set `CI=true` or `GDPM_NON_INTERACTIVE=1`. Remote uncached `gdx` runs fail closed with exit `5` unless explicitly approved with `--yes`.

## Progressive Reference Index

Read only the reference needed for the current step:

- [CLI JSON envelope, pagination & MCP surface](references/cli-json-schema.md)
- [All 23 `ERR_*` codes & remediation playbook](references/error-remediation.md)
- [Python & Node.js Code Mode recipes](references/codemode-recipes.md)

Keep bilingual documentation synchronized: after editing any canonical English doc and its `zh-CN` mirror under `docs/zh-CN/**`, run `python3 scripts/sync_i18n_docs.py --stamp <path>` and verify with `python3 scripts/sync_i18n_docs.py --check`.
