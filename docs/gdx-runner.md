# Ephemeral Tool Runner and Scaffolding (`gdx` Runner)

> This document specifies **`gdx`** (aliases `gdpm exec` and `gdpm dlx`), the zero-pollution ephemeral command runner for Godot 4.7.2 comparable to npm `npx` and pnpm `dlx`. It covers the three-tier resolution chain, three isolated execution modes, tool authoring contract, argument pass-through, editor pipe integration, and security confirmation flow. · [简体中文](./zh-CN/gdx-runner.md)
>
> **Navigation**: [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [Architecture](./architecture.md) · [Manifests and Resolution](./manifests-and-resolution.md) · [Storage and Linking](./storage-and-linking.md) · [Multi-Registry Adapters](./registries.md) · [CLI and CI/CD Specification](./cli-and-ci.md) · [Performance Architecture](./performance.md) · [Core Module Contracts](./module-contracts.md) · [AI Agent Specification](./agent-integration.md) · [Security Boundaries and Roadmap](./security-and-roadmap.md)
>
> **Baseline vs. engineering completions**: **Baseline** rules come from the core design (three-tier resolution, three zero-pollution modes, Godot 4.7.2 issue workarounds, and security prompts). **Engineering completions (`[Approved Spec]`)** specify `exec` vs. `dlx` semantics, exit codes, cache TTL eviction, and editor cancellation or timeout handling.

---

## 1. Core Purpose and Command Aliases

Godot teams frequently run one-off development tools, such as:

- Project and module scaffolders
- Batch `.tscn` scene and `.tres` resource migration scripts (for example, `scene-migrator`)
- Unit-test runners like GUT and static checkers
- Localization `.pot` extractors and pre-export check scripts

These tools do not belong in a game project's `godot.json`, and extracting them into `res://addons/` pollutes global `class_name` and `Autoload` namespaces. **`gdx`** runs them on top of the `gdpm` core without leaving files in the host project.

### Command Entrypoints and Alias Semantics

| Command form | Recommended semantics | Notes |
| --- | --- | --- |
| `gdx [gdx-opts] <tool>[@ver] [--] <tool-args>` | Shortest standalone terminal entrypoint (`gdx` flags come before `<tool>`; arguments after `<tool>` pass through with `--` inserted underneath; explicit `--` also works) | Core command form from the baseline design |
| `gdpm exec <tool> -- <tool-args>` | **Local-first execution** (checks `bin` entries installed in `res://addons/` first, pinned to the project's locked version) | Baseline alias; strictly local-first, prompting or falling back remotely only when flagged |
| `gdpm dlx <tool>[@ver] [opts] -- <tool-args>` | **Ephemeral fetch and run** (skips local dependencies and uses the global ephemeral cache or remote fetch, matching `pnpm dlx`) | Baseline alias; useful for scaffolding (no `godot.json` yet) or testing a newer version |

> Equivalent headless invocation (runs in any environment or CI without a shell shim):
>
> ```bash
> godot --headless --script res://addons/gdpm/cli.gd -- exec <tool> -- <tool-args>
> godot --headless --script res://addons/gdpm/cli.gd -- dlx <tool>@<ver> -- <tool-args>
> ```

---

## 2. Three-Tier Resolution Chain, Cache, and CAS Reuse

When you run `gdx scene-migrator@1.3.0 --dry-run` in a project or any directory (or launch it from the editor panel), `gdx` locates the tool package and its `"bin"` entrypoint in `godot.json` using a strict **three-tier resolution chain**:

### 2.1 Tier 1: Local First

1. Check whether the current directory (or `--path` target) is a Godot project containing `project.godot`.
2. Unless local resolution is skipped (for example, `dlx` mode or an explicit `@version` that differs from the local install), scan `"bin"` maps in `res://addons/*/godot.json`.
3. On a hit, run the project's locked script version directly so teammates and CI match `godot-lock.json`.

### 2.2 Tier 2: Global Ephemeral Cache and CAS Reuse

1. On a local miss, check the platform-specific ephemeral tool cache via Godot's native `OS.get_cache_dir()`:
   - **Linux**: `~/.cache/godot/gdpm_dlx/`
   - **macOS**: `~/Library/Caches/godot/gdpm_dlx/`
   - **Windows**: `%LOCALAPPDATA%/godot/gdpm_dlx/`
2. **Editor isolation**: Write an empty `.gdignore` file when initializing `gdpm_dlx/` so editors and mounted paths never scan the cache.
3. **Same-volume CAS reuse, verification, and single-process hot routing**: Reuse the same-volume global CAS (see [Storage and Linking](./storage-and-linking.md)) via Reflink or Hardlink to assemble `<cache>/<pkg>@<ver>_<sha256_short>/` with zero copy. While within TTL (default 7 days) and after archive and per-file SHA-256 verification succeed, write a lightweight routing row to `gdpm_dlx/fast_index.tsv` containing `tool_root` and `deps_dir`. On subsequent `gdx` launcher calls with no local `addons/` collision (preserving Tier 1 priority), existing target files, valid TTL, and `requires_editor == false`, the launcher exports `GDPM_TOOL_ROOT` and `GDPM_TOOL_DEPS_DIR` and launches the target tool directly without spawning `cli.gd`, removing double Godot cold-start overhead (see [Performance Architecture](./performance.md) section 2.7).

### 2.3 Tier 3: Remote On-Demand Fetch and `--no-cache`

1. If local and cache tiers miss (or `--no-cache` is passed), fetch the archive via `RegistryAdapter` from a GitHub static index or direct GitHub repo (see [Multi-Registry Adapters](./registries.md)), then verify archive SHA-256 and ZIP path traversal guards.
2. **First-time remote fetch requires explicit security confirmation** (see section 6; CI passes `--yes`).
3. **`--no-cache` one-shot isolation directory**:
   - **Desktop (macOS, Linux, Windows)**: Call Godot 4.7.2 `DirAccess.create_temp("gdx_", true)` (passing `keep = true` prevents premature deletion on refcount drop; `gdx` exit hooks remove the directory). This relies on **GH-121315** fixed in Godot 4.7.2.
   - **Non-desktop fallback (such as Android editor)**: Because `DirAccess.create_temp()` is implemented only on desktop OSes, fall back to `user://.gdpm_tmp/gdx_<nonce>/`.
   - **Automatic cleanup**: After the child process exits (success, error, or cancellation), delete the scratch directory using the `DirAccess.is_link()` guard.

### 2.4 Resolution and Execution Dispatch Flow

```mermaid
flowchart TD
    Invoke["Run gdx {tool}[@ver] [opts] -- {tool-args}"] --> Parse["Parse tool name, version range, and flags (--yes / --no-cache)"]
    Parse --> Tier1{"Tier 1: Local res://addons/*/godot.json has matching bin?"}

    Tier1 -->|"Yes (version matches)"| LoadManifest["Read tool godot.json (bin / requires_editor / pack)"]
    Tier1 -->|"No"| NoCacheFlag{"--no-cache specified?"}

    NoCacheFlag -->|"No"| Tier2{"Tier 2: OS.get_cache_dir()/godot/gdpm_dlx hit and valid?"}
    Tier2 -->|"Yes"| ReuseCAS["Reuse cache / same-volume CAS Reflink or Hardlink assembly"]
    ReuseCAS --> LoadManifest

    Tier2 -->|"No"| Tier3["Tier 3: RegistryAdapter fetches metadata and archive"]
    NoCacheFlag -->|"Yes"| Tier3

    Tier3 --> Confirm{"Security prompt (interactive or --yes)?"}
    Confirm -->|"Declined or non-TTY without --yes"| Abort["Abort and return exit code 5 (security block)"]
    Confirm -->|"Approved"| Download["Download ZIP -> Verify SHA-256 -> Safe extract"]

    Download --> DestCheck{"--no-cache?"}
    DestCheck -->|"No"| ToCache["Ingest into CAS and assemble in gdpm_dlx/ (with .gdignore)"]
    DestCheck -->|"Yes (desktop)"| ToTempDesktop["Extract to DirAccess.create_temp(gdx_, true) (GH-121315 fix)"]
    DestCheck -->|"Yes (non-desktop)"| ToTempFallback["Fallback extract to user://.gdpm_tmp/gdx_{nonce}/"]

    ToCache --> LoadManifest
    ToTempDesktop --> LoadManifest
    ToTempFallback --> LoadManifest

    LoadManifest --> ModeDispatch{"Select isolated execution mode from godot.json"}
    ModeDispatch -->|"requires_editor: true"| Mode3["Mode 3: Short-lived headless editor (--headless --editor --script)"]
    ModeDispatch -->|"Bundled .pck / .zip pack"| Mode2["Mode 2: Dynamic resource pack (load_resource_pack(..., false))"]
    ModeDispatch -->|"Default script tool"| Mode1["Mode 1: Out-of-project standalone script (--headless --script {abs_entry.gd})"]

    Mode1 --> RunProc["Forward -- {tool-args} to Godot child process and stream output"]
    Mode2 --> RunProc
    Mode3 --> RunProc

    RunProc --> ExitCleanup{"--no-cache temp dir?"}
    ExitCleanup -->|"Yes"| CleanTemp["Clean temp dir with is_link() guard"]
    ExitCleanup -->|"No"| ReturnCode["Pass through tool exit code quit(code)"]
    CleanTemp --> ReturnCode
```

---

## 3. Three Zero-Pollution Isolated Execution Modes

Godot has no multi-path module sandbox like Node.js `NODE_PATH`. Extracting an ephemeral tool into `res://addons/` pollutes the project tree, creates `class_name` collisions in `.godot/global_script_class_cache.cfg`, and triggers extra editor scans.

`gdx` defines three progressive isolation modes using native Godot 4.7.2 CLI and API primitives:

| Execution mode | Underlying Godot CLI / API mechanism | Best for | Key constraints and workarounds |
| --- | --- | --- | --- |
| **Mode 1: Out-of-project standalone script (default)** | `godot --headless --path <project_dir> --script <abs_path/entry.gd> -- <args>` | Scaffolders, linters, batch `.tscn` text and data transforms, test orchestration | Uses `-s` / `--script` support for absolute paths outside `res://`; entry must extend `SceneTree`, dynamically `load()` sibling modules relative to itself (**avoids #80319**), and exit with explicit `quit(code)` |
| **Mode 2: Dynamic resource pack mount** | Entry calls `ProjectSettings.load_resource_pack(pck_or_zip, false)` early in `_init()` | Tools carrying pre-exported scenes, UI, shaders, or binary assets | Always pass `replace_files = false` so host files cannot be overwritten; **avoids #96298** directory enumeration limits by walking the host project via physical paths or `FileAccess` |
| **Mode 3: Short-lived headless editor** | `godot --headless --editor --path <project_dir> --script <abs_path/entry.gd> -- <args>` | Tools requiring `EditorInterface` (asset re-import, `.pot` generation, editor config checks) | Enabled **only** when `"requires_editor": true` is declared and approved by the user; exit immediately via `quit(code)` to limit exit-phase leak exposure (**#123343**) |

### 3.1 Mode 1 Constraints: External Script Class Loading (Issue #80319)

Godot 4.7.2 `--script` (`-s`) loads absolute script paths outside the host project's `res://` (and Unix hosts also support `#!/usr/bin/env -S godot -s`). However, headless execution of out-of-project scripts can fail to resolve `class_name` identifiers not yet registered in the host's `.godot/global_script_class_cache.cfg`, or implicit relative paths (**Godot Issue #80319**).

Mode 1 therefore requires:

1. Entry scripts **must extend `SceneTree`** (not `MainLoop`, which lacks an exit code API).
2. Internal helper modules must not rely on global `class_name` discovery. Load them dynamically inside `_init()` or `_initialize()` relative to the entry script directory:
   - Base path: `var tool_root := (get_script() as Script).resource_path.get_base_dir()`
   - Dynamic load: `var helper := load(tool_root.path_join("lib/helper.gd"))`
3. **Isolated transitive tool dependencies**: When a tool declares `dependencies` in its own `godot.json` (such as `scene_ast_utils`), `gdx` never installs them into the host project's `res://addons/`. It materializes them under `<tool_cache>/vendor/<dep>/` and injects `GDPM_TOOL_ROOT` and `GDPM_TOOL_DEPS_DIR` into the child environment so the tool can dynamically `load()` from `OS.get_environment("GDPM_TOOL_DEPS_DIR").path_join("scene_ast_utils/...")`. (For Phase 2 simplicity, self-contained packages or Mode 2 `.pck` bundles remain preferred.)
4. Entry scripts **must call `quit(exit_code)`** so headless runs terminate promptly and return accurate status codes to shells and CI.

### 3.2 Mode 2 Constraints: Safe Mounting and Directory Enumeration (Issue #96298)

When an ephemeral tool ships a prebuilt `.pck` or `.zip` resource pack, its bootstrap script must call this early in `_init()`:

- `ProjectSettings.load_resource_pack(pack_abs_path, false)`
- Keeping `replace_files = false` guarantees the tool cannot overwrite host `res://` files. Place internal tool assets under a namespaced virtual prefix such as `res://__gdx_tools/<pkg>/...`.
- Because **Godot Issue #96298** limits virtual directory enumeration after mounting a pack dynamically, walk host project scenes or scripts via `ProjectSettings.globalize_path("res://")`, `DirAccess.open(abs_host_root)`, and `FileAccess` on physical paths instead of mixing virtual mounts.

### 3.3 Mode 3 Constraints: Short Lifetimes and Memory Leak Mitigation (Issue #123343)

**Godot Issue #123343** documents exit-phase memory leaks when combining `--headless --editor --script`. Therefore:

- `gdx` **never** passes `--editor` by default. It enables Mode 3 only when `godot.json` sets `"requires_editor": true`.
- Mode 3 must not run long-lived daemons or watch loops. Complete the batch operation, release editor references, and call `quit(code)` immediately.

---

## 4. Tool Package Authoring Contract

### 4.1 Tool `godot.json` Manifest Fields

Standalone CLI tools and plugins exporting commands for `gdx` declare these fields in their root `godot.json`:

<!-- gdpm:schema=godot -->

```json
{
  "name": "godot-scene-migrator",
  "version": "1.3.0",
  "godot_version": ">=4.7.0 <5.0.0",
  "bin": {
    "scene-migrator": "bin/migrator_cli.gd"
  },
  "requires_editor": false,
  "executable_paths": [
    "bin/linux/helper_tool"
  ]
}
```

| Field | Type | Required | Description |
| --- | --- | :---: | --- |
| `bin` | `Object<string, string>` | Yes (tool packages) | Maps command names to package-relative `.gd` entrypoint paths; `..` segments and absolute paths are forbidden. |
| `requires_editor` | `boolean` | No (default `false`) | Enables Mode 3 (`--headless --editor`) when `EditorInterface` is needed; forces a high-risk banner in the security prompt. |
| `executable_paths` | `string[]` | No (default `[]`) | Platform-native helper binaries (such as Linux or macOS helpers) that receive POSIX `+x` after explicit user consent (arbitrary `postinstall` scripts are forbidden). |
| `resource_pack` | `string` | No (`[Approved Spec]`) | Optional `.pck` or `.zip` path validated by `gdx` before launching Mode 2. |

### 4.2 Entry Script Template (Illustrative Contract)

Every script exposed through `"bin"` should follow this structure (loaded by headless Godot at runtime):

```gdscript
extends SceneTree

# 1. Extend SceneTree (not MainLoop) to support quit(exit_code)
func _initialize() -> void:
    # 2. Dynamically load sibling modules from the entry script's physical directory (avoids Issue #80319)
    var tool_dir: String = (get_script() as Script).resource_path.get_base_dir()
    var core_script: Script = load(tool_dir.path_join("lib/migrator_core.gd"))
    if core_script == null:
        printerr("[scene-migrator] Failed to load internal module.")
        quit(1)
        return

    # 3. Read only user arguments after `--` (avoids Issue #114461)
    var args: PackedStringArray = OS.get_cmdline_user_args()
    var dry_run: bool = "--dry-run" in args

    # 4. Write machine output to stdout (print) and logs/errors to stderr (printerr)
    var code: int = _run(core_script, dry_run)
    quit(code)
```

### 4.3 Exit Codes and Standard Stream Discipline (`[Approved Spec]`)

| Dimension | Standard |
| --- | --- |
| **Exit codes (pre-launch vs. pass-through)** | Separate the two phases strictly. (1) **Pre-launch runner errors** follow [CLI and CI/CD Specification](./cli-and-ci.md) section 2.5 (`0`–`7` / `130`): `2` argument or manifest error (including missing local command), `4` network or registry failure, `5` security or integrity block (declined prompt, non-TTY without `--yes`, SHA-256 mismatch, traversal block), `6` filesystem or link error, `130` user cancellation (Ctrl+C or editor stop). (2) **Child tool pass-through**: after launching the tool, pass through `SceneTree.quit(code)` verbatim (recommended tool convention: `0` success, `1` runtime error, `2` invalid tool arguments). |
| **`stdout` / `stderr` separation** | Send machine-readable output (JSON reports, generated paths) to `stdout` via `print()`. Send progress, warnings, and errors to `stderr` via `printerr()` so CI pipelines can redirect and parse safely. |
| **Non-interactive headless rule** | When running non-interactively (such as CI passing `--yes`), tools must never block waiting for `stdin`. |

---

## 5. CLI Argument Pass-Through and Live Editor Pipes

### 5.1 Argument Isolation Pass-Through (`--` Separator and Issue #114461)

Godot consumes built-in reserved CLI flags (`--headless`, `--fullscreen`, `--verbose`, `--path`, `--quit`). **Godot Issue #114461** shows that `OS.get_cmdline_args()` swallows those flags so same-named tool arguments never reach the script.

`gdx` enforces a **two-stage isolation protocol**:

1. **Caller and thin launcher syntax**:
   - In the `gdx` thin launcher, flags **before `<tool>[@ver]`** belong to `gdx` (such as `--yes` or `--no-cache`). Arguments **after `<tool>[@ver]`** pass through to the tool, and the launcher and core insert `--` automatically (explicit `--` also works):

     ```bash
     # Standard thin launcher syntax (recommended)
     gdx --yes scene-migrator@1.3.0 --dry-run
     # Explicit -- syntax (equivalent)
     gdx --yes scene-migrator@1.3.0 -- --dry-run
     ```

   - Resulting underlying headless command:

     ```bash
     godot --headless --path /path/to/project --script /path/to/cache/bin/migrator_cli.gd -- --dry-run
     ```

2. **Tool consumption**: Entry scripts **always read `OS.get_cmdline_user_args()`** to receive the full argument list after `--`, including flags like `--verbose` and `--path`.

### 5.2 `EditorPlugin` Integration and Non-Blocking Live Pipes

When running a `gdx` tool from the editor's `gdpm` panel, follow these cross-platform IPC rules so long tasks never freeze the UI thread:

1. **Locate the engine executable (priority by runtime mode)**:
   - **Inside the Godot editor or headless engine**: Call `OS.get_executable_path()` so the child process matches the running Godot 4.7.2 binary 100%.
   - **From the runtime-free C++ binary or language SDK**: Resolve in strict order: `--godot-bin <path>`, `GDPM_GODOT_BIN`, `GDPM_LIBGODOT_PATH` (Mode 1 single in-process host only), and `godot` / `godot4` on `PATH`. If none resolve, fail fast with exit code `6` (`ERR_FS_IO_FAILED`) and tell the user to install Godot 4.7.2 or pass `--godot-bin`.
2. **Prefer Windows `*_console.exe` automatically**:
   - On Windows, GUI-subsystem binaries (such as `Godot_v4.7.2-stable_win64.exe`) do not attach or return stdout and stderr pipes cleanly.
   - Check the same directory for a matching `*_console.exe` (mapping `Godot_v4.7.2-stable_win64.exe` to `Godot_v4.7.2-stable_win64_console.exe`). Use it when present; otherwise log a clear warning and fall back.
3. **Non-blocking pipes and dedicated reader thread**:
   - Launch the child process using Godot 4.4+ non-blocking `OS.execute_with_pipe(exec_path, args, false)` to obtain `stdio` / `stderr` `FileAccess` handles and `pid`.
   - Poll `stdio` and `stderr` on a dedicated worker `Thread`, pushing lines to the bottom `gdpm` console via `call_deferred()`.
4. **Cancellation and cleanup (`[Approved Spec]`)**:
   - Clicking **Stop** calls `OS.kill(pid)`, joins the worker thread with `thread.wait_to_finish()`, and deletes any `--no-cache` scratch directory.
   - `EditorPlugin._exit_tree()` terminates any running child process and joins its thread to avoid orphaned processes or leaked threads when closing the editor.

### 5.3 In-Editor `gdx` Streaming and Cancellation Sequence

```mermaid
sequenceDiagram
    participant User as Developer (Godot Editor)
    participant Panel as gdpm EditorPlugin Panel
    participant Runner as gdx Dispatch Core
    participant Thread as Log Reader Thread
    participant Child as Headless Godot Child (*_console.exe on Windows)

    User->>Panel: Enter tool command and approve execution modal
    Panel->>Runner: resolve_and_prepare(tool, args)
    Runner->>Runner: 3-tier resolution (Local -> gdpm_dlx/CAS -> Remote)
    Runner->>Runner: Resolve OS.get_executable_path() (*_console.exe on Windows)
    Runner->>Child: OS.execute_with_pipe(exec, [--headless, --path, proj, --script, abs_entry, --, args], false)
    Runner->>Thread: Start worker Thread reading stdio and stderr pipes

    loop Live streaming logs (non-blocking editor UI)
        Child-->>Thread: Write stdout / stderr bytes
        Thread-->>Panel: call_deferred() appends lines to bottom console
    end

    alt Normal completion
        Child-->>Runner: quit(exit_code)
        Runner->>Thread: wait_to_finish() drains remaining buffers
        Runner-->>Panel: Show completion status and exit code (clean --no-cache dir)
    else User clicks Stop
        User->>Panel: Click cancel
        Panel->>Runner: cancel_current_run()
        Runner->>Child: OS.kill(pid)
        Runner->>Thread: wait_to_finish()
        Runner-->>Panel: Clean temp dir and show canceled (exit 130)
    end
```

---

## 6. Remote Execution Security Confirmation Flow

Scripts executed via `gdx` run with the current OS user's `DirAccess` and `FileAccess` permissions. Tools declaring `"requires_editor": true` also receive full `EditorInterface` access to edit project settings, scenes, and plugin state.

`gdx` enforces an `npx`-aligned confirmation gate:

1. **When it triggers**: Pause and demand explicit consent whenever Tier 3 fetches an uncached remote tool for the first time, or when the version or archive checksum differs from any locally approved record. Never download and run silently.
2. **Required details in the terminal or modal**:
   - **Source**: Package name, exact resolved SemVer version, registry source (GitHub repository or static index), and download URL.
   - **Integrity**: Archive SHA-256 digest and whether `executable_paths` requests POSIX executable permissions.
   - **Execution mode and risk notice**: Target host project path and isolation mode. If `"requires_editor": true`, display a prominent warning: *"This tool requests headless editor mode (`EditorInterface` access) and can read or write project settings and scenes."*
3. **CI and non-interactive rule**:
   - Automated pipelines must pass `--yes` (or `-y`), such as `gdx --yes scene-migrator@1.3.0 --check`.
   - In non-TTY environments without `--yes`, `gdx` **must never hang waiting for input**. It prints a clear error and exits immediately with code `5` (matching [CLI and CI/CD Specification](./cli-and-ci.md) section 2.5).

---

## 7. Related Documentation and Approved Decisions

- **CAS shared storage and `is_link()` deletion guard**: [Storage and Linking](./storage-and-linking.md).
- **Remote metadata fetching and multi-registry adapters**: [Multi-Registry Adapters](./registries.md).
- **Full CLI syntax, shell shims, and editor panel UX**: [CLI and CI/CD Specification](./cli-and-ci.md).
- **Threat model and four security boundaries**: [Security Boundaries and Roadmap](./security-and-roadmap.md).

### Approved Design Decisions Summary

| ID | Topic | Final decision |
| --- | --- | --- |
| **GX-1** | `exec` vs. `dlx` and thin launcher syntax | `gdpm exec` is strictly local-first; `gdpm dlx` uses the global ephemeral cache and remote fetch; `gdx` flags precede `<tool>` and trailing arguments pass through (explicit `--` also supported) |
| **GX-2** | Global cache `gdpm_dlx/` and dependency isolation | Default 7-day TTL cleaned alongside `store prune`; tool transitive dependencies materialize in `vendor/<dep>/` and are exposed via `GDPM_TOOL_DEPS_DIR` |
| **GX-3** | Mode 2 `.pck` / `.zip` declaration field | Optional `"resource_pack"` field in `godot.json` enables pre-launch pack integrity checks |
| **GX-4** | Exit codes and timeout/cancel semantics | Pre-launch errors follow [CLI and CI/CD Specification](./cli-and-ci.md) section 2.5 (`0`–`7` / `130`, security block returns `5`); post-launch exit code passes through `SceneTree.quit(code)`; editor supports `OS.kill(pid)` and `_exit_tree()` cleanup |
