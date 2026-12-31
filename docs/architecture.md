# System architecture and Godot 4.7.2 multi-target engine design

> Back to overview: [Repository Overview](../README.md) · [Documentation Hub](./README.md) | Related docs: [Manifests and Resolution](./manifests-and-resolution.md) · [Storage and Linking](./storage-and-linking.md) · [Multi-Registry Adapters](./registries.md) · [`gdx` Runner](./gdx-runner.md) · [CLI and CI/CD](./cli-and-ci.md) · [Security and Roadmap](./security-and-roadmap.md) · [Performance Engineering](./performance.md) · [Module Contracts](./module-contracts.md) · [Testing and Verification](./testing-and-verification.md) · [简体中文](./zh-CN/architecture.md)

This document defines the **multi-target pure-engine core architecture (one core, eleven targets)** for `gdpm` and `gdx`. It specifies the integration boundaries across eleven runtimes and language ecosystems (runtime-free C++ binary, Rust, Node.js, Python, Go, C# `Godot_mono`, Godot C++ GDExtension, `libgodot` embedded engine host, WASM, Docker OCI containers, and pure GDScript). It also defines directory and artifact layouts, the four-step install, uninstall, and hot-reload lifecycle, and the **Godot 4.7.2** runtime invariants and known issue workarounds.

> [!NOTE]
> **Specification attribution (reviewed and finalized)**:
>
> - **Baseline specification**: Declarative manifests, flat single-version resolution, per-volume CAS storage, four-step hot reload, and security guardrails.
> - **Multi-target evolution (RFC-07)**: Upgraded from a dual GDScript-only entry point to a single-source C++20 zero-runtime core (`libgdpm_core` plus the stable C ABI `gdpm_c_api.h`) paired with a 100% protocol-equivalent pure GDScript fallback kernel. The core requires no heavy external runtime. Thin bindings and OCI images connect it to Rust, Node.js, Python, Go, C#, `libgodot`, WASM, and Docker toolchains.

---

## 1. Multi-target pure-engine core architecture (one core, eleven targets)

### 1.1 Eleven runtime targets and entry matrix

All eleven entry targets share one specification for `godot.json`, `godot-lock.json` (v1), CAS storage, `GdpmResult` error codes, and the `--json` envelope. Do not duplicate dependency resolution, hash verification, or CAS logic inside language bindings or container wrappers.

| Entry target | Build and runtime carrier | Core execution path | Filesystem and engine integration | Primary use cases |
| --- | --- | --- | --- | --- |
| **1. Runtime-free binary (C++ CLI)** | Standalone zero-dependency C++20 single binary (`gdpm` / `gdx`) | Calls `libgdpm_core` directly (built-in OS TLS/HTTPS, ZIP, SHA-256, resolver, and CAS) | **Direct OS system calls** (`clonefile()`, `FICLONE`, `CreateHardLinkW`, Junction) with no child process spawning | Fast local terminals, **CI Step 1 without Godot installed**, large monorepos |
| **2. Godot (C++) native extension (GDExtension)** | `godot-cpp` wrapper over `libgdpm_core` (`.dylib`, `.so`, `.dll` plus `gdpm.gdextension`) | Same `libgdpm_core` exposed as the `GdpmCore` class via GDExtension | Direct OS system calls plus a dedicated C++ thread pool that does not contend with Godot `WorkerThreadPool` | Standard Godot 4.7.2 editor GUI and headless mode at peak performance |
| **3. `libgodot` embedded engine host** | Dynamically loads Godot 4.7.2 `libgodot` shared library on demand (`libgodot_create_godot_instance`) | `libgdpm_core` plus an in-process embedded Godot instance | C++, Rust, Go, Python, Node.js, and C# hosts can **run asset pre-import or `gdx` scripts in-process** with no external `godot` binary (falls back to external `godot --headless` if `libgodot` is absent) | Single-binary CI runners, embedded toolchains, and zero-subprocess `gdx` |
| **4. C# edition (`Godot_mono` / .NET)** | C# `EditorPlugin` plus `Gdpm.Bindings` (NuGet or local reference) | Calls GDExtension `GdpmCore` inside the editor, or P/Invokes `gdpm_c_api.h` out of process | Reuses native C++ system calls; supports `engine_flavor: "mono"` checks, `.csproj` coordination, and `dotnet build` triggers | Godot 4.7.2 .NET (`Godot_mono`) projects and C# plugin ecosystems |
| **5. Rust binding (`bindings/rust/`)** | Hand-written C ABI wrapper (`src/lib.rs` plus `build.rs`) | Dynamically links the `libgdpm_core` C ABI | RAII `ResultGuard` frees results automatically via `gdpm_result_free`, with full RFC 8259 string escaping | Rust game plugin authors, Cargo build scripts, and custom CLIs |
| **6. Node.js binding (`bindings/nodejs/`)** | ESM CLI bridge (`index.mjs`) | Invokes `gdpm --json` via `execFile` (`AbortSignal` and 32 MiB buffer) | Provides `GdpmClient` and `planAndApply()`, inserting arguments safely before `--` | Web and frontend game toolchains and Node.js automation scripts |
| **7. Python binding (`bindings/python/`)** | `ctypes` binding (`gdpm/__init__.py`) | Wraps `gdpm_c_api.h` with `RLock` lifecycle safety and callback exception guards | Native Python API, `plan_and_apply()`, and progress callbacks | Blender and Maya DCC export pipelines and Python CI automation |
| **8. Go binding (`bindings/go/`)** | Standard Go module (`cgo` native plus `!cgo` stub) | `cgo` wraps `gdpm_c_api.h` (mutex plus `WaitGroup` cancellation safety) | Supports `context.Context` cancellation propagation and concurrency-safe `Close()` | Cloud-native build orchestrators and game backend toolchains |
| **9. WebAssembly (WASM)** | `libgdpm_core` compiled to `gdpm.wasm` (Emscripten) | Same `libgdpm_core` (`__EMSCRIPTEN__` conditional build) | Browser Web Worker plus OPFS or MEMFS virtual filesystem playground | Documentation portal playground and browser sandbox previews |
| **10. Docker / OCI container images** | Non-root multi-stage OCI images: `docker/slim.Dockerfile` (`debian:bookworm-slim`) and `docker/godot-ci.Dockerfile` (includes headless Godot 4.7.2) | Runs native `gdpm` / `gdx` binaries and `libgdpm_core.so` inside the container | Supports mounted shared CAS volumes; defaults to non-root `UID 10001` | Standardized CI/CD runners and isolated `gdpm mcp` servers |
| **11. Pure GDScript entry (zero-compile fallback)** | Pure GDScript core (`addons/gdpm/core/*.gd`, `plugin.gd`, `cli.gd`) | Full implementation of the same specification in pure GDScript | Godot 4.7.2 native `HTTPRequest` (GH-121759), `ZIPReader`, `HashingContext.HASH_SHA256`, and cross-platform batch scripts | Platforms without precompiled binaries (such as the Android editor) or zero-trust script audits |

### 1.2 Why one C++20 core, a stable C ABI, and a pure GDScript fallback

1. **One core implementation, SSOT metadata generation, and zero drift across eleven targets.** Complex algorithms (SemVer and MRV solver, cross-source and flavor conflict checks, SHA-256 CAS, concurrent locks, Staging plus Swap, and ZIP traversal guards) live only in `libgdpm_core` (C++20) and the pure GDScript fallback. **Error code enums, exit code mappings, embedded Draft 2020-12 JSON Schemas, and conformance fixtures are generated from a single source of truth (SSOT)** without manual duplication of constants or regexes, and an eleven-target conformance suite enforces parity. Rust, Node.js, Python, Go, C#, GDExtension, WASM, and Docker are thin bindings or packaging layers, which prevents multi-language drift.
2. **In-process `libgodot` hosting and containers close the last mile.** Traditional external tools still have to spawn `godot --headless --import` after materializing dependencies. With the `libgodot` host bridge, C++, Rust, Go, Python, Node.js, and C# hosts with `libgodot`, or the `gdpm:godot-4.7.2` container image, run pre-import and `gdx` execution in one process or one container stage. When `libgodot` is missing, `gdpm` falls back to external `godot --headless`.
3. **No mandatory external runtime and 100% fallback.** The standalone C++ binary and the `debian:bookworm-slim` container do not require Node.js, Python, Rust, Go, or .NET. When a Godot project runs on a platform without a matching native binary, the pure GDScript core takes over.

### 1.3 Overall system architecture diagram (one core, eleven targets)

```mermaid
flowchart TD
    subgraph NativeTargets["Engine and runtime-free targets"]
        NativeCLI["1. Runtime-free C++ binary (gdpm / gdx)"]
        GDCpp["2. Godot C++ GDExtension"]
        LibGodot["3. libgodot embedded engine host"]
        GDMono["4. C# Godot_mono (.NET)"]
    end

    subgraph LangTargets["Language SDKs, Web, container, and script targets"]
        RustSDK["5. Rust Crate (bindings/rust/)"]
        NodeSDK["6. Node.js ESM (bindings/nodejs/)"]
        PySDK["7. Python ctypes (bindings/python/)"]
        GoSDK["8. Go Module (bindings/go/: cgo / stub)"]
        WasmEntry["9. WASM (Web Worker / OPFS)"]
        DockerEntry["10. Docker OCI (slim / godot-ci)"]
        GDScriptEntry["11. Pure GDScript fallback (EditorPlugin + cli.gd)"]
    end

    subgraph ABILayer["Unified adaptation and contract layer (Shared Protocol & C ABI)"]
        CABI["Stable C ABI (gdpm_c_api.h) & GdpmResult"]
        FallbackRouter["Runtime probe router (prefer native C++, fallback to GDScript)"]
    end

    subgraph Core["Dual-implementation core (libgdpm_core C++20 / Pure GDScript)"]
        Manifest["manifest & lockfile (godot.json / godot-lock.json)"]
        Resolver["resolver (flat single-version SemVer + source/flavor solver)"]
        Registry["registry (RegistryAdapter multi-registry routing)"]
        Installer["installer (download / verify / Staging+Swap pipeline)"]
        CAS["cas_store (SHA-256 file-level CAS & per-volume sharding)"]
        Linker["linker (OS syscall / batch / WASM copy engine)"]
        Bridge["editor_bridge (hot reload / project.godot / .csproj / libgodot)"]
        GdxRunner["gdx_runner (3-tier resolution / isolated execution / pipes)"]
    end

    subgraph External["External registries and platform resources"]
        RegGH["GitHub static index / direct repo"]
        RegLegacy["Legacy AssetLib API"]
        RegStore["New Asset Store (Beta bridge / reserved)"]
        VolStore["Global / per-volume CAS store (.gdpm-store)"]
        GdxCache["gdx ephemeral cache (OS.get_cache_dir)"]
        ProjAddons["Project dependency root (res://addons/)"]
        ProjCfg["project.godot / .csproj / EditorFileSystem"]
    end

    NativeCLI --> CABI
    GDCpp --> CABI
    LibGodot --> CABI
    GDMono --> CABI
    RustSDK --> CABI
    NodeSDK --> CABI
    PySDK --> CABI
    GoSDK --> CABI
    WasmEntry --> CABI
    DockerEntry --> NativeCLI
    GDScriptEntry --> FallbackRouter
    CABI --> Installer
    CABI --> GdxRunner
    FallbackRouter --> Installer
    FallbackRouter --> GdxRunner

    Installer --> Manifest
    Installer --> Resolver
    Installer --> Registry
    Installer --> CAS
    Installer --> Linker
    Installer --> Bridge
    Resolver --> Manifest
    Resolver --> Registry
    GdxRunner --> Registry
    GdxRunner --> CAS
    GdxRunner --> Linker

    Registry --> RegGH
    Registry --> RegLegacy
    Registry --> RegStore
    CAS --> VolStore
    Linker --> VolStore
    Linker --> ProjAddons
    GdxRunner --> GdxCache
    Bridge --> ProjCfg
```

---

## 2. Recommended directory and artifact layout

### 2.1 Project root and global or per-volume store layout (baseline specification)

In a workspace using `gdpm` and `gdx`, storage and working directories are separated by **scope** and **disk volume boundary**:

```text
<system_or_volume_store>/          # Global or per-volume CAS (auto-located per volume; overridable with store_dir)
│                                  # Defaults: Windows ~/AppData/Local/gdpm/store
│                                  #           macOS   ~/Library/gdpm/store
│                                  #           Linux   ~/.local/share/gdpm/store
│                                  # Same-volume shard: D:\.gdpm-store or <mount>/.gdpm-store or .godot_pm/store
├── files/<sha256_prefix>/...      # Immutable file objects deduplicated by SHA-256 (native C++ HashingContext)
├── trees/<tree_sha256>/...        # Optional read-only pre-assembled package trees (for APFS cp -c -R / Linux reflink)
├── projects/<proj_hash>.json      # Per-project reference registry (atomic small-file writes avoid global lock contention)
├── .lock                          # Cross-process lock file (guards project aggregation and prune consistency)
└── index.json / index.bin         # Global object index (authoritative JSON + store_var(..., false) binary cache)
```

```text
<gdx_ephemeral_cache>/             # gdx ephemeral tool cache (via OS.get_cache_dir(), e.g. ~/.cache/godot/gdpm_dlx/)
├── .gdignore                      # Empty marker file to keep editor scans out of cache directories
├── packages/<pkg>@<ver>/          # Runnable tool directory materialized from CAS via reflink or hardlink
└── metadata.json                  # Cache TTL and SHA-256 verification metadata
```

```text
<project_root>/
├── project.godot                  # Main engine config ([editor_plugins] safely merged by editor_bridge)
├── godot.json                     # Project dependency manifest (equivalent to package.json; commit to Git)
├── godot-lock.json                # Deterministic dependency lockfile (lockfile_version: 1; commit to Git)
├── .gitignore                     # Ignores .godot/, .godot_pm/, and managed third-party addons/ (including links)
├── .gitattributes                 # Normalizes LF line endings and configures Git LFS for large binary assets
├── .godot_pm/                     # Local temporary workspace and fallback store (ignored by Git)
│   ├── .gdignore                  # Empty marker file (auto-created) to prevent editor scans and conflicts
│   ├── project.lock               # Project-level write lock (coordinates CLI, MCP Server, and running editor)
│   ├── reload_signal.json         # Signal file written by external CLI/MCP to trigger safe EditorPlugin hot reload
│   ├── cache/                     # Default cache_dir storing registry metadata caches (ETags and index shards)
│   ├── store/                     # Cross-volume fallback or virtual_link local store
│   └── tmp/                       # Non-desktop fallback or controlled staging directory
└── addons/                        # Flat installation root for managed dependencies (res://addons/)
    ├── gdpm/                      # Package manager core, EditorPlugin, and cli.gd entry point
    ├── dialogue_manager/          # Managed third-party package (real directory holding reflink/hardlink files)
    ├── my_local_kit/              # Local dev-linked package (Unix symlink or Windows directory junction)
    └── my_internal_plugin/        # Project-local internal plugin (explicitly allowed with ! in .gitignore)
```

> Key isolation rules:
>
> - Initialize `.godot_pm/` and the global `gdx` cache directory with an **empty `.gdignore` file** so the Godot editor skips cached scripts and avoids duplicate imports or `class_name` collisions.
> - Commit the host project's own `.uid` and `.import` files to Git, and ignore managed third-party `addons/<pkg>/` directories (see [Manifests and Resolution](./manifests-and-resolution.md) and [CLI and CI/CD](./cli-and-ci.md)).

### 2.2 Multi-target source and distribution layout (reviewed and finalized)

The repository is organized in layers: shared C++20 core, multi-target build outputs (Native CLI, GDExtension, `libgodot` host, C ABI, WASM), thin language bindings (C#, Rust, Node.js, Python, Go), Docker OCI images, and the pure GDScript fallback plugin:

```text
gdpm/
├── core_cpp/                      # Single-source zero-runtime C++20 core (libgdpm_core)
│   ├── include/gdpm_c_api.h       # Stable C ABI header (native contract for all language bindings and hosts)
│   ├── src/                       # manifest / lockfile / resolver / registry / cas / linker(syscall) / installer
│   ├── targets/
│   │   ├── cli_native/            # Target 1: runtime-free single binary (gdpm / gdx)
│   │   ├── gdextension/           # Target 2: godot-cpp binding producing libgdpm.{dylib,so,dll}
│   │   ├── libgodot_host/         # Target 3: in-process host bridge loading libgodot on demand
│   │   └── wasm/                  # Target 9: Emscripten (Web Editor) and WASI Preview 2 adapter
│   └── CMakeLists.txt             # Cross-platform (x64/arm64) and wasm32 build configuration
├── bindings/
│   ├── csharp/                    # Target 4: Godot_mono (.NET) C# EditorPlugin, GdpmClient, and .csproj bridge
│   ├── rust/                      # Target 5: hand-written C ABI wrapper crate gdpm
│   ├── nodejs/                    # Target 6: ESM CLI bridge (index.mjs)
│   ├── python/                    # Target 7: gdpm Python ctypes package
│   └── go/                        # Target 8: gdpm-go (cgo C ABI + !cgo stub)
├── docker/                        # Target 10: multi-stage non-root OCI image definitions
│   ├── slim.Dockerfile            # debian:bookworm-slim minimal image (gdpm, gdx, libgdpm_core.so, gdpm_c_api.h)
│   └── godot-ci.Dockerfile        # Godot 4.7.2 headless + gdpm combined CI image
└── addons/gdpm/                   # Godot plugin package (auto-detects native extension or falls back to GDScript)
    ├── plugin.cfg                 # Godot native plugin metadata
    ├── gdpm.gdextension           # Optional native extension manifest (silently falls back when library is absent)
    ├── bin/                       # Precompiled native libraries (libgdpm.*) and Web gdpm.wasm
    ├── godot.json                 # Self-manifest for gdpm
    ├── plugin.gd                  # EditorPlugin entry (prefers GdpmCore, falls back to pure GDScript core)
    ├── cli.gd                     # Headless SceneTree entry (pure GDScript / GDExtension compatible)
    ├── core/                      # Target 11: 100% protocol-equivalent pure GDScript core
    ├── registries/                # Pure GDScript RegistryAdapter implementations
    └── ui/                        # EditorPlugin UI components (panel, file-tree review dialog, gdx runner dialog)
```

---

## 3. Core subsystem boundaries and responsibilities (reviewed and finalized)

The table below defines the single responsibility, inputs, outputs, dependencies, and reference documentation for each of the 10 core subsystems.

| Subsystem | Core responsibility | Key inputs / outputs | Dependencies and detailed spec |
| --- | --- | --- | --- |
| **`manifest`** | Parses and validates `godot.json` (including plugin and tool fields `bin`, `requires_editor`, and `executable_paths`), fills defaults such as `install_root` and `import_method`, and checks metadata parity with `plugin.cfg` | In: `godot.json` path; Out: typed `ManifestModel` and diagnostics | No low-level I/O side effects; see [Manifests and Resolution](./manifests-and-resolution.md) |
| **`lockfile`** | Reads and writes `godot-lock.json` (`lockfile_version: 1`) with deterministic key ordering to minimize Git diffs, verifies lock snapshots against `godot.json` ranges, and maintains file-level SHA-256 indexes | In: resolved graph / `godot-lock.json`; Out: `LockfileModel` and check status | Pairs with `resolver` and `cas_store`; see [Manifests and Resolution](./manifests-and-resolution.md) |
| **`resolver`** | Recursively fetches transitive `godot.json` files, validates source consistency, intersects SemVer ranges into a single flat version, detects cycles, cross-source collisions, diamond conflicts, and engine incompatibilities, applies `overrides`, and reports readable conflict chains | In: root `ManifestModel` + registry metadata; Out: flat `ResolvedGraph` or conflict report | Depends on `manifest` and `registry`; see [Manifests and Resolution](./manifests-and-resolution.md) |
| **`registry`** | Defines the `RegistryAdapter` contract, routes by `source` to GitHub static index, direct GitHub, legacy AssetLib, or reserved Asset Store adapters, handles `GITHUB_TOKEN`/`.gdpmrc` auth, strips auth on cross-origin redirects, caches ETags, retries with backoff, and supports private SSH fallback | In: package name, version constraint, registry config; Out: version list, remote `godot.json`, archive URL, checksum | Wraps Godot `HTTPRequest` + `TLSOptions`; see [Multi-Registry Adapters](./registries.md) |
| **`cas_store`** | Manages per-volume SHA-256 file-level CAS (`<store>/files/<prefix>/...`, `.lock`, `index.json`/`index.db`), performs archive ingestion, cross-process locking, read-only permissions, `store status`/`verify`/`prune`, and project reference tracking | In: staged extracted files / hash list; Out: CAS physical path map and health report | Depends on OS volume probing; see [Storage and Linking](./storage-and-linking.md) |
| **`linker`** | Wraps cross-platform materialization and directory link APIs: executes `import_method` (`clone` -> `hardlink` -> `copy` under `auto`, plus `virtual_link`), handles local `link: true` via Windows `mklink /J` or POSIX symlinks, and enforces the `DirAccess.is_link()` uninstall guard | In: CAS/local source + target `res://addons/<pkg>` + policy; Out: materialization/link result and fallback audit | Called by `installer` and `gdx_runner`; see [Storage and Linking](./storage-and-linking.md) |
| **`installer`** | Top-level transaction orchestrator: coordinates sandbox download (`create_temp` or non-desktop fallback), SHA-256 verification, `ZIPReader` extraction (single-root and `subfolder` stripping plus path traversal checks), the four-step install pipeline, `eject`, `export-prepare`, `pack`, and `executable_paths` allowlist chmod | In: install, uninstall, or export-prepare request; Out: transaction report and review file list | Orchestrates `manifest`, `lockfile`, `resolver`, `registry`, `cas_store`, `linker`, and `editor_bridge` |
| **`editor_bridge`** | Isolates all interactions with the running Godot editor: gates `EditorInterface` strictly on `Engine.is_editor_hint()`, disables plugins before overwrite, waits for `not fs.is_scanning()` before calling `fs.scan()` and `await fs.filesystem_changed`, and merges `project.godot` `[editor_plugins]` safely | In: changed plugin set and enable intent; Out: hot-reload status and persisted `project.godot` state | GUI hooks run only inside the editor; headless mode uses the `.godot/`-guarded config merge path |
| **`gdx_runner`** | Implements `gdx`, `gdpm exec`, and `gdpm dlx`: 3-tier resolution (local, global cache + CAS, remote), interactive security confirmation (including `requires_editor` warnings), three isolated execution modes, Windows `*_console.exe` detection, and `OS.execute_with_pipe()` plus `Thread` live streaming | In: tool ID, version, forwarded user args; Out: child exit code and live `stdout`/`stderr` streams | Depends on `registry`, `cas_store`, and `linker`; see [`gdx` Runner](./gdx-runner.md) |
| **`cli`** | Headless `SceneTree` CLI entry point that parses `OS.get_cmdline_user_args()` after `--`, dispatches `install`, `ci-install`, `store`, `eject`, `export-prepare`, `pack`, and `exec`/`dlx`, and exits with standardized codes | In: CLI user arguments; Out: terminal output and `quit(exit_code)` | Calls `installer`, `cas_store`, and `gdx_runner`; see [CLI and CI/CD](./cli-and-ci.md) |

### 3.1 Unified Return Value and Error Propagation Contract (`GdpmResult`)

GDScript does not have `try/catch` exceptions. If low-level modules returned bare `null` or `ERR_FAILED`, error causes, conflict chains, and standard exit codes would be lost. Every one of the 10 core modules must return a lightweight `GdpmResult` value object derived from `RefCounted`:

```gdscript
class_name GdpmResult
extends RefCounted

var ok: bool = false
var value: Variant = null          # Typed success payload (ManifestModel / ResolvedGraph / Dictionary, etc.)
var exit_code: int = 1             # Maps directly to standard CLI exit codes (0 / 1-7 / 130; see cli-and-ci.md §2.5)
var error_code: String = ""        # Machine-readable stable error code (e.g. "ERR_HASH_MISMATCH", "ERR_SOURCE_CONFLICT")
var message: String = ""           # Human-readable diagnostic and remediation hint
var warnings: Array[String] = []   # Non-fatal warnings (e.g. tag archive recompression drift, cycles, overrides)
var context: Dictionary = {}       # Structured diagnostic payload for --json and EditorPlugin UI rendering
```

- **Mandatory rule**: Every synchronous or asynchronous core method that can fail must return `GdpmResult`. Callers aggregate `warnings` and short-circuit immediately when `not res.ok`, propagating `exit_code` and `context` unchanged so CLI output, JSON envelopes, and editor dialogs report identical error semantics.

---

## 4. Four-step install, uninstall, and hot-reload lifecycle

Automating plugin install, upgrade, or uninstall in Godot 4.7.2 requires more than overwriting files. You must strictly sequence **sandbox verification, disabling old plugins, safe reparse-point removal, link creation, global class cache refresh, and config persistence**.

### 4.1 Detailed lifecycle steps (baseline specification)

#### Step 0 (fast short-circuit): state stamp and zero-download CAS check

- **Hot-install O(1) short-circuit**: Before downloading, `install` checks `.godot_pm/install-state.json`. If the lockfile `manifest_hash` is unchanged and `res://addons/<pkg>/` matches on file count, `size`, and `mtime_sec`, `gdpm` skips the package with zero network, zero extraction, and zero scanning.
- **Full-CAS-hit zero download**: If local state misses but every `files.*.sha256` entry in `godot-lock.json` already exists in the same-volume CAS with matching size, `gdpm` skips HTTPS download and ZIP extraction and jumps straight to staged batch materialization.

#### Step 1: sandbox download, cache isolation, parallel extraction, and CAS ingestion

1. **Isolate the local cache directory.** When using `.godot_pm/`, create an empty `.godot_pm/.gdignore` immediately so Godot skips it during project scans.
2. **Create a temporary download sandbox (lifecycle-managed):**
   - Desktop (macOS, Linux, Windows): Call `DirAccess.create_temp("gdpm_", true)`, relying on the Godot 4.7.2 fix for **GH-121315**. **Always pass `keep = true`** or hold the `DirAccess` reference in transaction state. Leaving the default `keep = false` destroys the directory as soon as the reference count hits zero on function return. The transaction cleans the sandbox itself using the `is_link()` guard.
   - Non-desktop platforms (such as the Android editor, where `DirAccess.create_temp` is unavailable): Fall back to `user://.gdpm_tmp/<session_id>/`.
3. **Fetch over HTTPS and verify the archive.** Stream the archive to disk with built-in `HTTPRequest` (`accept_gzip = true`, `use_threads = true`, explicit `TLSOptions`, and `max_redirects = 0` on private sources to strip `Authorization` on cross-origin redirects). On `WorkerThreadPool`, compute the **SHA-256** digest using native C++ `FileAccess.get_sha256()`. Abort and clean staging immediately on mismatch (excluding the documented GitHub tag-archive recompression drift case).
4. **Extract safely, guard boundaries, and strip wrappers.** On the main thread, read the `ZIPReader` entry list and run safety checks. Then dispatch workers on `WorkerThreadPool`, each opening its own read-only `ZIPReader` instance in parallel:
   - **Path traversal guard**: Normalize every entry path and reject `..`, drive letters, absolute prefixes, or null bytes.
   - **Zip Bomb and OOM guards**: Enforce limits on compressed archive size, single-file uncompressed size (preventing `ZIPReader.read_file()` from exhausting RAM in a `PackedByteArray`), total extracted size, and maximum entry count.
   - **Cross-platform filesystem safety**: Detect case-only path collisions inside the archive (preventing silent overwrites on macOS and Windows), block Windows reserved device names (`CON`, `PRN`, `AUX`, `NUL`, `COM1` to `LPT9`), and warn or apply Windows `\\?\` handling for paths exceeding 240 characters.
   - **Directory stripping and `exclude` filtering**: Following `open_asset(file, true)` in Godot 4.7.2 `editor_asset_installer.cpp`, strip a single wrapping root folder (such as `{repo}-{tag}/`) and any `subfolder` declared in `godot.json`, then filter out explicit `exclude` patterns.
5. **Parallel SHA-256 ingestion, deterministic UID synthesis, and staged batch materialization.** Workers compute SHA-256 using native C++ `HashingContext.HASH_SHA256`, write atomically into the same-volume CAS, and apply read-only permissions in a single batch at the end (no per-file process spawning). Next, materialize packages in parallel inside same-volume `.godot_pm/staging/<pkg>_<nonce>/` according to `import_method` (APFS prefers `cp -c -R` tree clones; Windows prefers a single PowerShell batch running `New-Item -ItemType HardLink`). Synthesize deterministic `.uid` sidecars for any script missing `.gd.uid` or `.shader.uid` upstream (see [Manifests and Resolution](./manifests-and-resolution.md) §3.2).

> **Project-level concurrency lock, crash recovery, and editor coordination (`project.lock`)**:
>
> - **OS kernel handle lock**: Every external writer (CLI, `gdpm mcp`, CI) must acquire `.godot_pm/project.lock` before modifying `res://addons/` or `godot-lock.json`. The lock uses POSIX `flock()` or Windows `LockFileEx()`, so the OS releases it automatically on process crash with no stale locks.
> - **Power-loss / `SIGKILL` startup crash recovery**: After acquiring `project.lock` and before any write, inspect `.godot_pm/backup/<pkg>_*` and `.godot_pm/staging/<pkg>_*`: (1) if `backup/<pkg>_*` exists and `res://addons/<pkg>` is missing (previous swap died between moving the old copy out and moving the new copy in), atomically `rename` the backup back to `res://addons/<pkg>`; (2) if `res://addons/<pkg>` is intact, remove leftover `staging/*` and `backup/*` entries using the `DirAccess.is_link()` guard.
> - **Editor hot-reload signal**: If `.godot_pm/editor.pid` identifies a live Godot editor, external writers atomically write `.godot_pm/reload_signal.json` after finishing disk updates. The resident `EditorPlugin` polls or watches that signal, disables old plugins safely, and triggers `fs.scan()`.

#### Step 2: self-upgrade guard, safe uninstall, and atomic Staging plus Swap

1. **Gate strictly on editor mode.** Check `Engine.is_editor_hint()` before touching `EditorInterface`. **Never use `Engine.has_singleton("EditorInterface")`** because it can return `true` outside the editor in exported builds.
2. **Block in-editor self-upgrade of `gdpm`.** When the target package is `gdpm` and `Engine.is_editor_hint() == true`, refuse to overwrite the running core scripts. Direct the user to close the editor or upgrade through the headless CLI or bootstrap script.
3. **Disable the old plugin first.** If the target plugin is installed and `EditorInterface.is_plugin_enabled(plugin_name)` is `true`, record its previous enabled state and call `EditorInterface.set_plugin_enabled(plugin_name, false)` to cleanly unload its nodes, toolbars, and `Autoload` singletons.
4. **Enforce `DirAccess.is_link()` and swap atomically:**
   - Before touching an existing `res://addons/<pkg>`, **call `DirAccess.is_link(abs_path)`**:
     - If `true` (symlink or Windows directory junction): **Do not recurse into children** (prevents `godot-ai` **#185** linked-directory deletion). Remove only the reparse point: `DirAccess.remove_absolute(abs_path)` on POSIX, or `cmd /c rmdir "<abs_path>"` on Windows junctions.
     - If `false` (real directory): Do not delete in place. Atomically `rename` it on the same volume to `.godot_pm/backup/<pkg>_<nonce>/`.
   - Atomically `rename` `.godot_pm/staging/<pkg>_<nonce>/` into `res://addons/<pkg>`.
   - After the swap succeeds, delete `.godot_pm/backup/<pkg>_<nonce>/` (checking `is_link()` at every level). If any disk or permission error occurs mid-swap, atomically `rename` the backup back to `res://addons/<pkg>` to roll back.

#### Step 3: local development links and virtual layer setup

- For `source: "local"` with `link: true`, or for `import_method: "virtual_link"` (materializing hardlink copies inside `.godot_pm/store/<pkg>@<ver>/` and pointing `res://addons/<pkg>` to it):
  - **Windows**: Run `cmd /c mklink /J "<link_path>" "<target_path>"` to create an NTFS directory junction. Junctions support local cross-drive targets, **require no administrator or Developer Mode privileges**, and are detected natively by `DirAccess.is_link()`. For SMB network shares, try `DirAccess.create_link()` (noting the elevation requirement) or fall back to directory copy.
  - **macOS / Linux**: Call `DirAccess.create_link(abs_source, abs_target)` (or `ln -s`) to create an absolute directory symlink.
- If the manifest declares an `executable_paths` allowlist, prompt the user before setting POSIX execute bits only on the allowlisted GDExtension helper binaries. Never run arbitrary `postinstall` scripts.

#### Step 4: filesystem rescan, `class_name` cache sync, and `project.godot` persistence

1. **Editor hot-reload ordering (prevents `godot-ai` #83):**
   - After writing files or links, **do not call `set_plugin_enabled(..., true)` immediately**. Until new `class_name` entries are written into `.godot/global_script_class_cache.cfg`, the plugin fails silently with no dialog, no crash, and no `_enable_plugin()` call.
   - If a scan is already running, calling `EditorFileSystem.scan()` again is silently ignored.
   - **Coalesced single scan and incremental updates (avoids #83 and N full scans):**
     1. When installing or updating multiple packages, **never scan per package**. Wait until every swap finishes, then run one refresh.
     2. If only existing non-script assets changed (no directory layout or `class_name` changes), call `fs.update_file(path)` and `fs.reimport_files(paths)` directly.
     3. If packages, directories, scripts, or plugins were added, wait until `not fs.is_scanning()`, run one `fs.scan()`, and `await fs.filesystem_changed`.
     4. Only after scanning finishes, call `EditorInterface.set_plugin_enabled(plugin_name, true)` if the plugin was already enabled before the upgrade or the user confirmed it in the review dialog (default `auto_enable: false`). Then update `.godot_pm/install-state.json`.
2. **Safe headless `project.godot` merging and guardrails:**
   - When updating `enabled` under `[editor_plugins]`, read the existing `PackedStringArray`, merge and deduplicate entries instead of overwriting, and call `ProjectSettings.save()` explicitly.
   - **Never write `[editor_plugins]` to a brand-new project with no `.godot/` directory.** Doing so triggers a null-pointer abort in Godot's `is_cmdline_mode` phase during headless startup.
   - **Never try to override developer plugin lists via `override.cfg`.** That file applies only to exported builds; the Godot editor ignores it on startup and at runtime.

### 4.2 Four-step install and hot-reload sequence diagram

```mermaid
sequenceDiagram
    autonumber
    participant Caller as EditorPlugin / Headless CLI
    participant Inst as installer
    participant Reg as registry + cas_store
    participant Bridge as editor_bridge
    participant Linker as linker
    participant FS as EditorFileSystem / ProjectSettings

    Caller->>Inst: Request install or upgrade (pkg, version)
    Note over Inst,Reg: Step 1: Sandbox download, verify, and CAS ingest
    Inst->>Inst: Ensure .godot_pm/.gdignore exists and create temp dir
    Inst->>Reg: HTTPRequest(TLSOptions) fetch archive and verify SHA-256
    Reg->>Reg: ZIPReader path traversal guard + strip root and subfolder
    Reg->>Reg: Native SHA-256 ingest to same-volume CAS and materialize staging
    Reg-->>Inst: Return file hash manifest and review list

    Note over Inst,Bridge: Step 2: Safe disable, is_link() guard, and Staging+Swap
    Inst->>Bridge: Check Engine.is_editor_hint() and block self-upgrade of gdpm
    alt Editor mode and old plugin enabled
        Bridge->>FS: set_plugin_enabled(pkg, false)
    end
    Inst->>Linker: Check DirAccess.is_link(res://addons/pkg)
    alt Existing path is symlink or Windows junction
        Linker->>Linker: Remove reparse point only (remove_absolute / cmd rmdir)
    else Existing path is a real directory
        Linker->>Linker: Atomic rename to .godot_pm/backup for rollback
    end

    Note over Inst,Linker: Step 3: Atomic swap in or create local dev link
    alt Managed third-party package (import_method = auto)
        Inst->>Linker: Atomic rename staging to res://addons/pkg (rollback backup on error)
    else Local dev link (link: true) or virtual_link
        Inst->>Linker: Windows mklink /J or POSIX DirAccess.create_link()
    end

    Note over Inst,FS: Step 4: Rescan cache and persist project.godot safely
    alt Editor mode (Engine.is_editor_hint() == true)
        Inst->>Bridge: Trigger hot-reload sync
        loop Until not fs.is_scanning()
            Bridge->>FS: await fs.filesystem_changed
        end
        Bridge->>FS: fs.scan() -> await fs.filesystem_changed
        opt Previously enabled or confirmed by user
            Bridge->>FS: set_plugin_enabled(pkg, true)
        end
    else Headless CLI mode
        Inst->>Bridge: Check whether .godot/ exists in project root
        alt .godot/ exists and auto-enable allowed
            Bridge->>FS: Merge [editor_plugins] enabled and ProjectSettings.save()
        else Fresh project without .godot/
            Bridge-->>Inst: Skip [editor_plugins] write to avoid is_cmdline_mode crash
        end
    end
    Inst-->>Caller: Return install result and pending review list
```

---

## 5. Godot 4.7.2 runtime invariants and known issue workarounds

### 5.1 Core runtime invariants

All modules and implementations must uphold these 7 Godot 4.7.2 invariants:

1. **Global single-namespace invariant**: `class_name` entries share `.godot/global_script_class_cache.cfg`, and `Autoload` entries share the global root node. Two versions of one package inevitably trigger `Class "..." hides a global script class`, so dependency graphs must flatten to one version per package at `res://addons/<pkg>/`.
2. **Editor detection invariant**: Always check `Engine.is_editor_hint()` to detect an editor process. Never trust `Engine.has_singleton("EditorInterface")`.
3. **Sidecar isolation invariant**: Every project must keep a real directory tree under `res://addons/<pkg>/` to isolate `.import` and `.uid` sidecars. Never symlink `res://addons/<pkg>` straight to a shared global package directory, or `file_access_unix.cpp` safe-backup writes can corrupt the global cache.
4. **Config persistence invariant**: Always call `ProjectSettings.save()` after changing `ProjectSettings`. Do not rely on `override.cfg` for editor plugin settings (the editor ignores it). Do not write `[editor_plugins]` into an unopened project lacking `.godot/`.
5. **Cross-machine resource reference invariant**: `ResourceLoader.get_resource_uid()` can return `-1` in exported builds, and legacy repositories lacking `.uid` files generate different random UIDs per machine. `gdpm pack` recommends shipping `.uid` and `.import` files (consumers synthesize deterministic `.uid` files for missing scripts), and application code should reference third-party scripts by stable `res://` paths.
6. **Official store beta invariant**: Godot 4.7.2 switches the default store endpoint to `https://store.godotengine.org/api/v1` and removes legacy `asset_library/available_urls`, but the new store remains in Beta (Keycloak OIDC plus HTMX SSR, no public JSON API docs or dependency declarations, and confirmed `500` responses on 4.7.2). Do not depend on it as the sole backend.
7. **Godot 4.x JSON integer coercion invariant**: `JSON.parse_string()` parses all JSON numbers as `float`, turning integer `1` into `1.0` on re-serialization. Before writing `godot-lock.json`, `--json` envelopes, or CAS indexes, the pure GDScript core must coerce every integer field explicitly with `int()` to stay byte-for-byte identical to the C++20 core.

### 5.2 Known issue workaround matrix

| Issue ID / source | Symptom and root cause | Affected subsystems | Mandatory `gdpm & gdx` workaround |
| --- | --- | --- | --- |
| **GH-121759** | Fixed `mbedTLS` entropy bug in Godot 4.7.2 (older builds had HTTPS TLS handshake risks) | `registry`, `installer` | Pin minimum engine baseline to **Godot 4.7.2** and use built-in `HTTPRequest` + `TLSOptions` directly, removing external downloader dependencies |
| **GH-121315** | Fixed empty-prefix failure in `DirAccess::create_temp` in Godot 4.7.2; still desktop-only | `installer`, `gdx_runner` | On desktop, call `DirAccess.create_temp("gdpm_", true)` or `DirAccess.create_temp("gdx_", true)` with an explicit prefix and `keep = true`; on Android and non-desktop targets, fall back to `user://.gdpm_tmp/` |
| **godot-ai #83** | Calling `set_plugin_enabled(..., true)` right after adding scripts with `class_name` fails silently because `.godot/global_script_class_cache.cfg` is stale (`_enable_plugin()` never runs) | `editor_bridge`, `installer` | Wait for `not fs.is_scanning()`, run `fs.scan()`, and `await fs.filesystem_changed` (or `update_file()`/`reimport_files()` when eligible) before enabling the plugin |
| **godot-ai #185** | Naive recursive delete follows Windows NTFS directory junctions or Unix symlinks and wipes global storage or local source repos | `linker`, `installer` | **Call `DirAccess.is_link(path)` before deleting or overwriting any path**. When `true`, never recurse; use `DirAccess.remove_absolute()` on POSIX or `cmd /c rmdir` on Windows junctions |
| **Godot #109075** | macOS `.app` exports fail to copy `.gdextension` framework symlinks, leaving exported apps without native libraries | `linker`, `installer` | Materialize managed packages via file-level reflinks or hardlinks so exporters see real files; for `virtual_link` or `local` links, run `gdpm export-prepare` to dereference before export |
| **Godot #119526** | Cross-platform exports emit `Case mismatch` warnings when symlink names differ from targets only by case | `linker`, `installer` | Default to real directory trees instead of directory symlinks; `gdpm export-prepare` audits link path casing before export and dereferences as needed |
| **Godot #123343** | Passing `--headless --editor --script` together triggers memory leaks on engine exit | `cli`, `gdx_runner` | Split CI/CD into two commands (`--headless --script ... -- ci-install`, then `godot --headless --import`); `gdx` uses short-lived headless editor mode only when `"requires_editor": true` is explicitly declared |
| **Godot #80319** | Running an external absolute path via headless `--script` fails to resolve unregistered `class_name` or sibling relative scripts | `gdx_runner` | Require `gdx` `"bin"` entry scripts to extend `SceneTree`, load sibling modules dynamically from the script's physical directory in `_init()` or `_initialize()`, and call `quit(exit_code)` on exit |
| **Godot #96298** | Host directory enumeration hits engine limits after calling `ProjectSettings.load_resource_pack()` | `gdx_runner` | In resource-pack mount mode, call `load_resource_pack(pck_or_zip, false)` early in `_init()` to avoid overwriting host files, and use `FileAccess` or physical path traversal to enumerate host directories |
| **Godot #114461** | `OS.get_cmdline_args()` swallows reserved engine flags such as `--headless` and `--fullscreen`, dropping tool flags | `cli`, `gdx_runner` | Place all `gdpm` CLI and `gdx` tool arguments after `--` and parse them via `OS.get_cmdline_user_args()` |

---

## Next reading

- `godot.json` and `godot-lock.json` field definitions and the flat SemVer conflict solver: [Manifests and Resolution](./manifests-and-resolution.md)
- File-level SHA-256 CAS, cross-process locks, cross-platform link APIs, and reflink GC: [Storage and Linking](./storage-and-linking.md)
- Three isolated execution modes and pipe communication for `gdx`: [`gdx` Runner](./gdx-runner.md)
