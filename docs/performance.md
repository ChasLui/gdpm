# Performance engineering and hot-path optimization

> This document belongs to the **`gdpm` & `gdx` (Godot 4.7.2 package manager)** architecture design docs. Back to overview: [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [简体中文](./zh-CN/performance.md)
> Related docs: [System Architecture](./architecture.md) · [Manifests and Resolution](./manifests-and-resolution.md) · [Storage and Linking](./storage-and-linking.md) · [Multi-Registry Adapters](./registries.md) · [`gdx` Runner](./gdx-runner.md) · [CLI and CI/CD](./cli-and-ci.md) · [Security and Roadmap](./security-and-roadmap.md)

This document defines hot-path performance design and engineering budgets for `gdpm` and `gdx` across the **one-core, eleven-target dual track (C++20 native core plus pure Godot 4.7.2 GDScript fallback)**. Every optimization preserves security boundaries and determinism invariants: two-layer SHA-256 verification, ZIP traversal guards, `DirAccess.is_link()` guards, cross-process locking, and `godot-ai` #83 class-cache refresh ordering.

---

## 1. End-to-end performance budgets and enforced gates

CI enforces the core hot-path budgets through `T20`: `BM-01` hot install `<= 50 ms` and `BM-02` CAS tree clone `<= 80 ms`. The remaining rows represent design targets for a medium Godot 4.7.2 project (15 dependencies, ~2,500 files, ~180 MB of assets), not guaranteed speedup ratios:

| Scenario | Serial baseline | Pure GDScript target | C++20 native target / gate | Key optimization |
| --- | --- | --- | --- | --- |
| **Hot install / repeat `install` (no changes)** | Seconds | Tens of ms | **`BM-01 <= 50 ms` (`T20` enforced)** | `install-state.json` stamp + O(1) stat short-circuit; no Godot cold start for C++ binary |
| **Warm full materialization (CI CAS hit)** | Tens of seconds | Sub-second | **`BM-02 <= 80 ms` (`T20` enforced)** | **Zero-download CAS hit** + direct C++ `clonefile()`, `FICLONE`, or `CreateHardLinkW` (no child processes) |
| **Cold install (extract + hash + CAS ingest)** | Tens of seconds | Under 1 s (CPU-bound) | Sub-second (excluding network) | Streaming `zlib` extraction and `sha256` hashing; batched permission updates |
| **Static index and CAS metadata load** | Sub-second to seconds | Tens of ms | Milliseconds | Per-project `projects/<hash>.json` shards cut lock hold time and avoid full rewrites |
| **Multi-package editor hot reload** | Tens of seconds | Depends on project assets | Depends on project assets | Coalesce multiple packages into **one `EditorFileSystem.scan()`**; asset-only edits use `update_file()` + `reimport_files()` |
| **`store verify` (large store)** | Tens of seconds | `--fast` checks metadata only | `--fast` checks existence, `size`, permissions | `--fast` metadata audit; full mode streams SHA-256 per file |
| **`gdx` warm cache launch** | Double process launch | Single process to target script | Single process to target script | Thin-shell `fast_index.tsv` skips outer `cli.gd` spawn |

---

## 2. Eight hot-path optimization specifications

### 2.1 State-stamp short-circuit: O(1) hot-install skip (`install-state.json`)

During repeated local `gdpm install` runs (branch switches, pre-flight checks), most dependencies have not changed.

- **Recorded state**: After materialization and `EditorFileSystem` sync succeed, write Git-ignored `.godot_pm/install-state.json` containing:
  - `lockfile_manifest_hash` and `lockfile_sha256`;
  - each materialized package's `version`, `import_method`, `extraction_digest`, `file_count`, `total_bytes`, and per-file `(size, mtime_ns, file_id)` entries (C++ records nanosecond `mtime_ns` and POSIX `st_ino` or Windows FileIndex; GDScript records microsecond/second `mtime` to reduce same-second timestamp collisions).
- **Short-circuit conditions**: On the next `install`, check four preconditions: (1) the package is absent from `.godot_pm/ejected.json` (if ejected, log `SKIP (ejected)` and never overwrite local edits); (2) the **effective `import_method`** (including CLI `--import-method`) matches the stamp; (3) the dependency is not `source: "local"` (local packages also check `godot.json` `mtime`/`sha256` to catch new transitive deps); (4) `res://addons/<pkg>/` exists and every managed file matches `size` and `mtime_sec` in `install-state.json`. When all four pass, **skip network, extraction, CAS ingestion, materialization, and scanning**.
- **Correctness guards:**
  - Any missing file, changed `size`/`mtime_sec`, changed `import_method`, changed lockfile, or `--force`/`--verify` flag falls back to full SHA-256 verification and Staging plus Swap.
  - `ci-install` enables skipping only on reused runners that already contain a verified `addons/` tree; clean CI workspaces take the Section 2.2 zero-download path.

### 2.2 Zero-download full CAS hits and parallel ingestion (`WorkerThreadPool`)

1. **Zero-download fast path**:
   - When `godot-lock.json` contains a complete `files.*.sha256` map for a package, verify concurrently that every file already exists at `<store>/files/<h[0:2]>/<h[2:]>` with matching size before opening any HTTPS download.
   - **On a 100% hit, skip HTTPS download and ZIP extraction completely** and jump straight to batch materialization. CI cache hits and branch switches drop tens of seconds of transfer and unpack to 0 ms.
2. **Multi-instance `ZIPReader` parallel extraction and native C++ hashing**:
   - One `ZIPReader` instance is not thread-safe, but **independent `ZIPReader` handles opened per worker thread on the same read-only archive are safe**.
   - On cache misses, the main thread reads the entry list and runs traversal, Zip Bomb, case-collision, and `exclude` checks. It then splits entries by balanced byte size across **`min(OS.get_processor_count(), 8)` coarse shards** (avoiding one-task-per-file scheduling overhead), runs `WorkerThreadPool.add_group_task()`, and calls `wait_for_group_task_completion()` before exiting the phase:
     - Each worker extracts its shard through its own read-only `ZIPReader`, hashes with native C++ `HashingContext.HASH_SHA256` (mbedTLS), writes `<store>/tmp/<nonce>`, and atomically renames into `files/`.
     - Files over `16 MiB` stream through chunked `HashingContext.update()` calls to bound peak memory.
3. **Batched permission updates (eliminate N `chmod`/`attrib` spawns)**:
   - Never invoke `OS.execute("chmod", ...)` or `OS.execute("attrib", ...)` per CAS file.
   - Collect all newly ingested file paths and apply permissions in **one batched call** (chunked `chmod 0444` or `xargs` on POSIX; folded into the PowerShell batch on Windows), cutting 500 spawns down to **1**.

### 2.3 Cross-platform batch materialization without process storms

On a 2,000-file project, per-file subprocess spawning is the largest install bottleneck on Windows and macOS. The materializer enforces cross-platform batching and runs independent package staging directories in parallel on `WorkerThreadPool`:

| Platform and filesystem | Batch protocol (zero per-file spawns) | Safety and boundary guarantees |
| --- | --- | --- |
| **macOS APFS** | **Tree clone first**: for packages with `>= 32` files, assemble `<store>/tmp/tree_<nonce>/` and atomically rename to `<store>/trees/<tree_sha256>/` (never exposing partial trees to readers), then clone with **one `cp -c -R`** call. Smaller packages batch `cp -c` via one `/bin/sh` response file | `trees/<tree_sha256>/` holds immutable source files only, never `.import` or `.uid`; `projects/<hash>.json` records `referenced_trees` so `store prune` collects orphans |
| **Linux Btrfs / XFS** | Prefer atomic same-volume `cp --reflink=always -r`; otherwise run one `/bin/sh` response file calling `cp --reflink=always` | Same isolation; failed cross-subvolume probes fall back to batched `ln` or `copy` |
| **Linux ext4 / POSIX hardlinks** | Pre-create deduplicated parent directories in GDScript, then run one `/bin/sh` reading a response file to invoke `ln` | NUL-delimited or strictly single-quoted response files prevent space and shell-injection bugs |
| **Windows NTFS hardlinks** | **Never call `cmd /c mklink /H` per file.** Pre-create parent directories in GDScript, write `(src, dst)` pairs to a UTF-8 response file, and invoke one `powershell.exe -NoProfile -NonInteractive -EncodedCommand <base64>` using `[IO.File]::ReadAllLines($f, [Text.Encoding]::UTF8)` (avoids PowerShell 5.1 ANSI/GBK garbling and `.ps1` execution policy blocks) to run `New-Item -ItemType HardLink` and mark new CAS files `ReadOnly`. If policy blocks PowerShell, fall back to chunked `cmd /c` (`< 6000` chars per batch) | No admin or Developer Mode required; handles UTF-8 non-ASCII and spaced paths; bypasses the 8191-char `cmd.exe` limit; catches NTFS 1024-link overflow per file and falls back to `[IO.File]::Copy()` without aborting the batch |

### 2.4 CAS index hot/cold separation and `store_var(..., false)` binary cache

Once a global CAS reaches tens of thousands of objects and dozens of projects, parsing and rewriting one monolithic `index.json` on every install becomes a bottleneck.

1. **Per-project reference shards (no global write contention):**
   - Split `projects` out of `index.json` into `<store>/projects/<project_root_sha256>.json` (a few KB per project).
   - Normal `install`, `ci-install`, and `add` runs atomically write only the current project's file (`<hash>.json.<pid>.tmp` -> `rename`), **skipping full global index parse/rewrite** and shrinking `<store>/.lock` hold time to milliseconds.
   - `store prune` and `store status` aggregate `<store>/projects/*.json` under the lock to compute reachability.
2. **Godot native C++ binary read-only cache (`FileAccess.store_var`):**
   - Keep JSON as the readable source of truth for registry metadata caches (`.godot_pm/cache/registry/*.json`) and CAS summaries, paired with sibling `*.bin` mirrors.
   - Write with `file.store_var(payload, false)` and read with `file.get_var(false)`, **forcing `allow_objects = false`**. Restricting payloads to plain data (`Dictionary`, `Array`, `String`, `int`, `float`, `bool`, `PackedByteArray`) eliminates object-deserialization attacks and loads **10x to 30x faster** than `JSON.parse_string()`.
   - Each `.bin` header embeds `cache_schema_version`, `godot_engine_version`, and `source_sha256`. Any mismatch discards the mirror and rebuilds from JSON automatically.

### 2.5 Network concurrency decoupling, singleflight deduplication, and lazy solving

1. **Dual-queue `HTTPRequest` pool (8 connections default):**
   - Schedule small metadata requests (JSON indexes, GitHub API, raw `godot.json`) separately from large ZIP downloads (for example 6 metadata slots plus 4 download slots, governed by `max_concurrency` in `.gdpmrc`) so one 200 MB asset pack never blocks graph discovery.
2. **In-flight singleflight deduplication:**
   - Within one resolution session, concurrent metadata requests for the same canonical URL attach to one in-flight promise or signal with zero duplicate round trips.
3. **Lazy manifest fetching and PubGrub/uv-inspired solver:**
   - **Integer-encoded SemVer**: Parse version strings once on enqueue so interval intersection runs as O(1) integer comparisons.
   - **Top-1 lazy prefetch**: Filter `list_versions` by host `godot_version` and fetch `godot.json` **only for the top-ranked candidate**. Fetch older candidates only when backtracking from a conflict.
   - **MRV heuristic and conflict memoization**: Expand packages with the fewest remaining values first and cache proven-infeasible `(pkg_a@v1, pkg_b@v2)` pairs to prevent exponential backtracking on diamond graphs.

### 2.6 Coalesced editor hot reload and targeted refresh

Full `EditorFileSystem.scan()` runs on large Godot projects can take 10 to 30 seconds.

- **Coalesced single scan**: Whether installing 20 packages or running a batch `update`, execute **one** `not fs.is_scanning()` -> `fs.scan()` -> `await fs.filesystem_changed` cycle after all Staging plus Swap steps finish (preserving the `godot-ai` #83 ordering).
- **Targeted asset-only refresh**: When changes touch only existing non-script assets (no added/removed directories and no `.gd` `class_name` or `plugin.cfg` changes), call `fs.update_file(path)` and `fs.reimport_files(paths)` instead of a full tree scan.

### 2.7 `gdx` warm-cache single-process launch (skipping double cold starts)

Running a `gdx` tool through a shell wrapper that starts Godot for `cli.gd` and then spawns a second Godot process for the tool pays double engine startup cost.

- **Fast route table (`gdpm_dlx/fast_index.tsv`)**: After materializing and verifying a remote tool, atomically update `fast_index.tsv` via `.tmp.<pid>` + `rename` with `<tool>@<ver> \t <abs_entry.gd> \t <tool_root> \t <deps_dir> \t <mode> \t <expires_epoch> \t <requires_editor>`.
- **Single-process fast launch (preserving Tier 1 local priority and env vars)**: Re-running `gdx <tool>@<ver> <args>` takes the direct path only when: (1) `--no-cache` is absent; (2) when `@ver` is omitted (non-`dlx`), no local `bin` with the same name exists under `addons/` (preserving Tier 1 local priority); (3) `fast_index.tsv` has an unexpired entry with `requires_editor == false`, `<abs_entry.gd>` exists, and any declared `<deps_dir>` exists. The wrapper exports `GDPM_TOOL_ROOT` and `GDPM_TOOL_DEPS_DIR` and invokes:

  ```bash
  GDPM_TOOL_ROOT=<tool_root> GDPM_TOOL_DEPS_DIR=<deps_dir> godot --headless --path <cwd> --script <abs_entry.gd> -- <args>
  ```

  This skips the outer `cli.gd` launch completely. All other cases fall back to `cli.gd`'s full three-tier resolution.

### 2.8 Parallel `store verify` and `--fast` audit

- **`store verify --fast`**: Checks only file existence, `size`, and permission bits, scanning 50,000 objects in tens to hundreds of milliseconds.
- **`store verify` (full check)**: The current C++ core uses its zero-dependency built-in streaming SHA-256 implementation for per-file verification (`--fast` checks existence and `size` only). Hardware SHA-NI and multi-threaded scheduling are optional future work not enabled in the current source.

### 2.9 C++20 native core (`libgdpm_core`) current implementation and future work

`core_cpp/` keeps zero vendored third-party dependencies, linking only system `zlib`, `libcurl`, and `dl` to preserve small security boundaries, determinism, and maintainability:

1. **Currently implemented:**
   - Strict RFC 8259 JSON parser (`json_util.hpp`), built-in streaming SHA-256 (`sha256.hpp`), streaming 64 KiB `zlib` extraction with Zip Bomb guards (`zip_guard.hpp`), `libcurl` connection reuse and retry backoff (`http_client.hpp`), and direct POSIX `clonefile`/`FICLONE`/hardlink plus Windows `CreateHardLinkW` calls (`cas_linker.hpp`).
   - `CMakeLists.txt` compiles one hidden-visibility `OBJECT` library (`gdpm_core_obj`) to avoid recompiling sources per target.
2. **Optional future work (not yet enabled):**
   - Adopting `simdjson`, `libdeflate`, hardware SHA-NI, HTTP Range central-directory prefetch, or immutable `mmap` binary indexes requires equivalent fuzzing and benchmark validation first.

### 2.10 `libgodot` in-process hosting, WASM (OPFS), Go, and Docker optimizations

- **`libgodot` in-process hosting**: C++, Rust, Go, Python, Node.js, and C# hosts dynamically load `libgodot` to run asset pre-import and Mode 1 `gdx` scripts with zero child processes. **Strict single-cycle limit**: allow only one `libgodot` create-run-destroy cycle per OS process lifetime to avoid leaking global C++ static state. Multi-project runs and `requires_editor: true` Mode 3 tools still use isolated short-lived subprocesses.
- **WASM (Web editor / WASI) and Go (`cgo`/`wazero`)**: Browsers run strictly inside a Dedicated Web Worker with WASM SIMD128 and `WebAssembly.instantiateStreaming`. File writes prefer **OPFS `FileSystemSyncAccessHandle`** (50x to 100x faster than per-file async IndexedDB transactions), falling back to single-transaction batched IndexedDB writes when OPFS is absent. Go `cgo` matches C++ speed; non-CGO builds cache compiled `gdpm.wasm` modules in `wazero` to skip repeated JIT compilation (using safe `copy`).
- **Docker / OCI container volumes**: In BuildKit or Kubernetes CI, mounting the CAS volume and workspace on the same backing filesystem hits hardlinks or reflinks directly. Across mount points or OverlayFS copy-up boundaries, `gdpm` falls back to multi-threaded `copy` to prevent implicit cross-layer write amplification.

---

## 3. Performance and correctness guardrails (zero-compromise checklist)

These guardrails ensure no optimization introduces races, weakened security, or cross-platform bugs:

| Optimization | Potential risk | Mandatory correctness guard |
| --- | --- | --- |
| `install-state.json` hot short-circuit | Local tampering, overwritten `eject`, ignored `--import-method` switch, new `local` transitive deps | Check `ejected.json`, effective `import_method`, `local` `godot.json` digest, and every file's `size` + `mtime_sec`; `--verify` / `--force` always force full check |
| Zero-download full CAS hit | Shared store file corrupted externally | Check existence and `size`; keep CAS `0700` and files `0444`/read-only; untrusted shared runners can pass `ci-install --verify-store` to re-hash everything |
| `WorkerThreadPool` parallel extract | Non-thread-safe `ZIPReader`, starved editor thread, or leaked tasks | Shard by `min(CPU, 8)` with one read-only `ZIPReader` per worker and mandatory `wait_for_group_task_completion()`; workers never touch `EditorInterface` |
| `store_var` / `mmap` binary cache | Object deserialization exploit, `SIGBUS` from in-place truncation, or version drift | `store_var` enforces `allow_objects = false`; `*.mmap` writes to a temp file and atomically renames (never truncates mapped inodes); verify version and `source_sha256`, rebuilding from JSON on mismatch |
| HTTP Range ZIP prefetch | Missing Range support, skipped verification, or split-view poisoning | Use prefetch only on `206 Partial Content` (reuse full stream on `200 OK`); after full download, verify extracted `godot.json` matches prefetched digest and never skip archive or file SHA-256 checks |
| APFS `clonefile` / `cp -c -R` tree clone | Reading half-built trees, `.import`/`.uid` leaks, or orphaned `trees/` | Build in `tmp/tree_<nonce>` and atomically rename into `trees/`; exclude `.import`/`.uid`; record `referenced_trees` in `projects/<hash>.json` for `store prune` |
| Windows batch hardlinks and async cleanup | PowerShell 5.1 encoding bugs, NTFS 1024-link cap, lingering CLI threads | C++ calls `CreateHardLinkW`; GDScript uses `-EncodedCommand` with UTF-8 reads (falling back to `Copy` past 1024 links); CLI joins cleanup threads before exit, and only the long-lived editor deletes asynchronously |
| `libgodot` host and WASM OPFS | Residual global C++ state across runs, or calling `createSyncAccessHandle` on main thread | Limit `libgodot` to one create-run-destroy cycle per process (multi-run and `requires_editor: true` use subprocesses); run WASM inside a Dedicated Web Worker with batched IndexedDB fallback |
| `gdx` direct single-process launch | Corrupted `fast_index.tsv`, skipped security prompts, or missing `deps_dir` | Update `fast_index.tsv` via `.tmp.<pid>` atomic rename; verify no local collision, entry and `deps_dir` exist, entry is unexpired, and `requires_editor == false`; export `GDPM_TOOL_ROOT` and `GDPM_TOOL_DEPS_DIR` first |
