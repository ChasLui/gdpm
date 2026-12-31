# Core module interface contracts and error code specification

> This document is part of the **`gdpm` and `gdx` (Godot 4.7.2 multi-entry package manager)** design documentation set. Navigation: [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [简体中文](./zh-CN/module-contracts.md).
> Related documents: [Architecture Overview](./architecture.md) · [Manifests and Resolution](./manifests-and-resolution.md) · [JSON Schema Specification](./json-schema.md) · [Storage and Linking Engine](./storage-and-linking.md) · [Multi-Registry Adapters](./registries.md) · [Ephemeral Tool Runner `gdx`](./gdx-runner.md) · [CLI and CI/CD](./cli-and-ci.md) · [Performance Architecture](./performance.md) · [AI Agent Integration](./agent-integration.md) · [Testing and Verification Matrix](./testing-and-verification.md)

This document defines unambiguous public method signatures, typed data transfer objects (DTOs), async coroutine rules, canonical error-code mappings, and the 11-target C ABI binding contract for the 10 core modules shared by `libgdpm_core` (C++20) and the pure GDScript fallback. These contracts govern parallel implementation across Phase 1–3, live in `core_cpp/` and `addons/gdpm/`, and are continuously verified by `T1–T93`.

---

## 1. Shared base types and error code specification

### 1.1 `GdpmResult` unified return object (zero exception propagation)

Every core synchronous or asynchronous function that can fail returns `GdpmResult` (see [Architecture Overview §3.1](./architecture.md#31-unified-return-value-and-error-propagation-contract-gdpmresult)). Returning bare `null` or a bare `Error` enum is prohibited:

| Factory method / helper | Type signature | Description |
| --- | --- | --- |
| `GdpmResult.success(val: Variant, warns: Array[String] = [])` | `static -> GdpmResult` | Builds a success result (`ok = true`, `exit_code = 0`) |
| `GdpmResult.fail(code: String, exit: int, msg: String, ctx: Dictionary = {})` | `static -> GdpmResult` | Builds a failure result (`ok = false`) with a machine-readable error code and diagnostic context |
| `merge_warnings(other: GdpmResult)` | `-> void` | Propagates non-fatal warnings from downstream calls |

### 1.2 Canonical error code and CLI exit code mapping

| `error_code` (machine-readable) | Owning module | CLI exit code | Typical trigger |
| --- | --- | :---: | --- |
| `ERR_INVALID_ARGS` | `cli` | `2` | Unknown subcommand, invalid flag, or missing required argument |
| `ERR_MANIFEST_INVALID` | `manifest` | `2` | Invalid `godot.json` syntax, bad package name, path escape, or case collision |
| `ERR_LOCKFILE_UNSUPPORTED` | `lockfile` | `2` | `lockfile_version` newer than supported or corrupted structure |
| `ERR_SEMVER_CONFLICT` | `resolver` | `3` | Empty SemVer intersection for a package with no root `overrides` rule |
| `ERR_SOURCE_CONFLICT` | `resolver` | `3` | Same package ID referenced from different upstream repos or registries |
| `ERR_GODOT_VERSION_INCOMPATIBLE` | `resolver` | `3` | No candidate version matches the host Godot 4.7.2 version |
| `ERR_ENGINE_FLAVOR_MISMATCH` | `resolver` | `3` | Package requires `engine_flavor: "mono"` (or `"standard"`) that mismatches the host build |
| `ERR_REGISTRY_NOT_FOUND` | `registry` | `4` | Package name, repository, or requested tag/release returned HTTP 404 |
| `ERR_AUTH_REQUIRED` | `registry` | `4` | Private source returned HTTP 401/403 (non-rate-limit) without a valid token |
| `ERR_RATE_LIMITED` | `registry` | `4` | GitHub or upstream HTTP 403/429 rate limit exhausted after retries |
| `ERR_UPSTREAM_5XX` | `registry` | `4` | Upstream server error (including Asset Store Beta HTTP 500) |
| `ERR_NETWORK_TIMEOUT` | `registry` | `4` | Connection/read timeout or TLS certificate verification failure |
| `ERR_SCHEMA_INVALID` | `registry` | `4` | Response is not valid JSON (such as HTML/HTMX) or misses required fields |
| `ERR_UNSUPPORTED_OPERATION` | `registry` | `4` | Adapter lacks the capability (such as legacy AssetLib transitive deps or disabled experimental Asset Store) |
| `ERR_HASH_MISMATCH` | `installer`, `cas_store` | `5` | Archive or per-file SHA-256 mismatch (excluding tag recompression drift) |
| `ERR_ZIP_SECURITY_VIOLATION` | `installer` | `5` | Detected `..` traversal, zip bomb, archive case collision, or Windows reserved filename |
| `ERR_USER_REJECTED` | `installer`, `gdx_runner` | `5` | User declined review, non-TTY lacked `--yes`, or `executable_paths` rejected |
| `ERR_STORE_PERMISSION_UNSAFE` | `cas_store` | `5` | CAS directory is not restricted exclusively to the current user |
| `ERR_FS_IO_FAILED` | `cas_store`, `linker` | `6` | Disk full, permission denied, or cross-volume hardlink fallback explicitly disabled |
| `ERR_LOCAL_DEP_MISSING` | `installer` | `6` | Relative `source: "local"` path missing during `ci-install` |
| `ERR_SELF_UPDATE_IN_EDITOR` | `installer`, `editor_bridge` | `6` | Attempted to hot-upgrade or uninstall `gdpm` inside a running editor |
| `ERR_LOCKFILE_DRIFT` | `lockfile`, `installer` | `7` | Missing lockfile or `manifest_hash` mismatch under `ci-install` or `--frozen-lockfile` |
| `ERR_CANCELLED` | `installer`, `gdx_runner` | `130` | Received `SIGINT` or editor cancel button clicked |

---

## 2. Core data model (DTO) contracts

All DTOs extend `RefCounted` and expose deterministic `to_dict() -> Dictionary` and `from_dict(d: Dictionary) -> GdpmResult`. DTOs must never hold `Node` or `EditorInterface` references so they stay safe for background threads and offline unit tests:

| Model class | Core fields | Owning module |
| --- | --- | --- |
| `ManifestModel` | `schema_uri: String`, `name: String`, `version: String`, `godot_version: String`, `engine_flavor: String`, `runtime: String`, `install_root: String`, `cache_dir: String`, `store_dir: String`, `import_method: String`, `registries: Dictionary`, `dependencies: Dictionary[String, DepSpec]`, `dev_dependencies: Dictionary[String, DepSpec]`, `overrides: Dictionary`, `bin: Dictionary`, `requires_editor: bool`, `executable_paths: PackedStringArray`, `resource_pack: String` | `manifest` |
| `DepSpec` | `pkg_id: String`, `source: String`, `version_range: String`, `repo: String`, `registry: String`, `asset_id: String`, `store_url: String`, `subfolder: String`, `exclude: PackedStringArray`, `auto_enable: bool`, `local_path: String`, `link: bool`, `is_dev: bool` | `manifest` |
| `LockfileModel` | `lockfile_version: int`, `gdpm_version: String`, `godot_version_constraint: String`, `manifest_hash: String`, `root_dependencies: Dictionary`, `packages: Dictionary[String, LockedPackage]` | `lockfile` |
| `LockedPackage` | `pkg_id: String`, `version: String`, `dev: bool`, `source: String`, `resolved_from: Dictionary`, `download_url: String`, `archive_sha256: String`, `strip_single_root: bool`, `subfolder: String`, `exclude: PackedStringArray`, `executable_paths: PackedStringArray`, `dependencies: Dictionary`, `overridden: bool`, `auto_enable: bool`, `bin: Dictionary`, `requires_editor: bool`, `files: Dictionary[String, LockedFileMeta]` | `lockfile` |
| `LockedFileMeta` | `sha256: String`, `size: int`, `executable: bool` | `lockfile` |
| `ResolvedGraph` | `packages: Dictionary[String, ResolvedNode]`, `install_order: PackedStringArray`, `warnings: Array[String]` | `resolver` |
| `ReviewPlan` | `pkg_id: String`, `old_version: String`, `new_version: String`, `source_url: String`, `archive_sha256: String`, `link_mode: String`, `entries: Array[ReviewFileEntry]`, `risk_files: PackedStringArray`, `executable_paths: PackedStringArray`, `default_enable: bool` | `installer` |

---

## 3. Public method signature contracts for the 10 subsystems

> Convention: The 10 subsystems below define the shared behavioral contract for both **`libgdpm_core` (C++20 `gdpm::*Service`)** and the **pure GDScript fallback (`addons/gdpm/core/*.gd`)**. Error-code enums, exit-code maps, and Draft 2020-12 schemas come from SSOT metadata. Methods marked `[async]` are Godot 4 coroutines that callers must `await`. Methods marked `[thread-safe]` run safely on `WorkerThreadPool` or C++ thread pools and must not touch the `SceneTree`.

### 3.1 `manifest.gd` (manifest parsing and validation)

- `load_from_file(abs_path: String) -> GdpmResult`: Parses and validates `godot.json`, returning `ManifestModel`.
- `validate_manifest(model: ManifestModel, plugin_cfg_path: String = "") -> GdpmResult`: Enforces package ID format, path sandboxing, case-insensitive uniqueness, and optional `plugin.cfg` version match.
- `compute_manifest_hash(model: ManifestModel) -> String`: Canonicalizes resolution- and materialization-affecting fields in recursive key order and computes `sha256:...`.
- `save_to_file(abs_path: String, model: ManifestModel) -> GdpmResult`: Serializes deterministically with 2-space indent and LF endings, writes to `.tmp`, then atomically renames into place.

### 3.2 `lockfile.gd` (deterministic lockfile management)

- `load_from_file(abs_path: String) -> GdpmResult`: Checks `lockfile_version == 1` and returns `LockfileModel`.
- `verify_against_manifest(lock: LockfileModel, manifest: ManifestModel) -> GdpmResult`: Compares `manifest_hash` and returns `ERR_LOCKFILE_DRIFT` (exit code `7`) on mismatch.
- `save_to_file(abs_path: String, lock: LockfileModel) -> GdpmResult`: Serializes with `JSON.stringify(d, "  ", true)`, recursive key sort, single trailing LF, and atomic rename.

### 3.3 `resolver.gd` (flat SemVer and source-conflict solver)

- `parse_semver(ver_str: String) -> GdpmResult` `[thread-safe]`: Parses into integer `(major, minor, patch, prerelease)`.
- `parse_range(range_str: String) -> GdpmResult` `[thread-safe]`: Parses `^`, `~`, `>=`, and `||` into interval unions.
- `intersect_ranges(a: Variant, b: Variant) -> Variant` `[thread-safe]`: Computes interval intersection in O(1) integer math.
- `resolve(manifest: ManifestModel, existing_lock: LockfileModel, registry_router: Object, opts: Dictionary) -> GdpmResult` `[async]`: Enforces source consistency, Top-1 lazy prefetch, MRV heuristics, and memoized conflict backtracking to produce a flat `ResolvedGraph`.

### 3.4 `registry_adapter.gd` and multi-registry router (`registry`)

- Base adapter contract (see [Multi-Registry Adapters §2.1](./registries.md#21-core-method-interface-contract-approved-spec)): `list_versions`, `fetch_version_manifest`, `resolve_download`, and `search` all return `GdpmResult` `[async]`.
- `HttpPoolClient.request_json(url: String, headers: PackedStringArray, cache_opts: Dictionary) -> GdpmResult` `[async]`: Provides singleflight deduplication, ETag/304 caching, binary `.bin` mirror (`allow_objects = false`), and exponential backoff retries.
- `HttpPoolClient.download_file(url: String, dest_abs_path: String, headers: PackedStringArray) -> GdpmResult` `[async]`: Streams directly to disk. Authenticated requests force `max_redirects = 0`, follow redirects manually, and strip `Authorization` and `Cookie` headers on cross-host hops.

### 3.5 `cas_store.gd` (volume-sharded SHA-256 CAS)

- `resolve_store_root(project_root: String, explicit_store_dir: String) -> GdpmResult`: Evaluates explicit override, OS default volume probe, same-volume `.gdpm-store`, and `.godot_pm/store` fallback in order.
- `acquire_lock(store_root: String, timeout_ms: int = 10000) -> GdpmResult` and `release_lock(lock_handle: Variant) -> void`: Manage the cross-process `<store>/.lock` exclusive lock with stale-lock reclamation.
- `check_blobs_present(store_root: String, files_map: Dictionary) -> Dictionary`: Checks `files/<h[0:2]>/<h[2:]>` existence and byte size in batch to support zero-download CAS short-circuiting.
- `ingest_archive_parallel(store_root: String, zip_path: String, extraction_cfg: Dictionary) -> GdpmResult`: Runs ZIP safety audit on the main thread, extracts in parallel via `WorkerThreadPool.add_group_task()` (capped at `min(CPU, 8)`), hashes atomically with native `HASH_SHA256`, and marks files read-only in one batch.
- `register_project_refs(store_root: String, project_root: String, lockfile_sha256: String, hashes: PackedStringArray, trees: PackedStringArray) -> GdpmResult`: Atomically writes `<store>/projects/<proj_hash>.json`.
- `status(store_root: String) -> GdpmResult`, `verify(store_root: String, opts: Dictionary) -> GdpmResult`, and `prune(store_root: String, opts: Dictionary) -> GdpmResult`: Maintenance trio (`verify` supports `--fast` and multi-core hashing; `prune` locks, aggregates `projects/*.json`, enforces a 10-minute active-write grace window, and reclaims orphaned `trees/`).

### 3.6 `linker.gd` (cross-platform batch materialization and `is_link()` guard)

- `probe_capabilities(store_root: String, project_root: String) -> Dictionary`: Runs 0-byte probes to detect `{ can_reflink, can_hardlink, can_symlink, can_junction }`.
- `materialize_batch(store_root: String, target_staging_dir: String, files_map: Dictionary, method: String, tree_sha256: String = "") -> GdpmResult`: Prefers atomic `trees/<tree_sha256>/` plus `cp -c -R` on APFS; uses a single `-EncodedCommand` UTF-8 PowerShell `New-Item -ItemType HardLink` batch on Windows (falling back to chunked `cmd /c` if restricted); uses a single `/bin/sh` response-file batch on POSIX.
- `create_dir_link(link_path: String, target_path: String) -> GdpmResult`: Prefers `cmd /c mklink /J` on Windows and `DirAccess.create_link()` on POSIX.
- `safe_remove_path(abs_path: String, allowed_root: String, cas_store_root: String = "") -> GdpmResult`: Calls `DirAccess.is_link()` first (prevents #185). On Windows, restores `+R` on the CAS blob after removing a read-only hardlink.

### 3.7 `installer.gd` (transaction orchestrator)

- `plan_install(project_root: String, opts: Dictionary) -> GdpmResult` `[async]`: Runs state-stamp short-circuit checks, dependency solving, and review-plan construction (returns `Array[ReviewPlan]` without mutating `res://addons/`).
- `execute_install(project_root: String, plans: Array[ReviewPlan], opts: Dictionary) -> GdpmResult` `[async]`: Runs download or CAS zero-download hit, parallel staging materialization, old-plugin disable, atomic swap (rolls back backup on failure), coalesced single reload, and updates `install-state.json` and `godot-lock.json`.
- `eject_package(project_root: String, pkg_id: String, force: bool) -> GdpmResult`: Replaces a hardlink or symlink with an independent writable copy and records it in `.godot_pm/ejected.json`.
- `export_prepare(project_root: String, opts: Dictionary) -> GdpmResult`: Audits `.gdextension` symlinks (#109075) and case consistency (#119526) with `--dereference` and `--restore` support.
- `pack_addon(addon_root: String, opts: Dictionary) -> GdpmResult`: Validates `plugin.cfg`, `.uid`, `.import`, and `executable_paths`, then writes a ZIP archive and two-layer SHA-256 manifest.

### 3.8 `editor_bridge.gd` (safe editor bridge)

- `is_editor_runtime() -> bool`: **Single source of truth** returning `Engine.is_editor_hint()` (never `Engine.has_singleton("EditorInterface")`).
- `disable_plugins_before_swap(pkg_ids: PackedStringArray) -> Dictionary`: Records current enable states and disables target plugins safely.
- `sync_filesystem_coalesced(changed_paths: PackedStringArray, requires_full_scan: bool) -> GdpmResult` `[async]`: Routes asset-only updates to `update_file()` and `reimport_files()`. Routes new packages or scripts through `while fs.is_scanning()`, then `fs.scan()`, then `await fs.filesystem_changed` (avoids #83).
- `apply_plugin_enable_state(project_root: String, enable_map: Dictionary) -> GdpmResult`: Calls `set_plugin_enabled()` inside the editor. In headless mode, merges `[editor_plugins]` into `project.godot` only when `.godot/` already exists (never writes projects without `.godot/` or `override.cfg`).

### 3.9 `gdx_runner.gd` (ephemeral tool runner)

- `resolve_tool(tool_spec: String, project_root: String, opts: Dictionary) -> GdpmResult` `[async]`: Runs the Tier 1 to Tier 2 to Tier 3 lookup chain and returns a prepared descriptor.
- `run_tool(prepared: Dictionary, tool_args: PackedStringArray, callbacks: Dictionary) -> GdpmResult` `[async]`: Detects Windows `*_console.exe`, runs non-blockingly via `OS.execute_with_pipe()` and a reader `Thread`, injects `GDPM_TOOL_ROOT` and `GDPM_TOOL_DEPS_DIR`, and handles `cancel(run_id)` via `OS.kill(pid)` plus temp cleanup.

### 3.10 `cli.gd` (headless `SceneTree` entry point)

- `_initialize() -> void`: Parses `OS.get_cmdline_user_args()` (never `OS.get_cmdline_args()`), routes to core commands (including `validate`, `schema`, `mcp`, `--dry-run`, `--fields`, and `--limit`), prints either a single `--json` envelope or human-readable output, and calls `quit(res.exit_code)`.

---

## 4. Multi-runtime C ABI and 11-target language binding contracts

To guarantee **byte-level behavioral parity** across all 11 entry points with zero duplicated logic, every native, container, and language binding calls `libgdpm_core` through the versioned C ABI (`core_cpp/include/gdpm_c_api.h`) or the static runtime-free binary:

### 4.1 Stable C ABI contract (`gdpm_c_api.h`)

- **ABI version negotiation:** Exposes `uint32_t gdpm_abi_version(void)` (fixed at `1` for v1). Bindings verify the major version at load time.
- **Opaque handle and thread safety:** Manages context lifetime via `gdpm_ctx_t* gdpm_ctx_create(const char* config_json)` and `void gdpm_ctx_destroy(gdpm_ctx_t*)`. Each context owns its HTTP pool and thread pool and can release or invoke callbacks safely across threads.
- **Unified JSON envelope exchange and batching:** Commands invoke `gdpm_result_t gdpm_exec_command(gdpm_ctx_t* ctx, const char* req_json, gdpm_progress_cb progress_cb, void* user_data)`, returning `exit_code` (`0`–`7` or `130`) and a standard `--json` envelope freed via `void gdpm_result_free(gdpm_result_t*)`. This avoids cross-language struct alignment bugs and ownership leaks. High-frequency reads (such as search pagination and status summaries) return a batch slice in one call instead of looping across the FFI boundary.

### 4.2 11-target binding and runtime responsibilities

| Entry point / binding | Integration layer | Concurrency and lifetime rules | Fallbacks and specific capabilities |
| --- | --- | --- | --- |
| **1. Runtime-free C++ CLI** | Statically links `libgdpm_core` | Native C++20 thread pool and OS syscalls (`openat`, `clonefile`, `CreateHardLinkW`, `DeviceIoControl`) | Zero external runtime; optional `GDPM_LIBGODOT_PATH` enables `libgodot` |
| **2. Godot C++ GDExtension** | `godot-cpp` exposes `GdpmCore` (`RefCounted`) | Background C++ thread performs I/O; emits `progress` and `completed` via `call_deferred` | `plugin.gd` falls back to pure GDScript when the platform binary is missing |
| **3. `libgodot` embedded host** | Loads `libgodot` on demand via `dlopen` or `LoadLibraryW` | **Strict single-use lifetime:** one create, run, destroy cycle per OS process to avoid static-state bleed. Multi-project runs or `requires_editor: true` use subprocess isolation | Falls back transparently to external `godot --headless` when `libgodot` is unset |
| **4. C# (`Godot_mono`)** | Uses GDExtension `GdpmCore` in editor; P/Invokes `gdpm_c_api.h` in standalone .NET | Wrapped as `Task<GdpmResult>` with `CancellationToken` | Coordinates with `MonoCsprojSync` to check `engine_flavor: "mono"` and trigger `.csproj` reload |
| **5. Rust binding (`bindings/rust/`)** | Manual C ABI wrapper (`src/lib.rs` and `build.rs`) | RAII `ResultGuard` frees `gdpm_result_t`; full RFC 8259 escaping | Dynamically links `libgdpm_core` C ABI |
| **6. Node.js binding (`bindings/nodejs/`)** | ESM CLI bridge (`index.mjs`) | Calls `gdpm --json` via `execFile` (32 MiB buffer and `AbortSignal`) | Inserts args safely before `--`; provides `planAndApply()` |
| **7. Python binding (`bindings/python/`)** | `ctypes` binding (`gdpm/__init__.py`) | `RLock` lifetime guard and callback exception isolation | Native Python API, `plan_and_apply()`, and progress callbacks |
| **8. Golang (`bindings/go/`)** | Dual build tags: `cgo` calls `gdpm_c_api.h`; `CGO_ENABLED=0` compiles a `!cgo` stub returning structured `ERR_UNSUPPORTED_OPERATION` | Mutex plus `WaitGroup` prevents races between `Close()` and cancellation goroutines | Supports `context.Context` cancellation |
| **9. WASM (Web / WASI)** | Emscripten JS Promise export or WASI Preview 2 WIT interface | Web runs strictly in a Dedicated Web Worker using **OPFS `createSyncAccessHandle`** (falling back to batched IndexedDB transactions) with SIMD128 | Forces `import_method = "copy"` and disables host link primitives |
| **10. Docker / OCI images** | Non-root multi-stage builds (`debian:bookworm-slim` and Godot 4.7.2 headless CI variant) | Runs as non-root (`UID/GID 10001`) with shared CAS volume mount | Hits hardlink or reflink on same volume; degrades to `copy` across layers; supports containerized `gdpm mcp --read-only` |
| **11. Pure GDScript fallback** | Implements all 10 module contracts from §3 directly | `WorkerThreadPool.add_group_task()` plus dual `HTTPRequest` pool | Zero native binary dependency; matches C ABI lockfiles and `--json` envelopes byte for byte |
