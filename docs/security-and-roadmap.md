# Security boundaries, threat model, and phased roadmap

> This document is part of the **`gdpm` and `gdx` (Godot 4.7.2 package manager)** design documentation set. Navigation: [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [简体中文](./zh-CN/security-and-roadmap.md).
> Related documents: [Architecture Overview](./architecture.md) · [Manifests and Resolution](./manifests-and-resolution.md) · [JSON Schema Specification](./json-schema.md) · [Storage and Linking Engine](./storage-and-linking.md) · [Multi-Registry Adapters](./registries.md) · [Ephemeral Tool Runner `gdx`](./gdx-runner.md) · [CLI and CI/CD](./cli-and-ci.md) · [Performance Architecture](./performance.md) · [Module Contracts](./module-contracts.md) · [AI Agent Integration](./agent-integration.md) · [Testing and Verification Matrix](./testing-and-verification.md)
>
> **Status note:** The security boundaries and three-phase roadmap are the **`[baseline spec]`**. The RFC Design Decision Registry at the end finalizes 8 engineering, multi-entry, and AI agent integration decisions (RFC-01 to RFC-08), all marked **`[confirmed]`** as binding implementation contracts.

---

## 1. Threat model

Bringing npm-style dependency resolution and ephemeral execution to Godot 4.7.2 connects external supply chains to a **local high-privilege runtime with no kernel sandbox**. Four attack surfaces require hard defenses:

| Threat category | Typical attack path or failure | Potential impact | Mandatory defense |
| --- | --- | --- | --- |
| **Arbitrary code execution in editor** | A third-party package embeds a malicious `@tool` script or `EditorPlugin`. Auto-enabling it executes `OS.execute()` or `FileAccess` with full OS user privileges | Credential theft, backdoors, or corruption of project and host files | Boundary 1: `auto_enable: false` and pre-install file tree review |
| **Over-privileged ephemeral tool execution** | A developer typosquats a `gdx` package, blindly runs an unreviewed remote scaffold, or hits a tool abusing `requires_editor` to modify project settings | Silent scene or config edits and exfiltration of local files | Boundary 2: interactive confirmation for remote `gdx` and `requires_editor` warning |
| **Supply-chain poisoning, credential leak, and filesystem escape** | Upstream silently moves a GitHub tag; a malicious ZIP holds `../../` traversal, a zip bomb, or case collisions; cross-host redirects leak tokens; a shared CAS is tampered with; edits through a hardlink corrupt sibling projects | Cross-project contamination, token theft, OOM crash, and arbitrary file overwrite | Boundary 3: archive and per-file SHA-256 checks, ZIP bounds and bomb guards, auth stripping on redirects, user-only CAS permissions, cross-process locking, and read-only protection |
| **Cross-link deletion and install-hook abuse** | Uninstall or upgrade recurses into a Windows Directory Junction or Unix symlink (`godot-ai` Issue #185); a malicious package runs code via a `postinstall` hook | **Local plugin source library or global CAS wiped**; silent command execution during install | Boundary 3 (`DirAccess.is_link()` guard) and Boundary 4 (no `postinstall`; allowlisted `executable_paths` only) |

---

## 2. Four mandatory security boundaries `[baseline spec]`

The four rules below are non-negotiable security floors for `gdpm` and `gdx`. Both the CLI and the `EditorPlugin` must enforce them as mandatory pre-checks, never optional toggles.

### 2.1 Boundary 1: No Auto-Enable by Default and Pre-Install File Tree Review

1. **Default `auto_enable: false`.**
   - In `godot.json`, `auto_enable` must default to `false`.
   - Adding or upgrading any third-party package materializes files and runs `EditorFileSystem.scan()`. It never writes the package into `[editor_plugins]` inside `project.godot`.
   - Only when a developer explicitly sets `"auto_enable": true` for a trusted internal package or enables it manually after install may editor plugin scripts activate.
2. **Pre-install file tree review and static risk highlights.**
   - In the editor (see [CLI and Editor UX §5.2](./cli-and-ci.md#52-pre-install-file-tree-review-dialog)), modeled on the Godot 4.7 Asset Store, install and upgrade actions present the tree of files to write or overwrite with per-file checkboxes.
   - The review UI highlights files containing `@tool`, `EditorPlugin`, `plugin.cfg`, and `.gdextension` so developers inspect them before any code gains editor privileges.
   - In interactive terminal mode, `gdpm add` and `gdpm update` print the same diff and risk-file list. In headless CI, review happens during code review of `godot-lock.json`, and `ci-install` verifies strictly against the lockfile.

### 2.2 Boundary 2: Interactive confirmation for remote `gdx` and `requires_editor` warnings

1. **Mandatory confirmation for uncached remote packages.**
   - When `gdx <pkg>[@ver]` (or `gdpm exec` / `gdpm dlx`) misses both the local project cache and the global ephemeral cache and must download from a remote registry, it pauses and asks for confirmation (matching `npx`'s `Ok to proceed? (y)`).
   - Only an explicit `--yes` or `-y` flag (intended for controlled CI pipelines) skips the prompt.
2. **Explicit exposure of `requires_editor`.**
   - The prompt displays the package name and exact version, source repo or index URL, archive SHA-256 verification status, entry script path, and the `"requires_editor"` boolean.
   - When `"requires_editor": true`, both CLI and editor dialogs show a high-risk warning explaining that the tool runs a short-lived `--headless --editor` session with full `EditorInterface` access.

### 2.3 Boundary 3: Supply-chain integrity, path traversal guards, CAS isolation, and `is_link()` delete guard

1. **Two-layer SHA-256 verification (blocks tag moves, archive drift, and cache poisoning).**
   - **Archive-level SHA-256:** Before extracting any downloaded ZIP, compare it against `archive_sha256` in `godot-lock.json`. For immutable release assets, a mismatch deletes the temp file and exits with code `5`. For GitHub tag archives, check `commit_sha` and all per-file SHA-256 digests to separate upstream recompression drift (WARN) from content tampering (exit code `5`).
   - **File-level SHA-256 (CAS integrity):** Uses Godot 4.7.2 native C++ `HashingContext.HASH_SHA256` (mbedTLS). Every blob stored in or read from the global or volume-sharded CAS is indexed by content SHA-256. `ci-install` and `store verify` check digests to catch silent corruption by external processes.
2. **ZIP path normalization, traversal checks, and resource caps (Zip Slip and Zip Bomb).**
   - Before writing any `ZIPReader` entry to disk, enforce these checks:
     - Reject `..` segments (including Windows `..\` and mixed separators), absolute prefixes (`/`, `\`, drive letters such as `C:`), null bytes, and control characters.
     - Reject archive entries that collide case-insensitively (prevents silent overwrites on macOS and Windows), Windows reserved device names (`CON`, `PRN`, `AUX`, `NUL`, and similar), and paths exceeding Windows `MAX_PATH` limits.
     - Enforce per-file size, total extracted size, and max entry count limits so `ZIPReader.read_file()` cannot trigger an OOM zip bomb.
     - Assert that after applying `subfolder` stripping, the resolved destination stays strictly under `res://addons/<pkg>/` or the staging directory.
3. **Redirect credential protection, CAS trust-domain isolation, and read-only hardlinks.**
   - Private downloads set `HTTPRequest.max_redirects = 0` and follow redirects manually. Cross-host redirects (such as GitHub redirecting to object-storage CDN/S3) strip `Authorization` and `Cookie` headers so tokens never leak.
   - Global and per-volume `store_dir` directories must be restricted exclusively to the current OS user (`0700` dirs and `0444`/`0400` read-only files on POSIX; current-user-only ACLs on Windows), guarded by `<store>/.lock`. Multi-user writable directories are forbidden.
   - Hardlinked files materialized into `res://addons/<pkg>/` remain read-only so accidental edits do not corrupt the shared CAS. After removing a read-only hardlink on Windows, restore read-only mode on the CAS blob. Local debugging edits require `gdpm eject <pkg>` first to copy out writable files.
4. **Mandatory `DirAccess.is_link()` delete guard (prevents `godot-ai` #185 data loss).**
   - Before uninstalling, overwriting, rolling back, or cleaning any directory, always call `DirAccess.is_link(path)`.
   - If it returns `true` (covering Unix symlinks and Windows NTFS Directory Junctions), never recurse inside or delete children. Remove only the reparse point itself: `DirAccess.remove_absolute(path)` on POSIX, or `cmd /c rmdir "<path>"` (`RemoveDirectoryW`) on Windows.

### 2.4 Boundary 4: No arbitrary `postinstall` hooks; allowlisted `executable_paths` only

1. **Permanent ban on install lifecycle scripts.**
   - Unlike npm or pnpm, `gdpm` neither provides nor runs `preinstall`, `install`, or `postinstall` hooks. That removes the "compromised simply by installing" supply-chain path.
2. **Restricted `executable_paths` allowlist.**
   - Godot `ZIPReader` does not preserve POSIX executable bits (`+x`), yet GDExtension helpers and platform CLIs need `+x` on macOS and Linux.
   - `godot.json` exposes only the restricted `"executable_paths"` field (for example, `["bin/linux/helper_tool"]`):
     - Every entry passes the same relative-path traversal checks as ZIP extraction and cannot escape the package root.
     - Entries are shown explicitly for user approval (editor checkbox, CLI confirmation, or lockfile review).
     - `gdpm` sets POSIX `+x` on validated allowlist entries only and never executes any binary during install.

---

## 3. Three-phase implementation roadmap `[baseline spec]`

To limit complexity, ship a working loop quickly, and layer advanced features safely, `gdpm` and `gdx` roll out in three phases.

### 3.1 Phase progression and module dependency graph

```mermaid
flowchart LR
    subgraph P1["Phase 1: Shared Spec, GDScript MVP and C++ CLI Core"]
        M1["manifest and lockfile (v1) + GdpmResult"]
        M2["registry: GitHub Direct + Redirect Guard"]
        M3["installer: ZIP Guard + Staging+Swap"]
        M4["editor_bridge: Coalesced Reload (#83)"]
        M5["GDScript MVP and libgdpm_core C++ CLI"]
        M1 --> M2 --> M3 --> M4 --> M5
    end

    subgraph P2["Phase 2: CAS, Solver, GDExtension, Godot_mono and gdx"]
        M6["resolver: SemVer + Source/Flavor Conflict"]
        M7["registry: GitHub Static JSON Index"]
        M8["cas_store: SHA-256 CAS + Lock + Sharded Index"]
        M9["linker: OS Syscall and Batch + is_link Guard"]
        M10["GDExtension (godot-cpp) and Godot_mono C#"]
        M11["gdx_runner, pack, eject and Lifecycle CLI"]
        M6 --> M8 --> M9
        M7 --> M6
        M9 --> M10
        M9 --> M11
    end

    subgraph P3["Phase 3: Rust/Node/Python/Go, libgodot, WASM, Docker and Store Bridge"]
        M12["Rust / Node.js / Python / Go (cgo+wazero) SDKs"]
        M13["libgodot Host, gdpm.wasm and Docker OCI Images"]
        M14["store ops, export-prepare and 11-Target Conformance CI"]
        M15["Legacy AssetLib and Asset Store Beta Bridge"]
        M12 ~~~ M13 ~~~ M14 ~~~ M15
    end

    M5 --> M6
    M5 --> M7
    M10 --> M12
    M10 --> M13
    M11 --> M14
    M7 --> M15
```

### 3.2 Phase 1: MVP core and direct GitHub repositories

**Goal:** Deliver the minimal loop on Godot 4.7.2 from manifest declaration to locked version, safe ZIP extraction, and safe editor hot reload.

| Core deliverable | Module (see [Architecture Overview](./architecture.md)) | Key technical details |
| --- | --- | --- |
| `godot.json`, `godot-lock.json` (v1), and Draft 2020-12 schema validation | `manifest`, `lockfile` | Deterministic key sorting, offline schema validator with RFC 6901 diagnostics, and archive SHA-256 tracking |
| Direct GitHub repository adapter | `registry` | `owner/repo` Releases/Tags lookup, raw `godot.json` prefetch, release asset and tag archive selection |
| Safe download and extraction pipeline | `installer` | `HTTPRequest` (`accept_gzip`, `use_threads`, `TLSOptions`, `max_redirects = 0` for auth), `DirAccess.create_temp("gdpm_", true)` on desktop or `user://.gdpm_tmp/` fallback, ZIP traversal/bomb/case guards, single-root and `subfolder` stripping, and `.godot_pm/.gdignore` creation |
| Editor hot reload and config persistence | `editor_bridge` | Gates `EditorInterface` strictly on `Engine.is_editor_hint()`; follows `not fs.is_scanning()`, then `fs.scan()`, then `await fs.filesystem_changed` (avoids `godot-ai` #83); merges `[editor_plugins]` safely and never writes projects without `.godot/` or `override.cfg` |
| Pure GDScript MVP and `libgdpm_core` C++ runtime-free CLI base | `cli`, `core_cpp` | `init`, `install`, `ci-install`, `validate`, and `schema`; bottom panel and pre-install review dialog; `gdpm_c_api.h` C ABI and initial single-binary CLI |

**Phase 1 acceptance criteria:**

1. On macOS, Windows, and Linux desktops (Godot 4.7.2), install and lock a third-party plugin with `subfolder` directly from GitHub, generating `.godot_pm/.gdignore`.
2. Verify tampered archive SHA-256 digests and malicious ZIPs with `../escape.gd` are blocked before disk write with exit code `5`.
3. Confirm a newly installed plugin adding a `class_name` enables without silent load failure (#83), and headless install on a fresh project without `.godot/` does not crash with `is_cmdline_mode`.
4. Verify newly added third-party plugins remain disabled by default and require pre-install file tree review.

---

### 3.3 Phase 2: CAS storage, flat SemVer solver, `gdx`, and `gdpm pack`

**Goal:** Ship pnpm-style zero-duplication storage, flat transitive dependency resolution, and the `npx`-like zero-pollution ephemeral tool runner.

| Core deliverable | Module | Key technical details |
| --- | --- | --- |
| Flat single-version SemVer and source-conflict solver | `resolver` | Recursive transitive graph reads, source consistency check, range intersection, conflict-chain diagnostics, and explicit `overrides` to eliminate `Class "..." hides a global script class` |
| GitHub static JSON index adapter and auth retries | `registry` | Single HTTPS GET inline or sharded index parser, `GITHUB_TOKEN` and `.gdpmrc` auth, manual redirect header stripping, ETag cache, and exponential backoff |
| File-level SHA-256 CAS and volume-sharded stores | `cas_store` | `<store>/files/<sha256_prefix>/...` plus `.lock` and `index.json`, OS defaults and same-volume sharding, cross-process locking, and current-user-only directory permissions |
| Hybrid link and batch materialization engine | `linker` | `import_method = "auto"` chain: `clone` (APFS `cp -c` / Btrfs `cp --reflink=always`), then `hardlink` (Windows batch `mklink /H` / POSIX batch `ln`, avoiding 1024-arg limits and FAT/exFAT), then `copy`; `virtual_link` and `link: true` (Windows `mklink /J` and POSIX `DirAccess.create_link()`); mandatory `DirAccess.is_link()` guard; read-only protection and `gdpm eject <pkg>` |
| `npx`-style ephemeral tool runner `gdx` | `gdx_runner` | Three-tier lookup (local, global cache + CAS, remote on demand); three zero-pollution modes (external `SceneTree` dynamic `load()` avoiding #80319, `load_resource_pack(..., false)` avoiding #96298, `requires_editor` short-lived headless editor); `--` forwarding (avoids #114461); `OS.execute_with_pipe()` + `Thread` and Windows `*_console.exe`; remote confirmation and `--yes` |
| GDExtension, `Godot_mono` C#, and agent MCP integration | `targets/gdextension`, `bindings/csharp`, `cli` | `godot-cpp` native extension (auto-falls back to GDScript when absent), C# `EditorPlugin` + `.csproj` sync; built-in `gdpm mcp` (10 tools + `plan_hash`) and `--dry-run`, `--fields`, and `remediation` |
| Plugin packer and full lifecycle CLI | `cli`, `installer` | `gdpm pack` (checks `plugin.cfg`, `.uid`/`.import`, `executable_paths`, and path safety), `eject`, `add`, `remove`, `update`, `list`, `outdated`, and optional thin shell shims |

**Phase 2 acceptance criteria:**

1. Install the same large package into two Godot projects on the same volume: APFS/Btrfs uses `clone` (copy-on-write, zero extra blocks), NTFS/ext4 uses `hardlink` (no admin or developer mode on Windows), and each project's `.import` and `.uid` files stay isolated.
2. Uninstall or upgrade a Windows Directory Junction (`mklink /J`) or macOS/Linux symlink pointing at local plugin source: remove only the link node and keep 100% of source files intact (prevents #185).
3. Introduce a diamond conflict (A requires C `^1.0.0`, B requires C `^2.0.0`): abort before disk write with a clear conflict chain, then converge cleanly after adding `overrides`.
4. Run an external scaffold via `gdx` without polluting `res://addons/` or global class cache, forwarding args after `--` and non-zero exit codes. Stream logs live inside the editor with working cancellation.

---

### 3.4 Phase 3: CI/CD hardening, store operations, export dereferencing, and official store bridge

**Goal:** Complete enterprise CI/CD templates, long-term CAS maintenance tools, cross-platform export safeguards, and official Godot store integration.

| Core deliverable | Module | Key technical details |
| --- | --- | --- |
| Multi-language SDKs, embedded `libgodot`, WASM, and Docker images | `bindings/*`, `targets/*`, `docker/` | Rust (manual C ABI `bindings/rust/`), Node.js (CLI bridge `bindings/nodejs/`), Python (`ctypes` `bindings/python/`), Golang (`cgo` + `!cgo` stub `bindings/go/`), C# (P/Invoke `bindings/csharp/`); `libgodot` symbol probe; `gdpm.wasm` (Web OPFS playground); non-root multi-stage Docker images (`debian:bookworm-slim` and Godot 4.7.2 headless CI image) |
| Two-step CI/CD templates and 11-target conformance matrix | `cli`, CI matrix | Standardized `ci-install`, `godot --headless --import`, test, `export-prepare`, and `--export-release` pipeline plus containerized CI templates (avoids #123343), checked by the 11-target Cross-Runtime Conformance suite |
| CAS maintenance trio and export dereferencing | `cas_store`, `linker`, `cli` | `store status`, `verify`, and `prune` (reflink + hardlink reachability GC and 10-minute grace window); `gdpm export-prepare` (avoids macOS #109075 and case issues #119526) |
| Official store compatibility and bridge adapters | `registry` | Legacy Asset Library adapter (`https://godotengine.org/asset-library/api`); static GitHub index bridge referencing new Asset Store URLs with deps and SHA-256; tracks `store.godotengine.org/api/v1` Beta fixes and public API docs for eventual native cutover |

**Phase 3 acceptance criteria:**

1. GitHub Actions (Linux, Windows, and macOS matrix) runs the two-step pipeline with no cached `.godot/`, passing tests and Release exports without #123343 exits.
2. Exporting a macOS project containing `.gdextension` under `virtual_link` or `link: true` produces a working `.app` bundle after `export-prepare --dereference` (avoids #109075) and catches case mismatches upfront (#119526).
3. Corrupting a single CAS blob makes `store verify` fail and report the exact hash. Running `store prune` on APFS reflink and NTFS hardlink setups removes orphaned blobs from deleted projects without deleting active project references.
4. Search and install existing Godot 4.x plugins via the legacy AssetLib adapter, and install bridged new Asset Store entries with SHA-256 verification via the static GitHub index.

---

## 4. RFC Design Decision Registry

> This table records the finalized outcomes for 8 engineering, multi-entry, and AI agent integration decisions (RFC-01 to RFC-08). All 8 are **`confirmed`**.

| RFC ID | Topic and gap | Detailed design doc | Core tradeoff | Final confirmed decision | Status |
| --- | --- | --- | --- | --- | --- |
| **RFC-01** | Exact schemas for `godot-lock.json` (v1) and static GitHub `index.json` | [Manifests and Resolution](./manifests-and-resolution.md), [Multi-Registry Adapters](./registries.md) | Lockfile size and hash speed versus offline per-file CAS determinism; single vs sharded index | Lock `lockfile_version: 1`; **use native C++ SHA-256 for file hashes** (instead of SHA-512); add `extraction.exclude` and source-consistency fields; support both `inline` and `sharded` index layouts | Confirmed |
| **RFC-02** | Full CLI lifecycle subcommands, exit codes, and optional thin shell shims | [CLI and CI/CD](./cli-and-ci.md) | Minimal command set versus npm-like ergonomics; `--json` and `gdx` arg boundaries | Ship `init`, `install`, and `ci-install` in Phase 1 and remaining lifecycle commands in Phase 2; provide optional `gdpm` and `gdx` shims with unified `--` forwarding; `--json` emits one JSON object (logs go to `stderr`) | Confirmed |
| **RFC-03** | Private auth, redirect safety, rate-limit cache, and private SSH Git fallback | [Multi-Registry Adapters](./registries.md) | Zero external deps versus private SSH repos; redirect token leak and tag archive drift | Prefer HTTPS plus `GITHUB_TOKEN`, `.gdpmrc` (INI), ETag cache, and exponential backoff; enforce `max_redirects = 0` and strip `Authorization` cross-host; use `commit_sha` plus file SHA-256 on tag drift; invoke `git` only for private SSH | Confirmed |
| **RFC-04** | `store prune` GC and concurrency safety under APFS/Btrfs CoW reflink | [Storage and Linking Engine](./storage-and-linking.md) | Reflinks do not bump `st_nlink`; multi-process races on `index.json` and `prune` | Keep a project-ref table in CAS `index.json`, `st_nlink > 1` guard, and 14-day TTL; add `<store>/.lock` cross-process lock, atomic `index.json` writes, and a 10-minute active-write grace window | Confirmed |
| **RFC-05** | Bootstrapping `addons/gdpm/` in new Godot 4.7.2 projects and self-update safety | [CLI and CI/CD](./cli-and-ci.md) | Clean repo versus deterministic CI with zero external bootstrap; editor self-update risk | Offer one-shot bootstrap (Option A) and vendored commit (Option B, recommended for enterprise/CI), distinguished in `.gitignore` templates; forbid hot-upgrading `gdpm` inside the editor | Confirmed |
| **RFC-06** | `EditorPlugin` GUI layout and pre-install review UX | [CLI and CI/CD](./cli-and-ci.md) | Bottom panel versus sidebar; checkable file tree versus deterministic lockfiles | Use a 4-tab bottom panel; require a pre-install file tree review dialog with auto-enable off by default; persist unchecked entries into `godot.json` `exclude` and `godot-lock.json` `extraction.exclude` | Confirmed |
| **RFC-07** | 1-core, 11-target multi-entry architecture (runtime-free C++ CLI, Rust, Node.js, Python, Golang, C# `Godot_mono`, GDExtension, `libgodot`, WASM, Docker, pure GDScript) | [Architecture Overview](./architecture.md), [Module Contracts](./module-contracts.md) | Broad language/container reach versus duplicate logic and protocol drift; native/container/WASM supply chain and sandbox boundaries | Share C++20 `libgdpm_core` and stable C ABI (`gdpm_c_api.h`) across the first 10 targets (including Go `cgo`/`wazero` dual mode, in-process `libgodot`, and non-root read-only Docker OCI images), backed by a byte-parity pure GDScript 11th target; attach SHA-256, SBOM, and signatures to releases, enforce non-root + `--cap-drop=ALL` + zero baked secrets in containers, and verify via the 11-target conformance suite | Confirmed |
| **RFC-08** | AI agent integration (Agent-first CLI, built-in MCP server, `SKILL.md`, and Code Mode) | [AI Agent Integration](./agent-integration.md), [CLI and CI/CD](./cli-and-ci.md) | Agent autonomy efficiency versus context bloat and over-privileged actions | Enforce non-TTY zero-hang CLI, `--fields`, `--limit`, `--dry-run`, and `remediation`; ship built-in C++ `gdpm mcp` (10 tools, on-demand resources, `plan_hash` two-phase commit, `--read-only`); bundle progressive `skills/gdpm/SKILL.md`; export `.d.ts`, `.pyi`, and JSON Schema via `gdpm schema` for Code Mode without bypassing `auto_enable: false` or credential redaction | Confirmed |

### Implementation and verification status

All 8 RFCs are implemented in the repository and verified by `python3 scripts/verify_local.py` (static audits, Release `T1–T93`, and ASan/UBSan `T1–T93`).
