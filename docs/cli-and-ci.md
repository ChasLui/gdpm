# CLI Specification, CI/CD Pipelines, and Editor UX Design

> This document is part of the **`gdpm` and `gdx` (Godot 4.7.2 package management)** architecture specification. Back to [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [简体中文](./zh-CN/cli-and-ci.md).
> Related docs: [Architecture](./architecture.md) · [Manifests and Resolution](./manifests-and-resolution.md) · [JSON Schema Specification](./json-schema.md) · [CAS Storage and Linking](./storage-and-linking.md) · [Multi-Registry Adapters](./registries.md) · [`gdx` Runner](./gdx-runner.md) · [Core Module Contracts](./module-contracts.md) · [AI Agent Specification](./agent-integration.md) · [Security Boundaries and Roadmap](./security-and-roadmap.md)
>
> **Notation**: Items marked **`[Baseline]`** come directly from the core architecture specification. Items marked **`[Approved / RFC-XX]`** are reviewed engineering specifications; see [Security Boundaries and Roadmap section 4](./security-and-roadmap.md#4-rfc-design-decision-registry) for the full decision table.

---

## 1. Bootstrapping New Projects `[Approved / RFC-05 & RFC-07]`

Under the one-core, eleven-runtime architecture, teams can pick the bootstrap and CLI entrypoint that fits their environment without a chicken-and-egg setup step:

| Bootstrap method | Best for | Advantages | Tradeoffs and constraints |
| --- | --- | --- | --- |
| **Method 0: Runtime-free native C++ binary (recommended)** | Fast local terminals, CI Step 1 without Godot installed, monorepos | Single-file `gdpm` and `gdx` run with zero dependencies and no Godot installation required for `gdpm init` or `gdpm ci-install`; setting `GDPM_LIBGODOT_PATH` enables in-process `libgodot` calls | Requires downloading a platform-specific binary (with SHA-256 verification and signature checks) |
| **Method A: One-time bootstrap script or Release ZIP (plugin mode)** | Individual developers, open-source projects, online workstations | Lightweight workflow with no core source committed to the game repository (loads `gdpm.gdextension` first and falls back to pure GDScript) | Fresh clones and uncached CI jobs need a one-time bootstrap download |
| **Method B: Vendored `addons/gdpm/` committed to Git** | Enterprise offline builds and deterministic CI | Works immediately after `git clone` with zero external downloads | Stores the lightweight core inside the game repository; upgrades sync via one commit |
| **Method C: Language package managers (Rust, Node.js, Python, Go, C#)** | Teams and DCC pipelines already using Cargo, npm, pip, Go, or NuGet | Use `cargo install gdpm-cli`, `npx @gdpm/core`, `pip install gdpm`, `go get <org>/gdpm-go`, or `Gdpm.Bindings` NuGet over the same C ABI core | Depends on the team's existing language toolchain |
| **Method D: Docker / OCI container images** | Cloud-native CI (GitHub, GitLab, Kubernetes) and clean build hosts | Run `docker run ghcr.io/<org>/gdpm:slim ci-install` or use the combined `gdpm:godot-4.7.2` CI image | Mount a same-volume CAS cache to keep zero-copy performance |

### 1.1 Recommended Initialization Flows

1. **Method 0 (runtime-free native C++ binary)**: Run `gdpm init` and `gdpm ci-install` directly. No Godot install is required to resolve dependencies or materialize from the CAS. Then run `godot --headless --import` in Step 2 (or enable in-process `libgodot` pre-import).
2. **Methods A and B (Godot plugin or vendored mode)**: Place `addons/gdpm/` in the project root and run `godot --headless --script res://addons/gdpm/cli.gd -- init`. For Method B, uncomment `!addons/gdpm/` in `.gitignore` to commit the core.
3. **Methods C and D (language SDKs or Docker containers)**: Call the language binding directly in Rust, Node.js, Python, Go, or `Godot_mono` C# projects, or pull the official OCI image in CI. All outputs remain 100% byte-for-byte compatible with the native C++ and GDScript cores.

### 1.2 Multi-Entrypoint Invocation Comparison

| Aspect | Runtime-free C++ binary (recommended) | Godot headless (GDExtension or GDScript) | Language SDKs (Rust, Node.js, Python, Go, C#) | Docker / OCI container | WASM (Web / WASI) |
| --- | --- | --- | --- | --- | --- |
| Install command | `gdpm ci-install` | `godot --headless --script res://addons/gdpm/cli.gd -- ci-install` | `gdpm.ci_install()` / `gdpm.CiInstall(ctx)` | `docker run ... gdpm:slim ci-install` | Web Worker / `wasmtime gdpm.wasm` |
| `gdx` command | `gdx --yes scene-migrator@1.3.0 --dry-run` | `godot --headless --script res://addons/gdpm/cli.gd -- dlx scene-migrator@1.3.0 --yes -- --dry-run` | Launches external Godot or `libgodot` through C ABI | `gdpm:godot-4.7.2` runs bundled headless Godot | Data-only resolution and validation (no desktop process) |
| External runtime dependency | **None** (single-file binary) | Godot 4.7.2 only | Language runtime plus C ABI (Go supports zero-CGO `wazero`) | Container runtime (Docker or containerd) | Browser or WASI runtime |
| Recommended use | **CI Step 1 and fast local terminals (default)** | Platforms without native binaries or pure script audits | DCC pipelines, DevOps/K8s (Go), Web, Rust, and C# projects | Standardized cloud CI/CD and isolated MCP servers | Godot Web editor and sandboxed cloud CI |

---

## 2. Full CLI Command Reference

### 2.1 Argument Boundaries and `--` Pass-Through Rules (GH-#114461 Workaround) `[Baseline]`

Godot parses and consumes reserved flags such as `--headless`, `--fullscreen`, `--path`, and `--verbose` (see GitHub Issue #114461). `OS.get_cmdline_args()` cannot guarantee lossless pass-through of tool arguments. `gdpm` therefore enforces a strict separator contract:

1. **First boundary (engine vs. `cli.gd`)**: When invoking `cli.gd`, place every `gdpm` subcommand and option after the first `--`:

   ```bash
   godot --headless --path <project_dir> --script res://addons/gdpm/cli.gd -- <command> [gdpm_flags] [args]
   ```

2. **Single parsing API**: `cli.gd` reads only `OS.get_cmdline_user_args()`. It never parses `OS.get_cmdline_args()` directly.
3. **Second boundary (`gdx`, `exec`, and `dlx`)**:
   - In **raw headless invocations**, use a second `--` to separate `gdpm` flags from target tool arguments.
   - In the **`gdx` thin launcher**, flags before `<tool>[@ver]` belong to `gdx` (such as `--yes` or `--no-cache`). Arguments after `<tool>[@ver]` pass through automatically with `--` inserted underneath (explicit `--` also works):

   ```bash
   # Thin launcher form (recommended: gdx flags precede <tool>, trailing args pass through)
   gdx --yes scene-migrator@1.3.0 --dry-run --verbose

   # Raw headless form (first -- separates Godot and gdpm; second -- separates gdpm and tool)
   godot --headless --script res://addons/gdpm/cli.gd -- exec scene-migrator@1.3.0 --yes -- --dry-run --verbose
   ```

   When building the child command line, the `gdpm` core places forwarded arguments verbatim after `-- <tool_args>` so the tool reads them with `OS.get_cmdline_user_args()`.

### 2.2 Global Options `[Approved / RFC-02]`

Every `gdpm` subcommand accepts these global flags (placed after the first `--` when invoked via `cli.gd`):

| Option | Description |
| --- | --- |
| `--project <dir>` | Set the target Godot project root directory (defaults to the current working directory `res://`) |
| `--godot-bin <path>` | Explicitly set the Godot 4.7.2 executable used by the runtime-free CLI or `gdx` (also reads `GDPM_GODOT_BIN`) |
| `--host-godot-version <ver>` | Override the host Godot version used for compatibility filtering and resolution (default `4.7.2`) |
| `--host-engine-flavor <standard\|mono>` | Override the host engine flavor used for compatibility filtering and resolution (default `standard`) |
| `--store-dir <path>` | Temporarily override `store_dir` from `godot.json` |
| `--offline` | Disable all network requests and materialize only from local CAS and cache |
| `--json` | Write **one structured JSON result object** to `stdout` on exit (progress logs and warnings go to `stderr`), with `remediation` guidance on failure for CI, agents, and `jq` |
| `--fields <csv>` | Filter returned fields when paired with `--json` to avoid bloating AI agent context windows |
| `--limit <n>` | Cap returned entries for `list`, `outdated`, and `search` (default `50`; supports `--cursor` pagination) |
| `--dry-run` | Compute the change plan, risk file list, and `plan_hash` without writing to disk (supported by all mutating commands) |
| `--verbose` | Emit detailed debug logs (HTTP status, CAS hit rate, link primitive selection) |
| `--quiet` | Output only errors and the final summary |
| `--no-color` | Disable ANSI terminal colors (enabled automatically when `NO_COLOR` is set or stdout is not a TTY) |
| `-h`, `--help` | Print command help and exit |
| `-V`, `--version` | Print the `gdpm` core version and active Godot engine version (4.7.2+ required) |

### 2.3 Baseline Core Commands `[Baseline]`

These 10 command groups map directly to the capabilities defined in the core specification:

| Command and aliases | Responsibility | Common options |
| --- | --- | --- |
| `install` (alias `i`) | Read `godot.json` and `godot-lock.json`, take the `.godot_pm/install-state.json` O(1) hot short-circuit or zero-download CAS path when possible, run flat SemVer resolution, verify downloads, ingest in parallel, and materialize into `res://addons/` | `--frozen-lockfile`, `--import-method <auto\|clone\|hardlink\|copy\|virtual_link>`, `--prefer-offline`, `--verify`, `--force` |
| `ci-install` (alias `ci`) | **Strict deterministic CI install**: require `godot-lock.json` to exist and match `godot.json` (never rewrites the lockfile), prefer zero-download CAS materialization, verify archive and per-file SHA-256 hashes, and apply `is_link()` guards plus Staging+Swap; `--production` skips `dev_dependencies` | `--production`, `--verify-store`, `--import-method <mode>`, `--prefer-offline`, `--json` |
| `store status` | Report the project's filesystem volume, matched CAS root path, deduplicated file count, disk usage, and directory permission health | `--json` |
| `store prune` | Reclaim orphaned CAS objects based on project reachability, active-write grace windows, and TTL, and clean expired `gdpm_dlx/` ephemeral tool caches by default (supports Hardlink and APFS/Btrfs Reflink; see [CAS Storage and Linking](./storage-and-linking.md)) | `--dry-run`, `--max-age <days>`, `--force`, `--all-volumes` |
| `store verify` | Run multi-core `WorkerThreadPool` verification using native `FileAccess.get_sha256()` to check CAS integrity, exclusive permissions, and read-only bits; `--fast` runs a millisecond metadata and permission check | `--fast`, `--quarantine` (isolate corrupted objects), `--repair` (re-fetch using the current project lockfile), `--json` |
| `eject <pkg>` | Detach a third-party package from CAS hardlinks or symlinks, materialize an independent writable copy under `res://addons/<pkg>/`, and clear read-only flags for local editing | `--force`, `--keep-lock` |
| `export-prepare` | Pre-export check and dereferencing: scan `virtual_link`, `local` symlinks and directory junctions, `.gdextension` symlinks (avoids macOS `.app` bug #109075), and cross-platform case collisions (avoids #119526), dereferencing to regular or Reflink files as needed | `--check-only`, `--dereference`, `--restore`, `--platform <macos\|windows\|linux>` |
| `pack` | Publisher packaging checker: validate consistency between `godot.json` and `plugin.cfg`, check companion `.uid` and `.import` files (warns by default when missing), audit `executable_paths` and ZIP safety, and emit the release archive with archive and per-file SHA-256 manifests | `--out <dir>`, `--dry-run`, `--strict` (block packaging when `.uid` or `.import` files are missing) |
| `exec` / `dlx` (alias `gdx`) | `npx`-style zero-pollution ephemeral tool runner: resolve across local project, global ephemeral cache with CAS, and remote on-demand fetch, then run the `"bin"` entry in an isolated mode; see [`gdx` Runner](./gdx-runner.md) | `-y`/`--yes` (skip remote prompt in CI), `--no-cache`, `--package <spec>`, `-- <tool_args>` |

### 2.4 Standard Lifecycle Commands `[Approved / RFC-02]`

To match npm and pnpm daily workflows, Phase 1 and Phase 2 provide these standard dependency commands:

| Command and aliases | Responsibility | Example and key options |
| --- | --- | --- |
| `init` | Create `godot.json` in the project root (writing community static index `registries.default` by default), initialize `.godot_pm/.gdignore`, and optionally write recommended `.gitignore` and `.gitattributes` files | `gdpm init [--yes] [--template <game\|addon\|tool>] [--no-default-registry]` |
| `add <spec>` | Write a dependency to `godot.json` (`owner/repo[@range]`, `registry:<name>[@range]`, `asset_store:<name>[@range]`, `local:<path>`, or `assetlib:<id>`; omitting `@range` picks the highest compatible version), re-resolve, update `godot-lock.json`, and materialize while keeping `auto_enable: false` | `gdpm add beehave`; options: `--link`, `--subfolder <path>`, `--exact`, `--registry <name>` |
| `remove <pkg>` (alias `rm`) | Delete the dependency from `godot.json`, uninstall safely with `DirAccess.is_link()`, update `godot-lock.json`, and clean `[editor_plugins]` if the plugin was enabled | `gdpm remove dialogue_manager` |
| `update [pkg...]` (alias `up`) | Re-resolve to the latest compatible versions inside the SemVer ranges declared in `godot.json`, refresh `godot-lock.json`, and rematerialize with conflict pre-checks | `gdpm update [dialogue_manager] [--latest] [--dry-run]` |
| `list` (alias `ls`) | Show installed dependencies, locked versions, registry sources, link modes, and plugin enablement states | `gdpm list [--tree] [--json]` |
| `outdated` | Compare `godot-lock.json` against the latest compatible and major versions in configured registries, annotated with `godot_version` compatibility | `gdpm outdated [--json]` |
| `override <pkg> <ver>` | Add or remove a root `overrides` conflict-resolution entry in `godot.json` (used with agent remediation and CLI override workflows) | `gdpm override shared_math 2.1.0 [--remove]` |
| `search <query>` | Search configured registries (falling back to community default index `ChasLui/gdpm-registry`) by name, tags, and description with filtering and pagination | `--tag <tag>`, `--source <asset_store\|assetlib\|native>`, `--compatible`, `--limit <n>`, `--cursor <n>`, `--json` |
| `mcp` | Start the built-in zero-dependency MCP server (stdio JSON-RPC 2.0 for IDEs and AI agents; see [AI Agent Specification](./agent-integration.md)) | `gdpm mcp [--read-only]` |
| `schema` | Export the embedded canonical JSON Schemas (Draft 2020-12) or generated TypeScript and Python type stubs (see [JSON Schema Specification](./json-schema.md)) | `gdpm schema [--target <name\|all>] --format <jsonschema\|ts\|pyi> [--out <dir>]` |
| `validate` | Validate `godot.json`, `godot-lock.json`, or static registry indexes offline with RFC 6901 JSON Pointer diagnostics | `gdpm validate [files...] [--json]` |

### 2.5 Exit Code Contract `[Approved / RFC-02]`

Every CLI entrypoint script extends `SceneTree` and must call `quit(exit_code)` with an explicit exit code so shells and CI pipelines can classify failures reliably:

| Exit code | Category | Typical trigger |
| :---: | --- | --- |
| `0` | Success (OK) | Command completed normally |
| `1` | General runtime error | Uncategorized internal error or unexpected I/O failure |
| `2` | Argument or manifest error | Unknown subcommand, invalid flag, or `godot.json` / `godot-lock.json` syntax or schema error |
| `3` | Resolution or conflict error | Empty flat SemVer intersection, unresolvable cycle conflict, or incompatible `godot_version` |
| `4` | Network or registry error | HTTPS timeout, GitHub API rate limit (403/429), auth failure (401), or upstream 5xx |
| `5` | Security or integrity block | Archive or file SHA-256 mismatch, ZIP traversal or zip bomb, user declined `gdx` or `executable_paths` prompt, or unsafe CAS permissions |
| `6` | Filesystem or link error | Permission denied, cross-volume hardlink failure with fallback disabled, NTFS 1,024 hardlink limit, or `is_link()` guard abort |
| `7` | Lockfile drift | Missing or out-of-sync `godot-lock.json` during `ci-install` or `--frozen-lockfile` |
| `130` | User interrupt | Received SIGINT or clicked cancel in the editor progress panel |

> **Pass-through rule**: For `gdx`, `gdpm exec`, and `gdpm dlx`, once resolution, download, and security confirmation succeed and the tool process starts, the parent process **passes through** the exact exit code returned by the tool's `SceneTree.quit(code)`.

### 2.6 Standard `--json` Output Envelope `[Approved / RFC-02]`

With the global `--json` flag, all progress logs and unstructured messages go to `stderr`, and `stdout` receives **one valid JSON object** matching the top-level `GdpmResult` contract:

<!-- gdpm:schema=cli-envelope -->

```json
{
  "schema_version": 1,
  "command": "ci-install",
  "gdpm_version": "0.1.0",
  "ok": true,
  "exit_code": 0,
  "duration_ms": 184,
  "data": {
    "installed": 12,
    "skipped_up_to_date": 0,
    "cas_hits": 12,
    "downloaded": 0
  },
  "warnings": [],
  "error": null
}
```

- On failure, `"ok"` is `false`, `"exit_code"` matches the process exit code, `"data"` is `null`, and `"error"` contains `{"code": "ERR_...", "message": "...", "context": {...}}` for reliable parsing by `jq` and CI gates.

---

## 3. Git and Git LFS Collaboration Templates `[Baseline]`

### 3.1 `.gitignore` Template

Core rules:

1. **Commit**: `godot.json`, `godot-lock.json`, `project.godot`, and `.import` / `.uid` companion files belonging to the host project's own assets.
2. **Ignore**: `.godot/`, `.godot_pm/`, local personal credentials `.gdpmrc`, and every third-party subdirectory under `addons/` managed by `gdpm` (regardless of whether it uses Reflink, Hardlink, POSIX symlink, or Windows Directory Junction).
3. **Never commit symlinks or junctions**: Windows checkouts without Developer Mode materialize committed symlinks as plain text files containing path strings, which breaks GDScript parsing and blocks `git rebase`.

```gitignore
# ==============================================================================
# Godot 4.7.2 + gdpm standard .gitignore template
# ==============================================================================

# 1. Local Godot editor cache and export output (keep the project's own .import and .uid files)
.godot/
*.translation
export_presets.cfg

# 2. gdpm local scratch workspace, fallback store, and personal auth config
.godot_pm/
.gdpmrc

# 3. Ignore third-party addons managed by gdpm (hardlinks, symlinks, and Windows junctions)
#    Restore all managed dependencies from godot.json + godot-lock.json via install
addons/*

# 4. Choose whether to track the gdpm core based on your bootstrap method:
#    - Method A (one-time bootstrap / untracked core): leave commented so addons/gdpm/ stays ignored
#    - Method B (vendored core, recommended for enterprise/offline CI): uncomment !addons/gdpm/
# !addons/gdpm/
# 5. Explicitly track internal project plugins not yet extracted into packages:
# !addons/my_internal_plugin/
```

### 3.2 `.gitattributes` Template (LF Normalization and Git LFS Binary Tracking)

Use this `.gitattributes` file in the project root to prevent cross-platform line-ending churn (especially on `.gd`, `.tscn`, `.tres`, and `godot-lock.json`) and keep large art, audio, and native binaries out of Git history:

```gitattributes
# ==============================================================================
# Godot 4.7.2 + gdpm standard .gitattributes template
# ==============================================================================

# Auto-detect text files and normalize to LF
* text=auto eol=lf

# Force LF on Godot scripts, shaders, scenes, resources, and manifests
*.gd          text eol=lf
*.gdshader    text eol=lf
*.gdshaderinc text eol=lf
*.tscn        text eol=lf
*.tres        text eol=lf
*.godot       text eol=lf
*.cfg         text eol=lf
*.json        text eol=lf
*.import      text eol=lf
*.uid         text eol=lf
*.gdextension text eol=lf
*.md          text eol=lf
*.sh          text eol=lf

# Keep CRLF for Windows batch scripts
*.bat         text eol=crlf
*.cmd         text eol=crlf

# Track large binary art, audio, 3D models, and fonts with Git LFS
*.png   filter=lfs diff=lfs merge=lfs -text
*.jpg   filter=lfs diff=lfs merge=lfs -text
*.jpeg  filter=lfs diff=lfs merge=lfs -text
*.webp  filter=lfs diff=lfs merge=lfs -text
*.exr   filter=lfs diff=lfs merge=lfs -text
*.hdr   filter=lfs diff=lfs merge=lfs -text
*.svg   text eol=lf
*.wav   filter=lfs diff=lfs merge=lfs -text
*.ogg   filter=lfs diff=lfs merge=lfs -text
*.mp3   filter=lfs diff=lfs merge=lfs -text
*.glb   filter=lfs diff=lfs merge=lfs -text
*.gltf  filter=lfs diff=lfs merge=lfs -text
*.fbx   filter=lfs diff=lfs merge=lfs -text
*.blend filter=lfs diff=lfs merge=lfs -text
*.ttf   filter=lfs diff=lfs merge=lfs -text
*.otf   filter=lfs diff=lfs merge=lfs -text

# Native dynamic libraries and GDExtension binaries
*.dll   filter=lfs diff=lfs merge=lfs -text
*.so    filter=lfs diff=lfs merge=lfs -text
*.dylib filter=lfs diff=lfs merge=lfs -text
*.wasm  filter=lfs diff=lfs merge=lfs -text
```

---

## 4. Two-Step Headless CI/CD Pipeline Specification `[Baseline]`

### 4.1 Why Never Combine `--headless --editor --script`

In headless CI/CD builds, **never** try to run dependency install, asset import, and tests inside one `godot --headless --editor --script ...` command. Three constraints forbid it:

1. **Missing `.godot/` cache**: A clean CI checkout has no `.godot/global_script_class_cache.cfg` or `.godot/imported/`. Until `addons/` is materialized and `--import` finishes, Godot cannot resolve newly added `class_name` scripts or load imported textures and scenes.
2. **Crash risk from `[editor_plugins]` in uninitialized projects**: Never write `[editor_plugins]` into a fresh project that has no `.godot/` directory, or headless editor startup aborts with a null-pointer crash in `is_cmdline_mode` (see [Architecture](./architecture.md)).
3. **Engine memory leak (Godot Issue #123343)**: Godot 4.7.x leaks memory on exit and risks unexpected shutdown behavior when `--headless --editor --script` are combined.

CI must split **dependency materialization** and **engine pre-import** into two separate steps, and run `export-prepare` before cross-platform exports (especially macOS `.app` bundles).

### 4.2 Standard CI/CD Pipeline Flow

```mermaid
flowchart TD
    S0["Git Checkout (godot.json + godot-lock.json)"] --> S1["Restore CAS Cache (store_dir)"]
    S1 --> S2["Step 1: godot --headless --script res://addons/gdpm/cli.gd -- ci-install"]
    S2 --> C1{"Lockfile & SHA-256 Valid?"}
    C1 -->|"No"| FAIL["Abort Build (Exit 5 or 7)"]
    C1 -->|"Yes"| S3["Step 2: godot --headless --import"]
    S3 --> S4["Step 3a: Run Headless Tests (e.g. gdx test-runner --yes)"]
    S4 --> C2{"Desktop or macOS Export?"}
    C2 -->|"Yes"| S5["Step 3b: gdpm export-prepare --dereference (Check #109075 & #119526)"]
    C2 -->|"No"| S6["Step 3c: godot --headless --export-release"]
    S5 --> S6
    S6 --> DONE["Upload Build Artifacts & Save CAS Cache"]
```

### 4.3 GitHub Actions Reference Template

> Note: This repository's live CI workflow is [`.github/workflows/ci.yml`](../.github/workflows/ci.yml) (SHA-pinned Node 24 actions on `ubuntu-latest` and `macos-latest`). The YAML below is a reference template for game projects using `gdpm`.

```yaml
name: Godot 4.7.2 CI (gdpm)

on:
  push:
    branches: [main]
  pull_request:

env:
  GODOT_VERSION: "4.7.2-stable"
  GDPM_STORE_DIR: "${{ runner.temp }}/gdpm-store"

jobs:
  build-and-test:
    runs-on: ubuntu-latest
    steps:
      - name: Checkout repository
        uses: actions/checkout@v4
        with:
          lfs: true

      - name: Restore gdpm CAS store cache
        uses: actions/cache@v4
        with:
          path: ${{ env.GDPM_STORE_DIR }}
          key: gdpm-cas-${{ runner.os }}-${{ hashFiles('godot-lock.json') }}
          restore-keys: |
            gdpm-cas-${{ runner.os }}-

      - name: Setup Godot 4.7.2 headless binary
        run: |
          # Install Godot 4.7.2-stable Linux x86_64 binary and add it to PATH (verification steps omitted)
          godot --version

      # Step 1: Install strictly from the lockfile and materialize from same-volume CAS (no --editor)
      - name: Step 1 - Deterministic dependency install (gdpm ci-install)
        env:
          GITHUB_TOKEN: ${{ secrets.GITHUB_TOKEN }}
        run: |
          godot --headless --script res://addons/gdpm/cli.gd -- ci-install --store-dir "${GDPM_STORE_DIR}"

      # Step 2: Run headless resource import separately to build .godot/imported and global_script_class_cache.cfg
      - name: Step 2 - Headless resource import
        run: |
          godot --headless --import

      # Step 3a: Run automated tests (example uses gdx with --yes to skip interactive confirmation)
      - name: Step 3a - Run automated tests
        env:
          GITHUB_TOKEN: ${{ secrets.GITHUB_TOKEN }}
        run: |
          godot --headless --script res://addons/gdpm/cli.gd -- dlx gut-runner@9.3.0 --yes -- -gdir=res://tests -gexit

      # Step 3b: Dereference links and audit case collisions before export (avoids #109075 and #119526)
      - name: Step 3b - Prepare export (dereference links & case audit)
        run: |
          godot --headless --script res://addons/gdpm/cli.gd -- export-prepare --dereference

      # Step 3c: Export release artifacts
      - name: Step 3c - Export release build
        run: |
          mkdir -p build/linux
          godot --headless --export-release "Linux/X11" build/linux/game.x86_64
```

> **Windows runner note**: On `windows-latest`, point `godot` to the console build (`Godot_v4.7.2-stable_win64_console.exe`) so CI captures stdout, stderr, and exit codes reliably. Keep `GDPM_STORE_DIR` on the same drive letter as `${{ github.workspace }}` (for example, both on `D:\`) to hit zero-copy NTFS hardlinks instead of falling back to copies.

### 4.4 Docker / OCI Container CI Specification (BuildKit CAS Cache Mounts)

For Kubernetes, GitLab Runner, and Docker BuildKit environments, two multi-architecture (`linux/amd64`, `linux/arm64`) image variants are planned:

- **`ghcr.io/<org>/gdpm:slim`** (based on `debian:bookworm-slim`, non-root `UID 10001`): includes `gdpm`, `gdx`, `libgdpm_core.so`, and `gdpm_c_api.h`, linked against system `libcurl4` and `zlib1g`. Use it for CI Step 1 or as a `--read-only` MCP container.
- **`ghcr.io/<org>/gdpm:godot-4.7.2`** (and `godot-4.7.2-mono`): bundles headless Godot 4.7.2 and `gdpm` (plus optional `libgodot`) so one container runs `ci-install`, `godot --headless --import`, tests, and export in sequence.
- **Same-volume CAS mounts, UID alignment, and secrets**: Persist the CAS using a named volume or BuildKit `--mount=type=cache,target=/cache/gdpm-store`. When bind-mounting a host directory, pass `--user $(id -u):$(id -g)` so the default `UID 10001` does not hit `EACCES` or `ERR_STORE_PERMISSION_UNSAFE`. If `/workspace` and `/cache/gdpm-store` span different mounts or OverlayFS layers, the core detects the boundary and falls back to `copy`. Pass private-registry credentials via runtime environment variables or BuildKit `--mount=type=secret`; never bake tokens into image layers.

---

## 5. `EditorPlugin` Graphical UX Specification `[Approved / RFC-06 & RFC-07]`

Inside the Godot 4.7.2 editor, `gdpm` supports **standard Godot (GDExtension first with pure GDScript fallback)**, **`Godot_mono` (C# `EditorPlugin` with `.csproj` reload coordination)**, and the **Web editor (`gdpm.wasm` plus Web Worker)**. It guards every editor API call with `Engine.is_editor_hint()` and never relies on `Engine.has_singleton("EditorInterface")`.

### 5.1 Panel Layout and Navigation

The main UI mounts in the editor **Bottom Panel** under the `gdpm` tab (next to **Output**, **Debugger**, and **Audio**), because dependency tables, link badges, and live `gdx` logs need horizontal width. A compact status indicator on the right side of the editor top toolbar shows pending updates or lockfile drift and opens the bottom panel when clicked.

The bottom panel has four tabs:

```text
+------------------------------------------------------------------------------------+
| [Dependencies (12)]  [Browse & Add]  [gdx Runner]  [Store & Health]   [Install All]|
+------------------------------------------------------------------------------------+
| Filter: [________________]  Status: Synced (lock v1)   Store: APFS Reflink (Same)  |
+------------------------------------------------------------------------------------+
| Package           | Spec     | Locked | Source   | Link Mode | Plugin  | Actions   |
|-------------------|----------|--------|----------|-----------|---------|-----------|
| dialogue_manager  | ^3.4.0   | 3.4.2  | github   | Reflink   | [Off]   | Up|Ej|Rm  |
| ai_core           | ~1.2.0   | 1.2.4  | registry | Reflink   | [On ]   | Up|Ej|Rm  |
| my_local_kit      | local    | dev    | local    | Symlink   | [On ]   | Open | Rm |
+------------------------------------------------------------------------------------+
| Progress: [===================>      ] 72%  Materializing ai_core (18/25 files) [X]|
+------------------------------------------------------------------------------------+
```

Tab responsibilities:

1. **Dependencies**: Displays alignment between `godot.json` and `godot-lock.json`, each package's declared spec, locked version, source, materialization link mode (`Reflink`, `Hardlink`, `Copy`, `Junction`, or `Symlink`), and read-only status. Provides per-package **Update**, **Eject** (detach hardlinks for local editing), **Remove**, and sequenced **Enable/Disable** toggles.
2. **Browse & Add**: Searches configured GitHub static indexes and the legacy AssetLib by keyword and Godot version, and accepts direct `owner/repo` specs or local paths. Runs SemVer conflict pre-checks and opens the file-tree review dialog before installing.
3. **`gdx` Runner**: Provides a command input (for example, `scene-migrator@1.3.0 --dry-run`), quick-pick project tools, a `--no-cache` checkbox, a live scrolling ANSI log view (backed by non-blocking `OS.execute_with_pipe()` and a dedicated reader `Thread` so the editor main thread stays responsive), and a **Stop** button.
4. **Store & Health**: Displays the same-volume CAS path, cross-project space savings, and probed link primitives (such as Reflink and Hardlink support). Provides one-click **Verify** (SHA-256 check), **Prune** (orphan preview and cleanup), and **Export Prepare** (pre-export link and case audit).

> **Self-protection rule**: When the target package in the editor panel is `gdpm` itself, disable hot upgrade and uninstall buttons and direct the user to the headless CLI or bootstrap script so the running `EditorPlugin` cannot overwrite itself.

### 5.2 Pre-Install File Tree Review Dialog

To enforce default-off auto-enable (`auto_enable: false`) and install visibility from [Security Boundaries and Roadmap section 2.1](./security-and-roadmap.md#21-boundary-1-no-auto-enable-by-default-and-pre-install-file-tree-review), modeled after the Godot 4.7 Asset Store flow, every third-party add or upgrade must show this review dialog before writing into `res://addons/<pkg>/`:

- **Header metadata summary**: Shows package name, version change (such as `3.4.0 -> 3.4.2`), source repository or index URL, passed archive SHA-256 verification badge, and expected link mode (such as `APFS Reflink`).
- **Risk highlight section (automatic static scan)**:
  - Flags and pins entries containing `@tool`, extending `EditorPlugin`, `plugin.cfg`, or `.gdextension` native libraries.
  - When a package declares `executable_paths`, lists each relative path requesting POSIX `+x` permission and requires per-item opt-in.
- **Checkable file tree (synced with `exclude`)**: Lists every file path and size to be added, overwritten, or removed, letting developers uncheck unneeded folders such as `examples/` or `docs/`. **Unchecked entries normalize into glob rules written back to `"exclude"` in `godot.json` and `extraction.exclude` in `godot-lock.json`**, so teammates and `ci-install` reproduce the exact same file tree without hidden UI state.
- **Footer confirmation action**:
  - Checkbox: `[ ] Enable plugin after install and filesystem refresh`. This box is **unchecked by default** (`auto_enable: false`).
  - Confirming runs a four-step safe pipeline: Staging materialization, disabling the old version plus `is_link()` guard, atomic Swap, waiting for `not fs.is_scanning()` then running `EditorInterface.get_resource_filesystem().scan()` and `await fs.filesystem_changed`, and calling `EditorInterface.set_plugin_enabled(pkg, true)` plus saving `project.godot` only if the user checked the box.

### 5.3 `gdx` Execution Confirmation Modal

Running an uncached remote tool (or any tool declaring `"requires_editor": true`) from **gdx Runner** opens a mandatory modal dialog:

- **Core details**: Package name, exact resolved version, source URL, archive SHA-256 digest, forwarded user arguments, and execution mode badge (`Standalone Script`, `Dynamic Resource Pack`, or `Short-Lived Headless Editor`).
- **`requires_editor` high-risk warning banner**: When `"requires_editor": true` is set, displays a prominent orange or red warning at the top: *"This tool requests headless editor mode (`--headless --editor`), which grants `EditorInterface` access to modify project resources and settings. Continue only if you fully trust the source."*
- **Action buttons**: **Cancel** (default focus) and **Trust & Run** (never permanently suppresses prompts for future versions or different sources).

### 5.4 Progress Bar, Log Streaming, and Safe Cancellation

- **Phased progress feedback**: A thin persistent progress bar reports the current stage (`Resolving`, `Downloading (x.x MB / y.y MB)`, `Verifying SHA-256`, `Ingesting CAS (SHA-256)`, `Materializing`, `Scanning EditorFileSystem`) so large downloads and extractions never look frozen.
- **Transactional cancellation**:
  - Clicking **[X] Cancel** during download, verification, or CAS ingest aborts `HTTPRequest` and removes `DirAccess.create_temp("gdpm_", true)` or `.godot_pm/tmp/` scratch directories without altering existing `res://addons/<pkg>/` or `godot-lock.json`.
  - During `EditorFileSystem.scan()`, the cancel button is disabled to avoid half-written `.godot/` caches; the UI prompts the user to wait for scan completion.
  - Clicking **Stop** while a `gdx` child process runs calls `OS.kill(pid)`, joins the pipe-reader `Thread`, closes non-blocking handles, and logs `[gdx] Process terminated by user (exit 130)`.
