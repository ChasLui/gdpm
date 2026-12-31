# AI agent integration specification (CLI, MCP, Skill, and Code Mode)

> This document is part of the **`gdpm` and `gdx` (Godot 4.7.2 multi-entry package manager)** design documentation set. Navigation: [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [简体中文](./zh-CN/agent-integration.md).
> Related documents: [Architecture Overview](./architecture.md) · [CLI and CI/CD](./cli-and-ci.md) · [Module Contracts](./module-contracts.md) · [Security Boundaries and Roadmap](./security-and-roadmap.md) · [Performance Architecture](./performance.md) · [Testing and Verification Matrix](./testing-and-verification.md)

This document defines the four-layer integration specification of `gdpm` and `gdx` for AI coding assistants and automated agents (such as Gemini, Claude Code, Cursor, Codex, CI agents, and custom orchestrators): **Agent-first CLI**, **built-in MCP server**, **standard Agent Skill (`SKILL.md`)**, and **Code Mode programmatic orchestration**. Every agent entry point reuses `libgdpm_core` and the same security boundaries. None introduces a bypass around validation or safety checks.

---

## 1. Four-layer agent integration overview

Different agent hosts and task shapes fit different interaction modes. `gdpm` exposes four progressive layers so a single interface does not cause tool bloat or context overflow:

```mermaid
flowchart TD
    Agent["AI agent or orchestrator (IDE / CLI / CI / Cloud)"] --> ModeSelect{"Select layer by task shape"}

    ModeSelect -->|"Single shell step"| AgentCLI["1. Agent-first CLI (--json / --dry-run / remediation)"]
    ModeSelect -->|"Direct tool protocol"| MCPServer["2. Built-in MCP server (gdpm mcp --transport stdio)"]
    ModeSelect -->|"Workflow guidance"| SkillPkg["3. Standard Agent Skill (skills/gdpm/SKILL.md)"]
    ModeSelect -->|"Multi-step filtering and batching"| CodeMode["4. Code Mode (TS/Python/Rust SDK + gdpm schema + WASM sandbox)"]

    AgentCLI --> CABI["libgdpm_core (C++20 / C ABI) or pure GDScript fallback"]
    MCPServer --> CABI
    CodeMode --> CABI
    SkillPkg -.->|"Guides exact calls"| AgentCLI
    SkillPkg -.->|"Guides safe orchestration"| MCPServer
    SkillPkg -.->|"Guides typed scripts"| CodeMode

    CABI --> Guard["Unified security and transaction gate (plan_hash two-phase commit / auto_enable:false / secret redaction)"]
```

| Integration layer | Best fit | Token efficiency and latency | Core capabilities |
| --- | --- | --- | --- |
| **1. Agent-first CLI** | Any agent with shell access | Medium (depends on `--fields` and `--limit` pruning) | Zero interactive hangs, single-object `--json` envelope, `--dry-run` on write commands, and structured `remediation` hints |
| **2. Built-in MCP server** | IDEs and agents supporting Model Context Protocol | High (on-demand resources and 10 focused tools) | Runtime-free C++ binary ships `gdpm mcp` (stdio JSON-RPC 2.0) with `--read-only` and `plan_hash` two-phase commit |
| **3. Agent Skill (`SKILL.md`)** | General agents following team conventions and gotchas | Very high (progressive disclosure, body `< 200` lines) | Encodes Godot 4.7.2 issue workarounds, flat conflict resolution, `overrides`, and two-step headless CI workflow |
| **4. Code Mode (programmatic orchestration)** | Batch upgrades, dependency audits, and multi-repo governance | **Highest (collapses 10+ round trips into 1 script run)** | Exports `.d.ts`, `.pyi`, and JSON Schema via `gdpm schema`; orchestrates with Python, TS, Rust, or WASM SDK and returns only a summary |

---

## 2. Layer 1: Agent-first CLI specification

Human-oriented CLIs suffer from interactive prompts, ANSI escape noise, unbounded output that overflows context windows, and errors without repair hints. Beyond the base [CLI specification](./cli-and-ci.md), the `gdpm` CLI enforces four agent-friendly contracts:

1. **Zero-hang non-interactive detection.**
   - When `gdpm` detects a non-TTY `stdin`, `CI=true`, or `GDPM_NON_INTERACTIVE=1`, it disables interactive prompts, progress spinners, and ANSI colors.
   - When a high-risk action requires human approval (such as an uncached remote `gdx` tool or `executable_paths` permission grant), `gdpm` exits immediately with code `5` and a structured JSON error. It never blocks on input.
2. **Context-window protection (`--fields` and `--limit`).**
   - In `--json` mode, `list`, `outdated`, `search`, and `store status` support `--limit <n>` (default cap `50`), `--cursor <token>` pagination, and `--fields <csv>` field projection. Large projects or public indexes do not dump hundreds of kilobytes into agent context.
3. **Dry-run previews on all mutating commands (`--dry-run --json`).**
   - `install`, `add`, `remove`, `update`, `eject`, `export-prepare`, and `store prune` all support `--dry-run --json`. Each returns a structured `PlanDiff` with add/upgrade/remove operations, risk-file highlights (`@tool`, `EditorPlugin`, `.gdextension`), and a `plan_hash` so an agent can review before applying.
4. **Structured `remediation` hints.**
   - Failed `--json` envelopes include a machine-readable `remediation` array inside `error`. Each entry names a suggested action, optional command, and whether automatic execution is safe:

     <!-- gdpm:schema=cli-envelope -->

     ```json
     {
       "schema_version": 1,
       "command": "add",
       "gdpm_version": "0.1.0",
       "ok": false,
       "exit_code": 3,
       "duration_ms": 12,
       "data": null,
       "warnings": [],
       "error": {
         "code": "ERR_SEMVER_CONFLICT",
         "message": "Cannot converge shared_math: ^1.4.0 vs ^2.1.0",
         "context": { "package": "shared_math", "chains": ["ai_core@1.2.4 -> ^1.4.0", "combat_fx@2.0.1 -> ^2.1.0"] },
         "remediation": [
           { "action": "add_override", "description": "Pin shared_math in root godot.json overrides", "command": "gdpm override shared_math 2.1.0", "safe_auto": false }
         ]
       }
     }
     ```

---

## 3. Layer 2: Built-in MCP server specification (`gdpm mcp`)

The native C++20 binary embeds an MCP (Model Context Protocol, JSON-RPC 2.0) stdio server. It starts with no Node.js or Python runtime required:

```bash
# Standard stdio mode for local IDEs and agents
gdpm mcp --project /path/to/godot-project

# Read-only audit sandbox mode (exposes read-only tools and resources only)
gdpm mcp --project /path/to/godot-project --read-only
```

### 3.1 Compact high-signal tool set (10 core tools)

To avoid dozens of fragmented tools that dilute tool selection, `gdpm mcp` separates read-only inspection from controlled mutation and marks every tool with MCP annotations:

| MCP tool name | Permission annotation | Responsibility |
| --- | --- | --- |
| `gdpm_inspect` | `readOnlyHint: true` | Returns `godot.json`, lockfile sync state, host Godot version and `engine_flavor`, ejected packages, and CAS health summary in one call |
| `gdpm_search` | `readOnlyHint: true` | Searches configured registries or the default community index with pagination by keyword, `tag`, `bridge_source`, and `compatible_only` (host `godot_version`) |
| `gdpm_outdated` | `readOnlyHint: true` | Lists compatible upgrades and major-version changes |
| `gdpm_plan` | `readOnlyHint: true` | Solves `install`, `update`, or `remove`, scans risk files (`@tool`, `EditorPlugin`, `.gdextension`, `executable_paths`), and returns a unique `plan_hash` |
| `gdpm_store_status` | `readOnlyHint: true` | Reports same-volume CAS path, deduplication ratio, active project count, and reclaimable size estimate |
| `gdpm_apply` | `idempotentHint: true` | **Requires the `plan_hash` from `gdpm_plan`** to apply atomically (prevents TOCTOU drift between planning and execution); keeps `auto_enable: false` by default |
| `gdpm_eject` | `destructiveHint: false` | Unlinks a package into a writable local copy and records it in `.godot_pm/ejected.json` |
| `gdpm_export_prepare` | `idempotentHint: true` | Audits or dereferences `.gdextension` symlinks (#109075) and checks case consistency (#119526) |
| `gdpm_store_prune` | `destructiveHint: true` | Supports `dry_run: true` preview, then reclaims orphaned CAS blobs and `trees/` respecting TTL and the 10-minute active-write grace window |
| `gdpm_gdx_run` | `destructiveHint: true` | Runs a local or approved `gdx` tool; uncached remote packages or `requires_editor: true` require human approval or explicit policy allowlisting and are denied silently by default |

Plan objects returned by `gdpm_plan` and `gdpm --dry-run --json` conform to `schemas/v1/mcp-plan.schema.json`:

<!-- gdpm:schema=mcp-plan -->

```json
{
  "plan_hash": "sha256:0f1e2d3c4b5a69788796a5b4c3d2e1f00f1e2d3c4b5a69788796a5b4c3d2e1f0",
  "manifest_hash": "sha256:9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
  "operations": [
    {
      "action": "update",
      "pkg_id": "dialogue_manager",
      "version": "3.4.2",
      "source": "registry"
    }
  ],
  "risk_summary": {
    "tool_scripts": [],
    "editor_plugins": ["dialogue_manager/plugin.cfg"],
    "gdextensions": [],
    "executable_paths": [],
    "requires_editor": false
  }
}
```

### 3.2 MCP resources (on-demand read-only URIs)

Lightweight read-only resource URIs prevent agents from running extra commands or loading multi-thousand-line lockfiles verbatim:

- `gdpm://project/manifest`: Normalized `godot.json`.
- `gdpm://project/lockfile-summary`: Package names, versions, sources, and dependency edges only (omits verbose `files` hash maps to shrink context).
- `gdpm://project/health`: Lock drift, missing packages, `ejected` state, and engine-version compatibility diagnostics.
- `gdpm://store/status`: Same-volume CAS status and probed link capabilities.
- `gdpm://errors/catalog`: The 23 canonical stable error codes and their remediation mappings.

---

## 4. Layer 3: Standard agent skill specification (`skills/gdpm/`)

The repository distributes a cross-platform Agent Skill package (compatible with Antigravity, Claude Code, Codex, Gemini CLI, Oh My Pi, and Pi) structured with progressive disclosure:

```text
skills/gdpm/
├── SKILL.md                       # Entry skill file (YAML frontmatter + <200-line decision tree and safety rules)
└── references/
    ├── cli-json-schema.md         # --json envelope, --fields, and exit-code quick reference (read on demand)
    ├── error-remediation.md       # Standardized troubleshooting guide for conflicts, drift, and mismatches (read on demand)
    └── codemode-recipes.md        # Python, TypeScript, and Rust Code Mode orchestration examples
```

Core instructions inside `SKILL.md`:

1. **Inspect, plan, then apply.** Start with `gdpm_inspect` or `gdpm list --json`. Before any dependency mutation, run `gdpm_plan` or `--dry-run --json` and inspect flagged risk files.
2. **Do not auto-enable.** Never set `auto_enable` to `true` after adding a third-party plugin. Always report detected `@tool`, `EditorPlugin`, `.gdextension`, and `executable_paths` entries to the user.
3. **Follow Godot 4.7.2 safety rules.** Split CI into two steps (`ci-install` and `godot --headless --import`; never combine `--headless --editor --script`). Never hot-upgrade `gdpm` inside a running editor. Pass `gdx` arguments after the `--` separator.

---

## 5. Layer 4: Code Mode programmatic orchestration

For batch dependency tasks (such as updating only patch releases among 12 dependencies that add no `@tool` scripts), tool calling alone needs a dozen LLM round trips and floods context with intermediate payloads. Using the 1-core, 11-target bindings (**Python (`gdpm`), Node.js/TS (`@gdpm/core`), Rust (`gdpm-rs`), Golang (`gdpm-go`), WASM, and Docker**), `gdpm` supports Code Mode natively:

1. **Self-describing type contracts (typed code generation).**
   - `gdpm schema --format <jsonschema|ts|pyi>` prints the authoritative JSON Schema, TypeScript `.d.ts`, or Python `.pyi` stub for the current release. Agents inspect exact types before writing orchestration scripts.
2. **Single-script compound transactions and local filtering.**
   - One short script uses the typed SDK to query, filter, plan, audit risks, apply by `plan_hash`, and verify. It prints only a compact JSON summary back to the LLM:

     ```python
     from gdpm import GdpmClient
     with GdpmClient(project=".") as client:
         res = client.plan_and_apply(
             mode="update",
             allow_tool_scripts=False,
             allow_requires_editor=False,
         )
         print(res["ok"], res.get("exit_code"))
     ```

3. **Sandboxed Code Mode and container isolation (WASM / WASI and Docker).**
   - In cloud or untrusted execution sandboxes, an agent can load `gdpm.wasm` under WASI Preview 2 or run `gdpm mcp --read-only` inside the non-root read-only container `ghcr.io/<org>/gdpm:slim`. The host mounts only the target project directory, and injects credentials (`GITHUB_TOKEN` or `.gdpmrc`) at the host proxy for allowlisted domains only. Scripts inside the sandbox cannot read host credentials or escape the project directory.

---

## 6. Security boundaries for autonomous agents

| Risk scenario | Mandatory defense |
| --- | --- |
| **Agent blindly enables a malicious `@tool` plugin** | `gdpm_apply` and the CLI enforce `auto_enable: false` by default. Explicit enable requests for a new third-party package containing `@tool` or `EditorPlugin` require human approval or an allowlist policy at the MCP layer |
| **TOCTOU drift between plan and apply** | MCP `gdpm_apply` checks that `plan_hash`, `manifest_hash`, and the lockfile digest match current disk state. On mismatch, it rejects the apply and requires a fresh `gdpm_plan` |
| **Concurrent races between MCP, external CLI, and a running editor** | Every mutating command acquires `.godot_pm/project.lock`. When `.godot_pm/editor.pid` is alive, `gdpm` writes `.godot_pm/reload_signal.json` after swap to trigger safe plugin disable and rescan |
| **Credential leakage into LLM context** | `libgdpm_core` redacts `Authorization`, `Cookie`, token query parameters, and `.gdpmrc` contents across all `--json`, MCP, error-stack, and log outputs |
| **Silent execution of untrusted remote `gdx` tools** | In non-TTY and MCP modes, uncached remote `gdx` tools and `requires_editor: true` are denied with exit code `5`. Only locked local tools or explicit human approval may run |
| **Destructive deletion of local edits or source trees** | Respects `ejected.json` protection and the `DirAccess.is_link()` delete guard (#185). MCP marks `gdpm_store_prune` and `remove` with `destructiveHint: true` |

---

## 7. Repository-level multi-harness agent environment (8 platforms)

The repository provides ready-to-use, deduplicated, least-privilege (`--read-only` by default) configuration across 8 AI agent and dev-container harnesses, driven and audited by 4 zero-dependency scripts in `scripts/`:

| Harness | Repository configuration entry points | Key capabilities |
| --- | --- | --- |
| **Antigravity (`agy`)** | `.agents/skills.json`, `.agents/plugins.json`, `.agents/hooks.json`, `.agents/rules/`, `.agents/plugins/gdpm-dev/` | Auto-discovers `skills/gdpm/`, plugin-bundled MCP, and `PreToolUse` safety hook |
| **Claude Code (`claude`)** | `CLAUDE.md`, `.mcp.json`, `.claude/settings.json`, `.claude/rules/`, `.claude/agents/`, `.claude/commands/` | Path-scoped rules, least-privilege allow/deny lists, read-only review subagents, and slash commands |
| **OpenAI Codex (`codex`)** | `.codex/config.toml`, `.codex/hooks.json`, `.codex/agents/*.toml` | `workspace-write` sandbox (no network), `on-request` approvals, `audit` and `ci` profiles, `PreToolUse` hook, and TOML subagents |
| **Gemini CLI (`gemini`)** | `GEMINI.md`, `.gemini/settings.json`, `.gemini/agents/*.md`, `.gemini/commands/*.toml` | Unified instructions entry, untrusted-by-default MCP, `BeforeTool` safety hook, specialist subagents, and TOML commands |
| **Oh My Pi (`omp`)** | `.omp/config.yml`, `.omp/mcp.json`, `.omp/rules/`, `.omp/agents/`, `.omp/extensions/gdpm-guard.ts` | Worktree task isolation (`task.isolation.enabled: true`), `bash.patterns` deny rules, `tool_call` guard extension, and role-based subagents |
| **Pi (`pi`)** | `.pi/settings.json`, `.pi/mcp.json`, `.pi/APPEND_SYSTEM.md`, `.pi/prompts/*.md`, `.pi/extensions/gdpm-guard.ts` | Project-trust settings, `codemode` tool mode, direct read-only MCP, prompt templates, and `tool_call` guard extension |
| **DeepSeek Harness (`dsh`)** | `.dsh/gdpm.cordis.yml`, `.dsh/gdpm-audit.cordis.yml` | Cordis overlays loadable with `dsh --profile headless --patch .dsh/gdpm.cordis.yml` (audit overlay defaults to `read-only` preset) |
| **Dev Container** | `.devcontainer/devcontainer.json` | Non-root `vscode` user, preinstalled Ninja, libcurl, and zlib, automatic Git hook setup, and static gate checks |

Shared support scripts:

- `scripts/gdpm_mcp_launcher.py`: Unified stdio MCP launcher across the 7 MCP-enabled harnesses (defaults to `--read-only` and resolves `build/gdpm` or `GDPM_BIN`).
- `scripts/agent_guard_hook.py`: Shared `PreToolUse`, `BeforeTool`, and `tool_call` guard (accepts `--harness agy|claude|codex|gemini|pi|omp`; blocks force pushes, direct pushes to `main`, `reset --hard`, `clean -fd`, `branch -D main`, bare `rm -rf addons/`, and inline credentials).
- `scripts/doctor_agents.py`: Environment readiness checker (`--portable --json` emits redacted status for toolchain, 7 agent CLIs, binaries, Git hooks, and all 8 harness configs).
- `scripts/check_agent_environment.py`: Zero-dependency static contract auditor integrated into `scripts/verify_local.py`, `ci.yml`, and `T71–T78`.
