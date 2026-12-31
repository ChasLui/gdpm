# Storage engine and hybrid linking (Storage & Linking)

> This document defines file-level content-addressable storage (CAS), automatic per-volume sharding, the cross-platform hybrid linking and materialization engine, four mandatory safety guards, and storage operations and garbage collection (GC) for `gdpm` on Godot 4.7.2.
>
> **Navigation**: [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [System Architecture](./architecture.md) · [Manifests and Resolution](./manifests-and-resolution.md) · [JSON Schema Spec](./json-schema.md) · [Multi-Registry Adapters](./registries.md) · [`gdx` Runner](./gdx-runner.md) · [CLI and CI/CD](./cli-and-ci.md) · [Performance Engineering](./performance.md) · [Module Contracts](./module-contracts.md) · [Security and Roadmap](./security-and-roadmap.md) · [简体中文](./zh-CN/storage-and-linking.md)
>
> **Attribution**: This document distinguishes **Baseline** constraints (core architectural rules) from **`[Confirmed / RFC-04]`** specifications (finalized details for CAS sharding, cross-process locking, volume probing, syscalls and batching, and GC algorithms).

---

## 1. Why Godot cannot symlink `res://addons/<pkg>` directly to the global cache

In Node.js, `pnpm` rejected symlinking `node_modules` packages straight into a global store in favor of a hybrid model: a global CAS, hardlinks or copy-on-write reflinks, and a real per-project directory tree. In **Godot 4.7.2**, symlinking `res://addons/<pkg>/` straight to a shared global package directory causes four severe bugs:

| Failure mode | Root cause (Godot 4.7.2) | Engineering impact |
| --- | --- | --- |
| **1. Cross-project metadata pollution** | Godot writes `.import` and `.uid` sidecars (including `.gd.uid` and `.shader.uid` carried from 4.4 through 4.7.2) directly alongside resources. | When two projects share one physical directory through a symlink, re-imports and UID generation from different projects or engine patch versions overwrite each other. |
| **2. Windows privilege barrier** | Godot's `DirAccess.create_link()` invokes Windows symlink APIs that require administrator elevation or Developer Mode. | Restricted corporate desktops and default Windows CI containers fail during installation. |
| **3. Export compatibility bugs** | macOS `.app` export skips `.gdextension` framework symlinks (**Godot Issue #109075**). When a symlink name differs from its target only by case, cross-platform export logs `Case mismatch` warnings (**Godot Issue #119526**). | Exported macOS apps crash without native dynamic libraries, and cross-platform CI emits noisy build warnings or asset lookup errors. |
| **4. Accidental global cache corruption** | Godot's safe-backup save path (`file_access_unix.cpp`) follows open symlinks back to the target physical file on write. | Editing or auto-saving a file inside Project A silently mutates the shared global cache and breaks every other project on the machine. |

Therefore, `gdpm` uses one core rule for managed third-party packages: **each project owns a real directory tree at `res://addons/<pkg>/` (isolating `.import` and `.uid` sidecars), while immutable package source files materialize from the global or same-volume CAS via copy-on-write reflink or hardlink**.

---

## 2. File-level SHA-256 content-addressable storage (CAS) and per-volume sharding

### 2.1 File-level deduplication, layout, and cross-process locking

Like `pnpm`, `gdpm` indexes objects by **individual file content SHA-256 hash**, not by whole archive. It uses SHA-256 rather than SHA-512 because Godot 4.x's native C++ `HashingContext.HashType` (mbedTLS) provides only `MD5`, `SHA-1`, and `SHA-256`. Using native SHA-256 avoids a 100x slowdown from scripted SHA-512 on large assets and halves lockfile hash sizes. When a plugin with large textures, 3D models, or GDExtension binaries ships a patch release, unchanged files are reused across versions.

**Store directory layout (hot/cold separation and per-project sharding):**

```text
<system_or_volume_store>/              # Global or auto-located per-volume CAS root
├── files/                             # Immutable file objects keyed by content SHA-256
│   └── <sha256_prefix>/               # First 2 hex characters as shard directory (256 buckets)
│       └── <sha256_rest>              # Remaining 62 hex chars, read-only (POSIX 0444 / Windows ReadOnly)
├── trees/                             # [Accel] Optional immutable package trees (source files only; APFS/Btrfs clone)
│   └── <tree_sha256>/                 # Keyed by filtered manifest tree hash; never contains .import or .uid
├── projects/                          # Per-project reference registry (1 small JSON per project; no global write contention)
│   └── <proj_root_sha256>.json        # Stores project_root, lockfile_sha256, and referenced_hashes
├── tmp/                               # Atomic write staging (rename into files/ after verification)
├── .lock                              # Cross-process lock file (PID + timestamp; protects prune and aggregation)
├── index.json / index.bin             # Global metadata (authoritative JSON + store_var(..., false) binary cache)
└── .gdignore                          # Prevents Godot editor from scanning store files accidentally
```

> **Atomic ingestion, parallelism, and cross-process locking (`[Confirmed / RFC-04]`):**
>
> 1. **Full-CAS-hit zero download and atomic writes**: If every `files.*.sha256` entry in the lockfile already exists in same-volume `files/` with matching size, skip download and extraction. Stream new objects through SHA-256 (C++ `sha256.hpp` or GDScript `HashingContext`) into `tmp/`, `rename` atomically into `files/`, and mark them read-only at the end.
> 2. **Per-project shards and zero-copy binary cache**: Normal installs overwrite only `<store>/projects/<proj_hash>.json` (`.tmp` -> `rename`), avoiding rewriting one large global index. Read-heavy object metadata keeps a binary mirror: pure GDScript uses `index.bin` (`store_var(..., false)` with **`allow_objects = false`**), and C++ uses immutable `index.mmap` (written via temp file plus atomic `rename`, **never truncated in place to avoid `SIGBUS`**). Load time stays `< 0.1 ms`, rebuilding automatically from JSON on version or checksum mismatch.
> 3. **Cross-process lock, stale temp cleanup, and background deletion**: `store prune` and global index rebuilds must acquire `<store>/.lock` exclusively (with stale timeout and dead-PID recovery) and remove leftover files in `<store>/tmp/` older than the 10-minute active-write window. After atomic Staging Swap, the editor may delete `.godot_pm/backup/` on a background thread (still enforcing `is_link()`). The CLI joins cleanup threads before exit.

### 2.2 Two-layer SHA-256 integrity checks

`gdpm` verifies digests during both download and storage, matching `godot-lock.json` (`lockfile_version: 1`) in [Manifests and Resolution](./manifests-and-resolution.md):

1. **Archive-level SHA-256 check**: After downloading a remote ZIP into temp storage, compare its digest against the lockfile or index to stop silent tag replacement or transport corruption.
2. **File-level SHA-256 check**: During extraction into CAS and restoration into a project, verify each file against the lockfile's `files` SHA-256 map to detect accidental edits or bit rot.

### 2.3 Per-volume auto-resolution

Both copy-on-write reflinks and hardlinks obey a **strict same-volume rule** in OS kernels. Neither works across disk partitions or mount points. On Linux **Btrfs**, **cross-subvolume hardlinks fail** even on the same partition (and cross-mount boundaries can disable reflinks).

When `"store_dir"` in `godot.json` is empty (`""`, recommended default), `gdpm` resolves a same-volume store automatically:

| Operating system | Default system store | Different drive / mount auto-shard | Fallback when root is not writable |
| --- | --- | --- | --- |
| **Windows** | `~/AppData/Local/gdpm/store` (same drive as home, typically `C:`) | `<Drive>:\.gdpm-store` (for example `D:\.gdpm-store` for `D:\Games\Proj`) | `<project_root>/.godot_pm/store` (auto-creates `.gdignore`) |
| **macOS** | `~/Library/gdpm/store` (main APFS volume) | `/Volumes/<VolumeName>/.gdpm-store` (external drive or secondary APFS volume) | `<project_root>/.godot_pm/store` |
| **Linux** | `~/.local/share/gdpm/store` (XDG data directory) | `<mount_point>/.gdpm-store` (separate partition mount or same Btrfs subvolume root) | `<project_root>/.godot_pm/store` |

**Resolution and probing strategy (`[Confirmed / RFC-04]`):**

1. **Explicit path wins**: A non-empty `store_dir` in `godot.json` (or `GDPM_STORE_DIR`) pins the store path. If it sits on a different volume from the project, `gdpm` warns and falls back to `copy` under `import_method = "auto"`.
2. **Same-volume capability probe**: Between `<store>/tmp/` and `<project_root>/.godot_pm/tmp/`, `gdpm` creates a zero-byte probe file, tests reflink then hardlink, and deletes the probe immediately.
   - This probe detects cross-partition paths, cross-mount paths, **Btrfs cross-subvolume boundaries**, FAT/exFAT, and read-only ACLs directly without fragile `/proc/mounts` parsing.
   - If the system store fails the probe, `gdpm` tries same-volume `.gdpm-store`. If that root is not writable (such as Linux `/` or a locked corporate volume root), it falls back to `<project_root>/.godot_pm/store` with `.godot_pm/.gdignore`.

---

## 3. Hybrid linking and materialization engine (`import_method`)

`import_method` in `godot.json` controls how managed dependencies materialize from CAS into `res://addons/<pkg>/`. Valid values are `"auto"` (default), `"clone"`, `"hardlink"`, `"copy"`, and `"virtual_link"`.

### 3.1 Materialization ladder for managed packages (`import_method = "auto"`)

First, `gdpm` creates a **real project-specific directory tree** under `res://addons/<pkg>/` so each project stores its own `.import` and `.uid` sidecars. Next, it materializes each immutable source file from same-volume CAS through this three-tier ladder:

1. **Tier 1: `clone` (CoW reflink, preferred)**
   - **C++ native core path (standalone binary, GDExtension, `Godot_mono`)**: On macOS APFS, calls `clonefile()` directly (supports single files and `<store>/trees/<tree_sha256>/` directory trees in kernel space with zero subprocesses). On Linux Btrfs/XFS, calls `ioctl(dst_fd, FICLONE, src_fd)`.
   - **Pure GDScript fallback path**: On macOS APFS for packages with `>= 32` files, assembles `<store>/tmp/tree_<nonce>/` and atomically renames it to `<store>/trees/<tree_sha256>/`, then clones the tree with one `cp -c -R` call (smaller packages batch `cp -c` via one `/bin/sh` response file). On Linux Btrfs/XFS, runs `cp --reflink=always -r` or one batched `/bin/sh` call.
   - **Benefits**: Zero extra disk blocks; kernel copy-on-write isolation means editing a project file **never** mutates the global CAS or other projects; Godot and exporters see ordinary files.
2. **Tier 2: `hardlink` (file hardlink)**
   - **C++ native core path**: On Windows NTFS, calls Win32 `CreateHardLinkW()` and `SetFileAttributesW(FILE_ATTRIBUTE_READONLY)` directly in microseconds (avoids the 8191-char command limit and PowerShell policy blocks, handles UTF-16 and `\\?\` long paths natively, and **needs no administrator or Developer Mode privileges**). On POSIX, calls `link()` and `chmod()`.
   - **Pure GDScript fallback path**: Never spawns `cmd /c mklink /H` per file on Windows NTFS. Pre-creates deduplicated parent directories, then runs one `powershell.exe -NoProfile -NonInteractive -EncodedCommand <base64>` reading UTF-8 paths via `[IO.File]::ReadAllLines($f, [Text.Encoding]::UTF8)` to invoke `New-Item -ItemType HardLink` (falling back to chunked `cmd /c` under 6000 chars if policy blocks PowerShell). On POSIX, runs one `/bin/sh` reading a response file to invoke `ln`.
   - **Benefits and limits:**
     - Exporters see ordinary files, eliminating macOS symlink loss (**#109075**).
     - **Filesystem constraint**: Works only on NTFS and native POSIX filesystems; **not supported on FAT or exFAT**.
     - **NTFS 1024-link cap**: One NTFS file supports at most 1024 hardlinks (1 CAS object plus 1023 project links). If one file hits the cap, that file falls back to `copy` without aborting the install.
3. **Tier 3: `copy` (byte copy and WASM sandbox fallback)**
   - Falls back to byte copy for explicit cross-volume `store_dir`, FAT/exFAT drives, NTFS 1024-link overflow, explicit `"import_method": "copy"`, or **WASM (Web editor OPFS / WASI virtual directories without host hardlink or symlink support)**.

### 3.2 Local development linking (`link: true`) and virtual layer (`virtual_link`)

Two workflows require directory-level pointers instead of file-level materialization:

- **Local development linking (`source: "local", link: true`)**: Maps `res://addons/<pkg>` live to a local source checkout (such as `../my_local_kit`) shared across multiple Godot projects.
- **Virtual-layer switching (`import_method = "virtual_link"`)**: Materializes an isolated copy under `.godot_pm/store/<pkg>@<ver>/` via reflink or hardlink, then points `res://addons/<pkg>` at it for instant version swaps.

Both modes use cross-platform directory-link operations inspired by `hi-godot/godot-ai` and pnpm on Windows:

- **macOS / Linux**: Calls `DirAccess.create_link(abs_source, abs_target)` (or `ln -s`) to create an absolute directory symlink.
- **Windows**: Runs `cmd /c mklink /J "<link_path>" "<target_path>"` to create an **NTFS directory junction**. Junctions work across local drives, **require no administrator or Developer Mode privileges**, and are recognized by `DirAccess.is_link()`.
- **Windows SMB / network share fallback**: NTFS junctions cannot target UNC/SMB shares. For network paths, try `DirAccess.create_link()` (reporting the elevation or Developer Mode requirement on failure) and fall back to directory copy if creation fails.

### 3.3 Cross-platform link capability matrix

| Mechanism | Target type | Cross-volume support | Windows privilege | Godot `DirAccess` behavior | Best use case |
| --- | --- | --- | --- | --- | --- |
| **CoW reflink** (`cp -c` / `cp --reflink=always`) | File (or tree clone) | No (same volume; Btrfs requires compatible mount/subvolume) | N/A (not NTFS) | Appears as ordinary file; isolated writes | Zero-overhead materialization on APFS, Btrfs, and XFS |
| **File hardlink** (`mklink /H` / `fsutil` / `ln`) | Files only | No (same NTFS/POSIX volume; no Btrfs cross-subvolume; no FAT/exFAT) | **None** | Appears as ordinary file; export-safe (avoids #109075) | Deduplication on Windows NTFS (1024-link cap) and Linux ext4 |
| **Directory junction** (`cmd /c mklink /J`) | Directories only | Local cross-drive (**no SMB shares**) | **None** | `is_link()` returns `true`; create with `mklink /J`, remove with `cmd /c rmdir` | Windows local `link: true` and `virtual_link` |
| **Symlink** (`DirAccess.create_link` / `ln -s`) | File or directory | Cross-volume and network paths | **Requires** admin or Developer Mode | Full support in `create_link()`, `is_link()`, and `read_link()` | macOS/Linux directory links and Windows network shares |

### 3.4 Store resolution and materialization fallback flow

```mermaid
flowchart TD
    Start["Start installing pkg@ver"] --> CheckSource{"Dependency type and import_method"}

    CheckSource -->|"source: local and link: true"| LocalLink{"Platform check"}
    LocalLink -->|"macOS / Linux"| PosixSym["DirAccess.create_link directory symlink"]
    LocalLink -->|"Windows local path"| WinJunc["cmd /c mklink /J NTFS directory junction"]
    LocalLink -->|"Windows SMB share"| WinSmb{"create_link succeeded?"}
    WinSmb -->|"Yes"| DoneLink["Local dev link complete"]
    WinSmb -->|"No (no elevation / Dev Mode)"| SyncCopy["Fallback to directory copy and warn"]
    PosixSym --> DoneLink
    WinJunc --> DoneLink
    SyncCopy --> DoneLink

    CheckSource -->|"Managed pkg auto / clone / hardlink / copy / virtual_link"| ResolveStore{"store_dir explicitly set?"}
    ResolveStore -->|"Yes"| UseExplicit["Use explicit store_dir"]
    ResolveStore -->|"No (auto per-volume)"| ProbeDefault{"System store same volume and linkable?"}
    ProbeDefault -->|"Yes"| UseSystem["Use system default CAS (AppData / Library / .local/share)"]
    ProbeDefault -->|"No (cross-drive or Btrfs subvolume)"| ProbeVol{"Same-volume .gdpm-store writable?"}
    ProbeVol -->|"Yes"| UseVol["Use {Drive}/.gdpm-store or {mount}/.gdpm-store"]
    ProbeVol -->|"No"| UseLocalFallback["Fallback to .godot_pm/store (write .gdignore)"]

    UseExplicit --> Ingest["Download ZIP -> verify SHA-256 -> ingest files to CAS"]
    UseSystem --> Ingest
    UseVol --> Ingest
    UseLocalFallback --> Ingest

    Ingest --> TargetDir{"virtual_link mode?"}
    TargetDir -->|"No (standard)"| RealDir["Materialize real dir in staging, then swap to res://addons/{pkg}/"]
    TargetDir -->|"Yes"| VirtualDir["Create .godot_pm/store/{pkg}@{ver}/ and link res://addons/{pkg}"]

    RealDir --> FileLadder["Batch materialize (import_method ladder)"]
    VirtualDir --> FileLadder

    FileLadder --> TryClone{"CoW reflink supported? (APFS / Btrfs / XFS)"}
    TryClone -->|"Yes"| DoClone["Batch clone (cp -c / cp --reflink=always)"]
    TryClone -->|"No"| TryHard{"Same volume and hardlink OK? (NTFS <= 1024 / POSIX)"}
    TryHard -->|"Yes"| DoHard["Batch hardlink (mklink /H / ln) + read-only flag"]
    TryHard -->|"No (cross-vol / FAT / cap hit)"| DoCopy["Fallback to byte copy"]

    DoClone --> Verify["Lock, record project refs, verify SHA-256"]
    DoHard --> Verify
    DoCopy --> Verify
```

---

## 4. Four mandatory link safety guards and engineering rules

Introducing hardlinks, symlinks, and NTFS junctions requires four mandatory guardrails across install, upgrade, uninstall, Git, and export flows:

### 4.1 Guard 1: mandatory `DirAccess.is_link()` guard against recursive wipe

Community project `hi-godot/godot-ai` (**Issue #185**) documented severe Windows junction data loss: naive recursive deletion (calling `DirAccess.get_directories_at()` and deleting children) follows a Windows junction or Unix symlink **into its target directory and wipes global storage or local source repos**.

Every delete, overwrite, rollback, or `eject` path in `gdpm` must execute this safe removal protocol before touching any directory:

```mermaid
flowchart LR
    Target["Target path abs_path"] --> Exists{"Path exists?"}
    Exists -->|"No"| EndNoop["Skip"]
    Exists -->|"Yes"| IsLink{"DirAccess.is_link(abs_path)"}
    IsLink -->|"true (symlink or Windows junction)"| CheckOS{"OS and link type"}
    CheckOS -->|"Windows junction"| WinRmdir["Run cmd /c rmdir abs_path (RemoveDirectoryW unlinks reparse point only)"]
    CheckOS -->|"POSIX or file/dir symlink"| PosixRm["Call DirAccess.remove_absolute(abs_path) to remove link only"]
    IsLink -->|"false (real directory)"| SafeRecurse["Recurse children; re-check DirAccess.is_link() before every subdir"]
    WinRmdir --> Done["Safe removal complete (target untouched)"]
    PosixRm --> Done
    SafeRecurse --> Done
```

- **Hard requirement**: `DirAccess.is_link(path)` returns `true` for symlinks on macOS and Linux and for NTFS junctions on Windows. When it returns `true`, **never enumerate children**.
- **Per-level recursion guard**: Even inside a real `res://addons/<pkg>/` directory, re-check `DirAccess.is_link()` on every nested subdirectory so embedded links can never be traversed and wiped.

### 4.2 Guard 2: CAS trust-domain isolation, read-only hardlinks, and `gdpm eject`

Under hardlinking, editing a file inside one project mutates the shared inode for every project on that volume. Also, if global `store_dir` is writable by untrusted users, tampering with cached objects compromises every project.

- **CAS trust-domain permissions**: Create `<store>/` accessible only to the current OS user (POSIX `0700`; Windows ACL restricted to current user and SYSTEM). Mark immutable objects in `files/` read-only (POSIX `0444` or `0400`; Windows `attrib +R`).
- **Windows read-only unlink rule**: On POSIX, permissions live on the inode, so marking the CAS object read-only protects all hardlinks while unlinking still depends only on parent directory write access. On Windows NTFS, hardlinks share attributes and **`DirAccess.remove_absolute()` fails on read-only files**. When removing or overwriting a hardlink on Windows, clear the read-only bit, delete the project hardlink, and **immediately restore `+R` on the CAS object** so sibling projects sharing that inode stay protected.
- **Supported local editing via `gdpm eject <pkg>`:**
  - When you need to patch a managed third-party package locally, run:

    ```bash
    godot --headless --script res://addons/gdpm/cli.gd -- eject <pkg>
    ```

  - **Workflow (`[Confirmed / RFC-04]`):**
    1. Copy `res://addons/<pkg>/` to a temp directory as writable physical files (dereferencing contents first if the package was a `virtual_link` or junction).
    2. Remove the original link or hardlink tree using the Guard 1 `DirAccess.is_link()` protocol.
    3. Move the standalone writable copy atomically back to `res://addons/<pkg>/` and record the package in `.godot_pm/ejected.json` so subsequent plain `install` runs do not overwrite local edits unless `--force` or `uneject` is passed.

### 4.3 Guard 3: `.gitignore` protection and Windows symlink text-file pitfall

As `hi-godot/godot-ai` proved, committing symlinks to Git causes checkouts on Windows machines without Developer Mode to materialize **plain text files containing the target path**. Godot immediately fails to parse those files as GDScript, and automated repair scripts trigger conflicts during `git rebase`.

- **Mandatory Git boundary:**
  - Add every managed third-party `res://addons/<pkg>/` (whether reflink, hardlink, junction, or symlink) and `.godot_pm/` to `.gitignore`. Let each workstation and CI run rebuild them with `gdpm install` or `ci-install`.
  - Allow project-local internal plugins explicitly via `!addons/my_internal_plugin/`.
  - See [CLI and CI/CD](./cli-and-ci.md) for complete `.gitignore` and `.gitattributes` (Git LFS) templates.

### 4.4 Guard 4: pre-export dereference and case audit (`gdpm export-prepare`)

When a project uses `import_method = "virtual_link"` or `source: "local", link: true`, run this command before cross-platform exports (especially macOS `.app` builds):

```bash
godot --headless --script res://addons/gdpm/cli.gd -- export-prepare
```

This command (also callable as a pre-export hook) enforces two checks:

1. **Native library dereference and missing-binary gate (Godot Issue #109075)**: Scans `res://addons/` for `DirAccess.is_link() == true` entries containing `.gdextension`, `.framework`, `.dylib`, `.so`, or `.dll`, and materializes them as real directories with reflinks or copied files. Also parses `[libraries]` in `.gdextension` for `--platform <target>` and fails early if any required binary is missing.
2. **Case-sensitivity audit (Godot Issue #119526)**: Checks link names, real targets, and internal paths under `res://addons/<pkg>` for case-only mismatches, catching issues hidden on macOS/Windows before they break Linux exports or runtimes.

> **State restoration (`[Confirmed / RFC-04]`)**: Disposable CI workspaces can dereference in place before export. On local workstations, `--restore` (or automatic post-export restoration) restores the original links from `.godot_pm/export_backup.json` so your `link: true` setup stays intact.

---

## 5. Storage operations and garbage collection (`store status` / `verify` / `prune`)

> [!IMPORTANT]
> This section specifies the **`[Confirmed / RFC-04]`** design for `gdpm store status`, `verify`, and `prune`.

### 5.1 Core trap: why `st_nlink == 1` breaks generic GC

Hardlink-only stores often run naive GC by deleting CAS objects whose link count is `st_nlink == 1` (Windows `nNumberOfLinks == 1`), assuming every referencing project increments the count.

**That assumption fails completely for `gdpm`'s preferred CoW reflink mode (macOS APFS `clonefile` / `cp -c`, Linux Btrfs/XFS `FICLONE` / `cp --reflink=always`):**

- **Reflinks allocate independent inodes** that share data extents underneath without incrementing the CAS object's `st_nlink`.
- Whether 0 or 50 active Godot projects clone a CAS file via reflink, its `st_nlink` stays **`1`**.
- Deleting `st_nlink == 1` objects on APFS or Btrfs wipes every cached object in active use, forcing every future install, reinstall, and `gdx` run to re-download everything.

### 5.2 `[Confirmed / RFC-04]` Project reference registry, reachability mark-and-sweep, and TTL grace period

To handle **reflinks**, **hardlinks**, and **`gdx` cache reuse** safely, each volume CAS separates the global object table from per-project reference shards (aligned with `cas-project-refs.schema.json` in [JSON Schema Spec](./json-schema.md)):

- **Global object index `<store>/index.json`** (paired with `index.bin` or `index.mmap` binary cache):

<!-- gdpm:schema=none -->

```json
{
  "schema_version": 1,
  "store_id": "vol-apfs-disk3s1",
  "objects": {
    "<sha256_hex>": {
      "size": 1048576,
      "ingested_at": "2026-10-01T08:00:00Z",
      "last_used_at": "2026-10-15T12:30:00Z"
    }
  }
}
```

- **Per-project reference shard `<store>/projects/<proj_root_sha256>.json`** (only this small file is overwritten on normal installs):

<!-- gdpm:schema=cas-project-refs -->

```json
{
  "schema_version": 1,
  "project_root": "/Users/dev/games/my-godot-game",
  "lockfile": "/Users/dev/games/my-godot-game/godot-lock.json",
  "lockfile_sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "last_seen_at": "2026-10-15T12:30:00Z",
  "referenced_hashes": [
    "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
    "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"
  ],
  "referenced_trees": [
    "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd"
  ]
}
```

**Reference tracking and `trees/` reclamation**: Each `gdpm install`, `gdpm ci-install`, `gdpm add`, or `gdx` run reusing the CAS atomically writes `<store>/projects/<proj_hash>.json` (with both `referenced_hashes` and `referenced_trees`) without rewriting the global index. Under `<store>/.lock`, `gdpm store prune` aggregates every `projects/*.json`, sweeps unreferenced `files/` objects, and deletes any `trees/<tree_sha256>/` absent from `referenced_trees` once past the grace and active-write windows.

**`gdpm store prune` mark-and-sweep algorithm with dual safety locks:**

```mermaid
flowchart TD
    Start["Run gdpm store prune (default TTL = 14 days)"] --> ScanProj["Scan all registered projects and gdx cache manifests"]
    ScanProj --> CheckExist{"Project root and godot-lock.json still exist?"}
    CheckExist -->|"No (deleted or moved)"| DropProj["Remove stale record from projects registry"]
    CheckExist -->|"Yes"| HashChanged{"lockfile_sha256 changed?"}
    HashChanged -->|"Yes"| Reparse["Re-parse godot-lock.json and refresh referenced_hashes"]
    HashChanged -->|"No"| KeepRefs["Reuse stored referenced_hashes"]
    Reparse --> UnionLive["Add hashes to live_set"]
    KeepRefs --> UnionLive
    DropProj --> NextObj["Scan all CAS objects under files/"]
    UnionLive --> NextObj

    NextObj --> InLive{"Hash in live_set?"}
    InLive -->|"Yes"| Retain["Keep object"]
    InLive -->|"No"| CheckNlink{"OS link_count > 1?"}
    CheckNlink -->|"Yes (unregistered active hardlink)"| RetainWarn["Keep object and warn about unregistered hardlink"]
    CheckNlink -->|"No (orphaned reflink or link_count == 1)"| CheckTTL{"Older than 10-min window and past TTL or --force?"}
    CheckTTL -->|"No (grace period protects branch switches)"| RetainGrace["Keep during grace period"]
    CheckTTL -->|"Yes"| Sweep["Delete CAS object and index entry, add to reclaimed bytes"]
```

- **Dual safety lock**: Even if a project was copied manually without registering in `index.json`, GC never deletes any object whose OS `link_count > 1`.
- **10-minute active-write protection window**: `store prune` acquires `<store>/.lock` first and unconditionally skips any object whose `mtime` is under **10 minutes** old, even under `--force` or `--max-age 0`, preventing races against concurrent installs still registering references.
- **14-day TTL grace period**: Protects developers switching Git branches or temporarily unmounting external drives. CI and low-disk machines can pass `--max-age 0` or `--force` (subject to the 10-minute window) and preview deletions with `--dry-run`.

### 5.3 `store status` and `store verify` contract

| Command | Purpose | Core behavior and output (`[Confirmed / RFC-04]`) |
| --- | --- | --- |
| `gdpm store status` | Inspect per-volume and global store health | Reports each volume's CAS path, filesystem type, active mode (`clone`, `hardlink`, `copy`), object count, logical size vs physical usage (dedup ratio), active registered projects, and reclaimable bytes. Supports `--json`. |
| `gdpm store verify` | Audit integrity and permissions | Full mode recomputes SHA-256 and checks permissions for every file. Supports `--fast` (existence and `size` only), `--quarantine` (isolate corrupt objects), and `--repair` (re-fetch). |
| `gdpm store prune` | Garbage-collect unreferenced objects | Runs the locked Section 5.2 mark-and-sweep pass with a 14-day TTL and 10-minute active-write window. Supports `--dry-run`, `--max-age <days>`, `--force`, and `--all-volumes`. |

---

## 6. Related documentation and confirmed engineering decisions

- **Install pipeline and editor hot-reload ordering**: [System Architecture](./architecture.md) (covers `DirAccess.create_temp("gdpm_", true)`, `EditorFileSystem.scan()`, and `is_scanning()` guards).
- **Full `godot.json` and `godot-lock.json` schemas**: [Manifests and Resolution](./manifests-and-resolution.md).
- **How `gdx` reuses same-volume CAS and global cache**: [`gdx` Runner](./gdx-runner.md).
- **Complete CLI flags plus `.gitignore` and `.gitattributes` templates**: [CLI and CI/CD](./cli-and-ci.md).

### Approved summary

| ID | Topic | Final decision |
| --- | --- | --- |
| **ST-1** | CAS sharding, locking, and atomic writes | Native **SHA-256**, 256-bucket `files/<sha256[0:2]>/<sha256[2:]>`, `tmp/` verification plus atomic `rename`, and `<store>/.lock` cross-process lock |
| **ST-2** | Cross-volume / Btrfs probing and batch materialization | Zero-byte probe file tests reflink and hardlink; single batch script creates links; Windows restores CAS `+R` after deleting a read-only hardlink |
| **ST-3** | Reflink-safe GC (RFC-04) | Project reference registry (`index.json` atomic swap) + reachability mark-and-sweep + `link_count > 1` safety lock + 14-day TTL + 10-minute active-write guard |
| **ST-4** | `eject` and `export-prepare` state tracking | `.godot_pm/ejected.json` and `.godot_pm/export_backup.json` track ejected packages and pre-export link states, supporting `--restore` |
