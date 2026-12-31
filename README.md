# gdpm & gdx: Multi-Entrypoint Native Package Manager and Ephemeral Tool Runner for Godot 4.7.2

> **English** · [简体中文](./README.zh-CN.md)

[![CI](https://github.com/ChasLui/gdpm/actions/workflows/ci.yml/badge.svg)](https://github.com/ChasLui/gdpm/actions/workflows/ci.yml)
[![Security](https://github.com/ChasLui/gdpm/actions/workflows/security.yml/badge.svg)](https://github.com/ChasLui/gdpm/actions/workflows/security.yml)
[![Docs](https://img.shields.io/badge/Docs-GitHub_Pages-478cbf.svg)](https://chaslui.github.io/gdpm/)
[![Playground](https://img.shields.io/badge/Playground-WASM_Live-0d7358.svg)](https://chaslui.github.io/gdpm/playground/)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](./LICENSE)

> [!NOTE]
> **Current status: One-core, eleven-entrypoint implementation is landed and verified by automated tests.**
>
> - Documentation and portal: technical specifications (`docs/`), Documentation Hub and ADRs (`docs/README.md`, `docs/adr/`), SSOT reference matrix (`docs/reference-matrix.md`), `llms.txt`, and the zero-dependency GitHub Pages bilingual portal with the browser WASM/OPFS Playground (`scripts/build_pages_site.py`, `scripts/pages/`, `web/`, `.github/workflows/pages.yml`).
> - Core and bindings: 7 Draft 2020-12 JSON Schemas (`schemas/v1/`), C++20 core (`core_cpp/`: zero vendored third-party dependencies, linking only system `zlib`, `libcurl`, and `dl`), pure GDScript fallback plugin (`addons/gdpm/`), 5 language bindings (`bindings/`: Python, Node.js, C# .NET, Rust, Go), and Docker OCI definitions (`docker/`).
> - Agent and tests: `skills/gdpm/`, 8 agent harness configs (7/8 enable `--read-only` MCP by default; `.devcontainer` omits MCP), and end-to-end plus hardening regression suites (`tests/`, `T1–T93`).
>
> **Install local Git hooks and repository defaults:**
>
> ```bash
> python3 scripts/install_git_hooks.py
> ```
>
> **Run the full local build and verification gate (static, docs, agent, Pages, and Git/GitHub checks, plus 93 Release tests and 93 ASan/UBSan tests):**
>
> ```bash
> python3 scripts/verify_local.py
> ```
>
> **Check multi-agent development environment readiness (supports `--portable --json`):**
>
> ```bash
> python3 scripts/doctor_agents.py --portable --json
> ```

`gdpm` (Godot Package Manager) and `gdx` (Godot Execute, aliased as `gdpm exec` and `gdpm dlx`) bring npm, pnpm, and npx-style package management and ephemeral tool execution to **Godot 4.7.2**. The repository uses a **one-core, eleven-entrypoint** design: a C++20 core (`libgdpm_core` plus C ABI `gdpm_c_api.h`, with zero vendored third-party dependencies, linking only system `zlib`, `libcurl`, and `dl`) and a pure GDScript fallback plugin serve native CLI, Rust, Node.js, Python, Go, C# `Godot_mono`, GDExtension, `libgodot` host probing, WASM, Docker OCI, and pure GDScript entrypoints.

---

## Core Capabilities

1. **Multi-entrypoint core with zero duplicated logic**
   - **Runtime-free native C++ binaries (`gdpm` and `gdx` CLI)**: Run dependency resolution and CAS materialization in milliseconds in terminals and CI Step 1 without Godot installed. Call OS syscalls directly (`clonefile()`, `FICLONE`, `CreateHardLinkW`, and NTFS junctions).
   - **Godot C++ GDExtension and `libgodot` embedded host**: Load into the standard Godot 4.7.2 editor through `godot-cpp`. Optionally probe and load **`libgodot`** dynamically in host processes to run pre-imports and `gdx` in-process without cold-starting a separate Godot subprocess.
   - **C# (`Godot_mono` / .NET)**: Ship a C# `EditorPlugin` and `Gdpm.Bindings` (preferring GDExtension and falling back to C ABI P/Invoke in standalone processes), with native `engine_flavor: "mono"` filtering and `.csproj` integration.
   - **Multi-language SDK bindings (Rust, Node.js, Python, Go)**: Wrap the same C ABI (`gdpm_c_api.h`) or native CLI with a **Rust crate (`bindings/rust/` manual C ABI wrapper)**, a **Node.js ESM package (`bindings/nodejs/` CLI bridge)**, a **Python package (`bindings/python/` `ctypes` wrapper)**, and a **Go module (`bindings/go/` dual `cgo` and `!cgo` stub modes)**.
   - **WebAssembly (WASM) and Docker OCI containers**: Compile the same core to `gdpm.wasm` for the browser OPFS Playground. Provide non-root multi-stage Docker definitions (`docker/slim.Dockerfile` on `debian:bookworm-slim` and `docker/godot-ci.Dockerfile` with headless Godot 4.7.2).
   - **Pure GDScript fallback**: Keep a full pure GDScript implementation for platforms without prebuilt native binaries (such as the Android editor or script-only audits), matching the wire protocol byte for byte.
2. **Declarative manifests, JSON Schema validation, and flat single-version SemVer**
   - Maintain `godot.json` at the project root (analogous to `package.json`, supporting `$schema`, `dependencies`, `dev_dependencies`, `exclude`, `engine_flavor`, and `runtime` alongside `plugin.cfg`) and a deterministic `godot-lock.json` (`lockfile_version: 1`, storing exact versions, archive SHA-256 digests, and per-file SHA-256 indexes). Ship 7 authoritative **JSON Schemas (Draft 2020-12)** for IDE completion, offline `gdpm validate`, and Agent `gdpm schema` type generation (see [JSON Schema specification](./docs/json-schema.md)).
   - Because Godot shares a single global `class_name` cache (`.godot/global_script_class_cache.cfg`) and `Autoload` namespace, `gdpm` resolves all transitive dependencies to one flat version under `res://addons/<pkg>/`. It validates source consistency and engine flavor, stops with a conflict chain on mismatch, and lets the root project resolve conflicts explicitly through `overrides`.
3. **Unified multi-registry adapters (`RegistryAdapter`)**
   - **GitHub static JSON index** (recommended default): Fetch multi-version metadata, SHA-256 digests, and transitive dependencies in a single HTTPS GET. Suitable for team private feeds and community indexes.
   - **Direct GitHub repository** (zero-config): Reference `owner/repo` Releases and Tags directly and read `godot.json` metadata.
   - **Legacy official Asset Library** (compatibility): Query `https://godotengine.org/asset-library/api` for older 4.x plugins not yet migrated.
   - **New official Asset Store** (experimental): Target `https://store.godotengine.org/api/v1`. Because it remains in Beta without a public JSON API spec or inter-package dependency metadata, `gdpm` bridges it through the GitHub static index until the API stabilizes.
4. **pnpm-style file-level CAS and hybrid linker**
   - Deduplicate files globally by **SHA-256** content hash (streaming SHA-256 in C++ or `HashingContext.HASH_SHA256` in GDScript), shard stores per disk volume, and guard updates with per-project reference shards, cross-process locks, and atomic swaps.
   - Short-circuit hot installs in O(1) via `install-state.json`, skip downloads on full CAS hits, and call OS syscalls directly (`clonefile`, `FICLONE`, `CreateHardLinkW`). Test `T20` enforces `BM-01 <= 50 ms` and `BM-02 <= 80 ms` (see [Performance Engineering](./docs/performance.md)).
   - Materialize managed dependencies as real per-project directory trees under `res://addons/<pkg>/` so `.import` and `.uid` sidecar files stay isolated. When `import_method` is `auto` (also supports `clone`, `hardlink`, `copy`, and `virtual_link`), fall back in order: **CoW Reflink, File Hardlink, Copy**. Local development links (`link: true`) use **NTFS directory junctions (`mklink /J`)** on Windows without requiring administrator privileges or Developer Mode, and POSIX symlinks on macOS and Linux.
5. **Zero-pollution ephemeral runner (`gdx`)**
   - Analogous to `npx`, `gdx` resolves tools across three tiers: local project first, global temporary cache with CAS reuse second, and remote fetch on demand third.
   - Support **standalone out-of-project script mode** (default), **dynamic pack mount mode** (`load_resource_pack(..., false)`), **short-lived headless editor mode** (only when `"requires_editor": true`), and optional **in-process `libgodot` hosting** without modifying `godot.json` or `res://addons/`.
6. **Defense-in-depth security**
   - Default to `auto_enable: false` and display file manifests before enabling addons to prevent unreviewed `@tool` or `EditorPlugin` execution. Require interactive confirmation for first-time remote `gdx` runs (CI passes `--yes` explicitly) and highlight `requires_editor` risk.
   - Verify archive and per-file SHA-256 digests, block ZIP path traversal, Zip Bombs, and case collisions, strip `Authorization` headers on cross-origin redirects, run `DirAccess.is_link()` reparse-point guards before every delete, and forbid arbitrary `postinstall` scripts (only allowlisted `executable_paths` may gain execute permissions).
7. **Native AI Agent support (CLI, MCP, Skill, and Code Mode)**
   - **Agent-First CLI**: Zero hangs in non-TTY shells, single-object `--json` envelopes, `--fields` and `--limit` context trimming, `--dry-run` across mutating commands, and structured `remediation` entries.
   - **Built-in MCP Server (`gdpm mcp`)**: Serve stdio JSON-RPC 2.0 MCP directly from the native C++20 binary with 10 tools (5 exposed under `--read-only`), 5 resources, 4 prompts, and two-phase `plan_hash` commits.
   - **Agent Skill and Code Mode**: Distribute the progressive `skills/gdpm/SKILL.md` workflow and export strongly typed definitions via `gdpm schema --format jsonschema|ts|pyi` for Python, Node.js, Rust, and Go automation (see [Agent Integration](./docs/agent-integration.md)).

---

## Ecosystem Comparison

| Dimension | `gdpm & gdx` (this project) | `GodotEnv` | `gd-plug` | Legacy AssetLib | New Asset Store (Beta) |
| --- | --- | --- | --- | --- | --- |
| **Runtime and delivery** | One core, eleven entrypoints: runtime-free C++ binary, GDExtension, `libgodot`, `Godot_mono` C#, Rust/Node.js/Python/Go bindings, WASM, Docker OCI, and pure GDScript fallback (no required external runtime) | External C# / .NET CLI tool | Pure GDScript (`plug.gd`) | Built-in editor client + public JSON REST API | Built-in editor store + Web (Keycloak OIDC / HTMX SSR) |
| **Manifest and lockfile** | Declarative `godot.json` + deterministic `godot-lock.json` (archive and file SHA-256) | Declarative `addons.json` / `addons.jsonc` | Imperative `plug()` script (branch, tag, or commit) | Interactive download; no manifest or lockfile | Interactive multi-version install; no declarative lockfile |
| **Storage and linking** | Volume-sharded file-level CAS + `clone`/`hardlink`/`copy` materialization + Windows junction or POSIX symlink local links | Project-local `.addons/` cache copy + local source symlink | Direct download or copy into project directory | Direct extraction into project directory | Direct download and install (up to 1 GB per version) |
| **Transitive dependencies** | Flat single-version SemVer solver + conflict chain diagnostics + `overrides` | Recursive sub-plugin `addons.json` reads (some symlink cases omit nesting) | Single-layer manifest and update hooks in public docs | No inter-package dependency declarations | No documented inter-package dependency mechanism |
| **Ephemeral runner (`npx`-style)** | Built-in `gdx` (`gdpm exec` / `gdpm dlx`) with three isolated modes | No built-in equivalent | Manual download or project-level setup | None | None |
| **Registry coverage** | GitHub static index / direct repo + legacy AssetLib + experimental Asset Store bridge | Local paths, remote Git repos, and symlinks | GitHub repos (`owner/repo`) and Git URLs | `godotengine.org/asset-library/api` (mostly read-only; lacks new 4.7 packages) | `store.godotengine.org/api/v1` (Beta; no public JSON API; observed 500 errors on 4.7.2) |
| **Editor reload and headless CI** | Native `EditorFileSystem.scan()` reload; two-step headless CI (`ci-install` then `--import`) | External execution decoupled from editor scan; CI runs import separately | CLI script execution and update hooks | Interactive editor use only | Interactive editor and Web use only |

---

## Quick Start and Common Usage

### 1. Project manifest `godot.json` example

<!-- gdpm:schema=godot -->

```json
{
  "$schema": "./.godot_pm/schemas/godot.schema.json",
  "name": "my-godot-game",
  "version": "1.0.0",
  "godot_version": ">=4.7.0 <5.0.0",
  "install_root": "res://addons",
  "cache_dir": ".godot_pm/cache",
  "store_dir": "",
  "import_method": "auto",
  "registries": {
    "default": "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json",
    "assetlib": "https://godotengine.org/asset-library/api"
  },
  "dependencies": {
    "beehave": {
      "source": "registry",
      "version": "^2.9.3"
    },
    "dialogue_manager": {
      "source": "github",
      "repo": "nathanhoad/godot_dialogue_manager",
      "version": "^3.4.0",
      "subfolder": "addons/dialogue_manager",
      "auto_enable": false
    },
    "my_local_kit": {
      "source": "local",
      "path": "../my_local_kit",
      "link": true
    }
  },
  "overrides": {}
}
```

### 2. Common `gdpm` and `gdx` commands

```bash
# 1. Runtime-free native C++ CLI (defaults to ChasLui/gdpm-registry) plus headless pre-import
gdpm init
gdpm search --tag 3d --source asset_store
gdpm add beehave
gdpm ci-install
godot --headless --import

#    (Pure GDScript fallback when native binaries are unavailable)
godot --headless --script res://addons/gdpm/cli.gd -- ci-install

# 2. Store status, integrity verification, and orphan cleanup (pnpm store equivalent)
gdpm store status --json
gdpm store verify
gdpm store prune --dry-run

# 3. Eject hardlinks for local edits, or validate .gdextension files and dereference links before export
gdpm eject dialogue_manager
gdpm export-prepare --platform macos

# 4. Offline JSON Schema validation, Agent type export, and built-in MCP server
gdpm validate godot.json godot-lock.json --json
gdpm schema --target all --format ts --out .godot_pm/types/gdpm.d.ts
gdpm mcp --project . --read-only

# 5. Ephemeral tool execution (wrapper forwards args after <tool> with -- automatically; place gdx flags first)
gdx --yes scene-migrator@1.3.0 --dry-run

# 6. Equivalent headless Godot invocation (tool flags must follow -- so the engine does not consume them, #114461)
godot --headless --path /path/to/project --script /path/to/cache/bin/migrator_cli.gd -- --dry-run
```

> See [CLI, CI/CD, and Editor UX](./docs/cli-and-ci.md) for the full command reference (`init`, `add`, `remove`, `update`, `list`, `outdated`, `override`, `validate`, `schema`, and `mcp`), exit codes, and Docker CI templates.

---

## Documentation Index

Start at the [Documentation Hub (`docs/README.md`)](./docs/README.md). It indexes 12 core specifications, the generated [SSOT Reference Matrix](./docs/reference-matrix.md), Architecture Decision Records (`docs/adr/`), and [`llms.txt`](./llms.txt), all generated by `scripts/generate_docs.py` and checked by `scripts/check_docs_engineering.py`:

| Document | Core Contents |
| --- | --- |
| [Documentation Hub (`docs/README.md`)](./docs/README.md) | Role-based reading paths, documentation pipeline diagram, live invariant summary, and ADR index |
| [SSOT Reference Matrix](./docs/reference-matrix.md) | Generated catalog of 7 Schemas, 7 C ABI exports, 23 error codes, 10+5+4 MCP entries, CLI commands, and test suites |
| [System Architecture](./docs/architecture.md) | One-core, eleven-entrypoint design (native C++ CLI, Rust, Node.js, Python, Go, `Godot_mono` C#, GDExtension, `libgodot`, WASM, Docker, pure GDScript), layout, pipeline, and Godot 4.7.2 invariants |
| [Manifests and Resolution](./docs/manifests-and-resolution.md) | `godot.json` (`$schema`, `engine_flavor`, `runtime`, `dev_dependencies`, `exclude`) and `godot-lock.json` (v1), C#/GDExtension/WASM/UID alignment, flat SemVer, and source conflict solving |
| [JSON Schema Specification](./docs/json-schema.md) | 7 Draft 2020-12 JSON Schemas, `$schema` and `manifest_hash` isolation, offline C++20/GDScript validators, RFC 6901 diagnostics, and `gdpm validate` / `gdpm schema` |
| [Storage and Linking](./docs/storage-and-linking.md) | File-level SHA-256 CAS with volume sharding, native C++ syscall and GDScript batch materialization, WASM virtual FS fallback, locking, four security guards, and reflink GC |
| [Registries](./docs/registries.md) | `RegistryAdapter` contract, GitHub static JSON index and direct repo mode, tag drift verification, legacy AssetLib, Asset Store Beta bridge, auth/redirect stripping, and retry backoff |
| [`gdx` Runner](./docs/gdx-runner.md) | Three-tier resolution for `gdx` (`gdpm exec` / `gdpm dlx`), three isolated execution modes (plus `libgodot` hosting), tool packaging contract, argument forwarding, and live pipes |
| [CLI, CI/CD, and Editor UX](./docs/cli-and-ci.md) | Native CLI, multi-language and Docker onboarding, command and `--json` envelope reference, `.gitignore`/`.gitattributes` templates, two-step headless and Docker CI, and editor plugin UX |
| [Security and Roadmap](./docs/security-and-roadmap.md) | Threat model, four mandatory security rules (covering WASM, FFI, native binaries, Docker, and `libgodot`), three-phase roadmap, and confirmed RFC-01 through RFC-08 |
| [Performance Engineering](./docs/performance.md) | Performance budgets, mandatory `T20` gates (`BM-01 <= 50 ms`, `BM-02 <= 80 ms`), current C++20/GDScript mechanisms, and planned optimizations |
| [Module Contracts](./docs/module-contracts.md) | 10 core module contracts, `GdpmResult`, error and exit code mapping, C ABI (`gdpm_c_api.h`), and eleven-entrypoint binding specs |
| [Testing and Verification](./docs/testing-and-verification.md) | Four-layer L1–L4 testing strategy, eleven-entrypoint conformance suite, 14 mandatory security gates, and dual-track performance benchmarks |
| [Agent Integration](./docs/agent-integration.md) | Agent-First CLI (`--dry-run`, `--fields`, `remediation`), built-in MCP server (`gdpm mcp` with `plan_hash`), progressive `SKILL.md`, and Code Mode (`gdpm schema` plus WASM/Docker sandboxes) |

---

## Three-Phase Implementation Roadmap

| Phase | Goal | Core Deliverables |
| --- | --- | --- |
| **Phase 1 (Protocol, GDScript MVP, and C++ Core Foundation)** | Close the end-to-end declarative install, safe reload, and runtime-free CLI loop | Shared `godot.json` / `godot-lock.json` (v1) specs; pure GDScript MVP (`HTTPRequest`, `DirAccess.create_temp("gdpm_", true)`, `ZIPReader`, staging and swap, `EditorFileSystem` reload); `libgdpm_core` (C++20), `gdpm_c_api.h`, and initial runtime-free `gdpm` CLI |
| **Phase 2 (GDExtension, `Godot_mono` C#, CAS, Solver, and `gdx`)** | Deliver zero-duplication storage, native bindings, and ephemeral execution | Flat single-version SemVer plus source and flavor conflict solver, GitHub static index, file-level SHA-256 CAS (C++ `clonefile`/`FICLONE`/`CreateHardLinkW` with GDScript batch fallback), `godot-cpp` GDExtension, `Godot_mono` C# binding, `gdx` runner, and `gdpm pack` |
| **Phase 3 (Rust/Node.js/Python/Go, `libgodot`, WASM, Docker, and Store Bridge)** | Complete language and container ecosystems, browser Playground, and official store bridge | Rust manual FFI, Node.js CLI bridge, Python `ctypes`, and Go `cgo`+`!cgo` bindings; `libgodot` symbol probing; `gdpm.wasm` (OPFS Playground); `debian:bookworm-slim` and headless Godot 4.7.2 Docker images; eleven-entrypoint conformance and static Asset Store bridge |

See [Security and Roadmap](./docs/security-and-roadmap.md) for detailed phase deliverables, module mappings, and acceptance criteria.
