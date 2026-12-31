# Testing Strategy, Cross-Platform Verification, and Performance Benchmark Matrix

> This document is part of the **`gdpm` and `gdx` (Godot 4.7.2 package management)** architecture specification. Back to [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [简体中文](./zh-CN/testing-and-verification.md).
> Related docs: [Architecture](./architecture.md) · [Manifests and Resolution](./manifests-and-resolution.md) · [CAS Storage and Linking](./storage-and-linking.md) · [Multi-Registry Adapters](./registries.md) · [`gdx` Runner](./gdx-runner.md) · [CLI and CI/CD Specification](./cli-and-ci.md) · [Security Boundaries and Roadmap](./security-and-roadmap.md) · [Performance Architecture](./performance.md) · [Core Module Contracts](./module-contracts.md)

This specification defines the layered test suite, security and fault-injection test cases, cross-platform operating system matrix, and performance regression benchmarks for `gdpm` and `gdx` (verified continuously by `scripts/verify_local.py` and `T1–T93` in `tests/`). The suite covers native C++20 unit tests and benchmarks, an 11-target cross-runtime conformance suite, and headless Godot 4.7.2 end-to-end tests (`godot --headless --script ...`). Every tier runs automatically offline locally or in standard CI.

---

## 1. Four-Layer Test Pyramid and Execution Cadence

| Test layer | Scope | External network | When it runs | Target duration |
| --- | --- | :---: | --- | --- |
| **L1: Pure logic unit tests** | `manifest`, `lockfile`, `resolver` (SemVer, MRV, conflict memoization), path normalization, `GdpmResult`, and CLI argument parsing | None | Every local save and PR | `< 2 s` |
| **L2: Local filesystem and mock HTTP integration tests** | `cas_store` (parallel ingest, cross-process lock, sharded index, GC), `linker` (Reflink, Hardlink, Junction, `is_link()` guard), `installer` (Staging+Swap rollback), `registry` (local mock HTTP for 304, 429, 500, and cross-host 302 redirects) | `127.0.0.1` mock only | Every PR (three-OS matrix) | `< 20 s` |
| **L3: Godot 4.7.2 end-to-end and editor integration tests** | Two-step headless CI (`ci-install` + `--import`), hot reload for `class_name` plugins (#83), three `gdx` isolation modes and `--` pass-through (#114461), `export-prepare` dereferencing (#109075, #119526) | Optional offline fixtures or controlled test repos | Before merge to `main` and release | `< 90 s` |
| **L4: Performance benchmark regressions** | Hot-install short-circuit, zero-download CAS materialization, parallel archive extraction and ingest, `store verify`, `gdx` single-process fast path | None (local fixture archives) | Weekly schedule and performance PR gates | `< 60 s` |

---

## 2. Mandatory Security and Fault-Injection Matrix (Verification and Chaos Matrix)

Each test case below is a mandatory release-blocking gate in its assigned phase. Any single failure blocks merging:

| Case ID | Scenario | Test setup | Expected behavior and hard assertions | Phase |
| --- | --- | --- | --- | :---: |
| **SEC-01** | Archive path traversal | Archive contains parent-directory segments, absolute prefixes, or drive-letter paths | Block before extraction, return `ERR_ZIP_SECURITY_VIOLATION` (exit code `5`), and write zero files outside the target directory | Phase 1 |
| **SEC-02** | Decompressed size and entry limits | Archive exceeds per-file size, total decompressed size, or entry count limits | Reject with exit code `5` and keep peak process memory bounded without OOM | Phase 1 |
| **SEC-03** | Archive case collisions and reserved names | Archive contains paths that differ only by letter case, or Windows reserved device names | Reject before writing on all three platforms (exit code `5`) and never silently overwrite on case-insensitive disks | Phase 1 |
| **SEC-04** | Archive SHA-256 mismatch vs. tag recompression drift | (a) Flip 1 byte in a Release Asset; (b) recompress a Tag Archive with identical contents and matching `commit_sha` | (a) Return `ERR_HASH_MISMATCH` (exit code `5`); (b) verify every `files.*.sha256` matches 100%, log `WARN`, and allow the build | Phase 1 |
| **SEC-05** | Auth header stripping on cross-host 302 redirect | Local mock HTTP server returns `302` redirecting to another local port (different host) | Assert the redirected request omits both `Authorization` and `Cookie` headers | Phase 1 |
| **SEC-06** | Reparse-point deletion guard (`godot-ai` #185) | Place a sentinel file in a local source directory, mount it at `res://addons/local_pkg` via Windows `mklink /J` or a POSIX symlink, then run `remove` or upgrade | Remove only the link node itself and keep every sentinel file in the source directory 100% intact | Phase 2 |
| **SEC-07** | Nested link traversal guard | Place a link pointing to an external sentinel directory inside a real directory `res://addons/pkg/sub/`, then uninstall | Recursive cleanup hits the second `DirAccess.is_link()` guard before entering `sub/` and leaves the external sentinel directory untouched | Phase 2 |
| **SEC-08** | Hardlink read-only protection and Windows restore | Attempt to write a hardlinked file; on Windows, uninstall project A's hardlink and inspect project B and the CAS object | Reject the write; after uninstalling project A on Windows, keep the `+R` read-only attribute on both the CAS object and project B's hardlink | Phase 2 |
| **SEC-09** | `store_var` binary cache safety and version mismatch | (a) Write non-data payloads to a `.bin` cache; (b) alter `engine_version` or `source_sha256` in its header | `get_var(false)` rejects parsing and falls back safely to rebuilding from the source JSON without crashing | Phase 2 |
| **SEC-10** | Staging + Swap mid-flight rollback | Inject a read-only or permission failure after materializing 50% of the files | Restore `.godot_pm/backup/<pkg>` back to `res://addons/<pkg>`, keep the previous version 100% intact, and leave `godot-lock.json` unchanged | Phase 1 |
| **SEC-11** | Concurrent multi-process CAS reads/writes and `prune --force` | Start 4 headless processes running `ci-install` against the same same-volume CAS while a 5th runs `store prune --force --max-age 0` | `<store>/.lock` and the 10-minute active-write grace window prevent JSON corruption and accidental deletion of newly ingested objects; all 5 processes exit `0` | Phase 2 |
| **SEC-12** | Disallow self-upgrade of `gdpm` inside the editor | Simulate `Engine.is_editor_hint() == true` and request upgrading or uninstalling `gdpm` | Return `ERR_SELF_UPDATE_IN_EDITOR` (exit code `6`) without corrupting the running core | Phase 1 |
| **SEC-13** | Non-TTY remote `gdx` confirmation and `requires_editor` | Run an uncached remote `gdx` tool in a non-TTY pipe without `--yes` | Abort immediately with exit code `5` without waiting on `stdin`; `fast_index.tsv` direct execution must never bypass `requires_editor: true` | Phase 2 |
| **SEC-14** | Offline JSON Schema validation and Range split-view guard | (a) Pass `godot.json` with unknown key `autoEnable` and change `$schema`; (b) mock server returns different `godot.json` for `Range` preread vs. full download | (a) Return `ERR_MANIFEST_INVALID` (exit code `2`) with an RFC 6901 Pointer, and changing `$schema` leaves `manifest_hash` unchanged; (b) the second comparison blocks the split-view mismatch and returns `ERR_HASH_MISMATCH` (exit code `5`) | Phase 1 |

---

## 3. Core Functional and Dependency Resolution Edge Cases (Functional Matrix)

| Category | Required test scenarios | Expected result |
| --- | --- | --- |
| **Dependency resolver** | Diamond convergence (`^2.0.0` ∩ `^2.3.0` → `2.5.1`); empty-intersection backtracking; cycle `A -> B -> A` compatible convergence and incompatible failure; cross-source package name collision (`github:foo/x` vs. `github:bar/x`); root `overrides` enforcement (nested package `overrides` must be ignored) | Emit a clear conflict chain with exit code `3`; root `overrides` take effect with `lockfile.overridden == true` |
| **Manifests and lockfile** | Deterministic serialization (including Godot 4.x `JSON.parse_string()` integer coercion protection, so repeated `godot-lock.json` read/write cycles produce zero Git diff and integers never turn into `1.0`); `engine_flavor`, `install_root`, and `exclude` changes update `manifest_hash`; `ci-install --production` skips `dev_dependencies`; monorepo nested `local` relative path anchoring and cycle detection (missing in standalone CI returns exit code `6`); startup recovery rolls back leftover `.godot_pm/backup/` after power loss or `SIGKILL` | Byte-for-byte deterministic output, drift during `ci-install` returns exit code `7`, and interrupted backups roll back cleanly with zero corruption |
| **Godot 4.7.2 compatibility** | Headless install in a fresh project without `.godot/` does not write `[editor_plugins]` (prevents `is_cmdline_mode` crash); plugins with new `class_name` declarations enable after a single coalesced `fs.scan()` + `await filesystem_changed` (prevents #83); `gdx` passes through engine-reserved flags like `--verbose` and `--path` (prevents #114461); `export-prepare` detects macOS `.gdextension` symlinks (#109075) and case collisions (#119526) | Zero reproduction of all listed issues |
| **Cross-platform storage and linking** | **macOS APFS**: atomic `trees/<tree_sha256>/` assembly, `cp -c -R` whole-tree cloning, and `store prune` reclaiming `trees/`; **Windows NTFS**: paths with non-ASCII characters and spaces via PowerShell 5.1 `-EncodedCommand` UTF-8 batched hardlinks without administrator or Developer Mode, plus per-file fallback to `Copy` at the 1,024-link limit; **Linux ext4 and Btrfs**: same-volume and cross-mount store partitioning and fallback | All three OS checks pass with zero cross-project `.import` or `.uid` contamination |

---

## 4. Performance Regression Benchmarks

`T20` enforces `BM-01 <= 50 ms` and `BM-02 <= 80 ms` as hard gates. The remaining rows are design budget targets for a typical mid-sized project:

| Benchmark | What it measures | Pure GDScript target (P95) | C++20 core target or gate (P95) | Regression alert threshold |
| --- | --- | :---: | :---: | :---: |
| **BM-01 Hot-install short-circuit** | Re-running `gdpm install` on an already materialized project | `<= 80 ms` | **`<= 50 ms` (`T20` gate)** | `> 150 ms` (GDScript) / `> 50 ms` (C++) |
| **BM-02 Warm CAS-hit install** | Clearing `res://addons/` and materializing with 100% CAS hit rate | APFS `<= 300 ms`; Linux `<= 400 ms`; Windows `<= 600 ms` | **`<= 80 ms` (`T20` gate)** | `> 1,200 ms` / `> 80 ms` |
| **BM-03 Cold archive extract and ingest** | Streaming local ZIP extraction, SHA-256 hashing, CAS ingest, and batched read-only flags | `<= 1,000 ms` (4+ cores) | Bounded by disk and CPU throughput (not a CI-blocking threshold) | Manual regression comparison |
| **BM-04 Index and binary cache load** | Loading 50,000 CAS objects and a 1,000-package static index | `.bin` hit `<= 25 ms` | **Zero-copy `.mmap` `<= 2 ms`** | `> 100 ms` / `> 10 ms` |
| **BM-05 Parallel `store verify`** | Verifying a 10,000-object (~2 GB) CAS store | `--fast <= 250 ms`; full `<= 2,500 ms` | **`--fast <= 60 ms`; full `<= 1,000 ms`** | `> 5,000 ms` / `> 2,000 ms` |
| **BM-06 `gdx` hot direct launch overhead** | Thin launcher hitting `fast_index.tsv` or `libgodot` vs. direct `godot --headless --script` | Extra dispatch overhead `<= 20 ms` | **In-process `libgodot` `<= 50 ms` total startup** | `> 50 ms` dispatch overhead |

---

## 5. CI Operating System and 11-Runtime Conformance Matrix

Repository CI (`.github/workflows/ci.yml`) and the local gate (`scripts/verify_local.py`) cover the following operating system and cross-runtime conformance matrix:

- **Actual CI OS matrix**: `.github/workflows/ci.yml` currently runs `ubuntu-latest` and `macos-latest`. Windows NTFS code paths (`CreateHardLinkW`, Junction, `*_console.exe`) are guarded behind `#if defined(_WIN32)` in source, but they are not yet exercised by an automated Windows CI runner.
- **Engine baseline**: Pinned `Godot 4.7.2-stable` standard and `Godot_mono` (.NET) headless binaries, plus optional `libgodot` shared libraries.
- **11-runtime conformance suite**: Runs the same fixture set (diamond conflicts, cross-source conflicts, `engine_flavor: "mono"` filtering, `exclude`, and security checks `SEC-01` through `SEC-14`) across all 11 entrypoints and asserts three hard invariants:
  1. Runtime-free native C++ CLI binary (`gdpm`)
  2. Godot C++ GDExtension (`GdpmCore`)
  3. Embedded `libgodot` host (in-process pre-import and `gdx`)
  4. C# `Godot_mono` (`Gdpm.Bindings` with `.csproj` coordination)
  5. Rust crate (`bindings/rust/` handwritten C ABI wrapper)
  6. Node.js (`bindings/nodejs/` ESM CLI bridge)
  7. Python package (`bindings/python/` `ctypes` wrapper)
  8. Go module (`bindings/go/`, dual `cgo` native and `!cgo` stub paths)
  9. WASM (WASI Preview 2 and browser Web Worker with OPFS)
  10. Docker / OCI containers (`gdpm:slim` and `gdpm:godot-4.7.2`, asserting non-root execution, read-only root filesystem, and OverlayFS cross-layer fallback)
  11. Pure GDScript fallback core (`godot --headless --script res://addons/gdpm/cli.gd`)
  - **Hard assertions**: (1) generated `godot-lock.json` matches byte-for-byte across every runtime; (2) `--json` envelope structure, `exit_code`, and `error.code` match `docs/module-contracts.md` section 1.2; (3) all 14 security checks behave identically (WASM and Docker also assert zero host filesystem escape and zero credential leaks).
