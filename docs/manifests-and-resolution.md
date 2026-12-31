# Manifest specification, deterministic lockfile, and flat dependency resolution

> **Document status**: Implemented and verified by the `T1–T93` automated gate (authoritative schemas in `schemas/v1/`). · [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [简体中文](./zh-CN/manifests-and-resolution.md)
> **Target engine**: Godot 4.7.2 (one core, eleven targets: C++20 native core plus pure GDScript fallback)
> **Legend**: This document distinguishes **`[Baseline]`** (core conventions from the reference design) from **`[Confirmed Spec]`** (finalized engineering details covering RFC-01 schemas and solver behavior).

Related docs: [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [System Architecture](./architecture.md) · [JSON Schema Spec](./json-schema.md) · [Storage and Linking](./storage-and-linking.md) · [Multi-Registry Adapters](./registries.md) · [`gdx` Runner](./gdx-runner.md) · [CLI and CI/CD](./cli-and-ci.md) · [Security and Roadmap](./security-and-roadmap.md)

---

## 1. Manifest file `godot.json` specification

`godot.json` plays the role of npm's `package.json` and `GodotEnv`'s `addons.json` `[Baseline]`. It describes metadata, engine compatibility, dependencies, registry routing, storage materialization policy, and restricted permission allowlists for both **game projects** and **plugin or CLI tool packages**.

- **Game project root**: Commit `godot.json` and `godot-lock.json` to Git. Exclude managed third-party `res://addons/<pkg>/` and `.godot_pm/` from version control (see [CLI and CI/CD](./cli-and-ci.md)).
- **Plugin or tool package root**: Keep `godot.json` alongside Godot's native `plugin.cfg` to declare dependency constraints, runnable tool entry points (`bin`), and native binary allowlists (`executable_paths`).

### 1.1 Game project `godot.json` example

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
    "dialogue_manager": {
      "source": "github",
      "repo": "nathanhoad/godot_dialogue_manager",
      "version": "^3.4.0",
      "subfolder": "addons/dialogue_manager",
      "auto_enable": false
    },
    "ai_core": {
      "source": "registry",
      "version": "~1.2.0"
    },
    "my_local_kit": {
      "source": "local",
      "path": "../my_local_kit",
      "link": true
    }
  },
  "overrides": {
    "shared_math": "2.1.0"
  }
}
```

### 1.2 Plugin and CLI tool `godot.json` extension example

Tool packages invoked by `gdx`, `gdpm exec`, or `gdpm dlx` add `bin`, `requires_editor`, and `executable_paths` on top of the base fields `[Baseline]`:

<!-- gdpm:schema=godot -->

```json
{
  "name": "godot-scene-migrator",
  "version": "1.3.0",
  "godot_version": ">=4.7.0 <5.0.0",
  "dependencies": {
    "scene_ast_utils": {
      "source": "registry",
      "version": "^1.0.0"
    }
  },
  "bin": {
    "scene-migrator": "bin/migrator_cli.gd"
  },
  "requires_editor": false,
  "executable_paths": [
    "bin/linux/helper_tool"
  ]
}
```

### 1.3 Top-level field reference

| Field | Type | Required | Default | Status | Description and constraints |
| :--- | :--- | :---: | :--- | :---: | :--- |
| `$schema` | `string` | No | `""` | `[Confirmed Spec]` | Optional Draft 2020-12 JSON Schema URI or local path (such as `./.godot_pm/schemas/godot.schema.json`) for IDE completion and static validation. **Excluded from `manifest_hash`** so switching between local and remote schema paths never causes lockfile drift (see [JSON Schema Spec](./json-schema.md)). |
| `name` | `string` | Yes | - | `[Baseline]` | Unique project or package identifier. Use `^[a-z0-9][a-z0-9_-]{0,63}$` (lowercase only to avoid cross-platform export `Case mismatch` warnings, Issue `#119526`). |
| `version` | `string` | Yes | - | `[Baseline]` | Package SemVer 2.0.0 version (such as `1.0.0` or `1.3.0-rc.1`). For plugins, match the `version` field in `plugin.cfg`. |
| `godot_version` | `string` | No | `">=4.7.0 <5.0.0"` | `[Baseline]` | Compatible Godot engine SemVer range. The solver filters out incompatible candidates using the host engine version (such as `4.7.2`). |
| `engine_flavor` | `string` | No | `"any"` | `[Confirmed Spec]` | Target engine build flavor: `"any"` (standard and .NET), `"standard"` (C++ and GDScript), or `"mono"` (requires `Godot_mono` / .NET). Prevents installing C#-only plugins into standard Godot builds. |
| `runtime` | `string` | No | `"gdscript"` | `[Confirmed Spec]` | Primary package runtime: `"gdscript"`, `"csharp"`, `"cpp"` (GDExtension native library), `"wasm"` (includes WebAssembly modules), or `"hybrid"`. Used by review dialogs, export preflight checks, and binary matrix checks. |
| `install_root` | `string` | No | `"res://addons"` | `[Baseline]` | Flat installation root for managed dependencies. Only relative `res://` paths are allowed; `..` and absolute filesystem paths are rejected. |
| `cache_dir` | `string` | No | `".godot_pm/cache"` | `[Baseline]` | Project-local cache directory for metadata and temporary downloads. Auto-initialized with an empty `.gdignore` file so the editor ignores it. |
| `store_dir` | `string` | No | `""` | `[Baseline]` | Global CAS storage path. Leave empty `""` to auto-select per disk volume (see [Storage and Linking](./storage-and-linking.md)). Setting an explicit path pins the store (falling back to `copy` across volumes). |
| `import_method` | `string` | No | `"auto"` | `[Baseline]` | Materialization strategy from CAS to `install_root`: `"auto"` (`clone` -> `hardlink` -> `copy`), `"clone"`, `"hardlink"`, `"copy"`, or `"virtual_link"`. |
| `registries` | `object` | No | `{}` | `[Baseline]` | Named registry map (`alias -> endpoint URL`). `"default"` is used for `source: "registry"` (`gdpm init` sets `https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json`; clear it with `--no-default-registry` or override via `GDPM_DEFAULT_REGISTRY` / `.gdpmrc`). `"assetlib"` points to the legacy Asset Library API. |
| `dependencies` | `object` | No | `{}` | `[Baseline]` | Runtime and core plugin dependencies keyed by install folder `<pkg_id>` (installed to `<install_root>/<pkg_id>/`). Each value is a dependency descriptor object. |
| `dev_dependencies` | `object` | No | `{}` | `[Confirmed Spec]` | Development and test dependencies (such as GUT or linters), with the same schema as `dependencies`. Solved together with `dependencies` to prevent global `class_name` collisions, and skippable via `ci-install --production` or `export-prepare`. |
| `overrides` | `object` | No | `{}` | `[Baseline]` | Conflict resolution map used by the root project to pin a transitive dependency's version or replace its source (see Section 4.4). |
| `bin` | `object` | No | `{}` | `[Baseline]` | Plugin or tool author field mapping `<cmd_name> -> <relative_path.gd>` for `gdx` and `gdpm exec` (see [`gdx` Runner](./gdx-runner.md)). |
| `requires_editor` | `boolean` | No | `false` | `[Baseline]` | Plugin or tool author field declaring whether `bin` requires `EditorInterface` (short-lived `--headless --editor` mode). Triggers a prominent warning on first remote run. |
| `executable_paths` | `string[]` | No | `[]` | `[Baseline]` | Plugin or tool author field listing package-relative paths eligible for POSIX `+x` permissions (GDExtension helpers or platform tools). `gdpm` bans arbitrary `postinstall` scripts and only marks allowlisted files executable after confirmation. |
| `resource_pack` | `string` | No | `""` | `[Confirmed Spec]` | Optional tool author field declaring a bundled `.pck` or `.zip` relative path for `gdx` preflight validation and Mode 2 dynamic resource-pack mounting (see [`gdx` Runner](./gdx-runner.md)). |

### 1.4 Dependency descriptor fields (`dependencies.<pkg_id>`)

| Field | Type | Applies to `source` | Default | Status | Description and constraints |
| :--- | :--- | :--- | :--- | :---: | :--- |
| `source` | `string` | All | `"registry"` | `[Baseline]` | Source adapter: `github`, `registry`, `local`, `assetlib`, or `asset_store` (experimental reservation). |
| `repo` | `string` | `github` | - | `[Baseline]` | GitHub repository slug `owner/repo` (such as `nathanhoad/godot_dialogue_manager`). |
| `registry` | `string` | `registry` | `"default"` | `[Confirmed Spec]` | Key in top-level `registries`, allowing one project to mix private team indexes with public indexes. |
| `version` | `string` | `github` / `registry` / `assetlib` / `asset_store` | - | `[Baseline]` | SemVer 2.0.0 range expression (such as `^3.4.0`, `~1.2.0`, `>=1.0.0 <2.0.0`, or `1.5.2`). Optional for `local`. |
| `asset_id` | `string` | `assetlib` | - | `[Confirmed Spec]` | Numeric asset ID in the legacy Godot Asset Library to eliminate name-search ambiguity. |
| `store_url` | `string` | `asset_store` | - | `[Confirmed Spec]` | New Godot Asset Store asset URL (`https://store.godotengine.org/asset/{publisher}/{slug}/`), reserved for bridge registration. |
| `subfolder` | `string` | Remote archives | `""` | `[Baseline]` | Subdirectory relative path to extract after unpacking and stripping any single wrapping folder (such as `addons/dialogue_manager`). Cannot contain `..` or start with `/`. |
| `exclude` | `string[]` | Remote archives | `[]` | `[Confirmed Spec]` | Package-relative glob patterns to omit before materialization (such as `["examples/**", "docs/**"]`). Synced with unchecked items in the editor review tree, written to `extraction.exclude` in the lockfile, and included in `manifest_hash`. |
| `auto_enable` | `boolean` | All | `false` | `[Baseline]` | Whether to enable the editor plugin after installation. **Must default to `false`** so unreviewed `@tool` or `EditorPlugin` scripts never execute automatically inside the editor. |
| `path` | `string` | `local` | - | `[Baseline]` | Path to a local plugin directory. Prefer a path relative to the project root (such as `../my_local_kit`) so the repository stays portable. |
| `link` | `boolean` | `local` | `false` | `[Baseline]` | When `true`, links the directory (`DirAccess.create_link()` symlink on macOS/Linux, `cmd /c mklink /J` junction on Windows). When `false`, copies files. |

### 1.5 Path and naming security checks

Run static checks when parsing `godot.json`, and abort on any failure:

1. **Package ID (`<pkg_id>`) and canonical folder name checks.** Allow only `[a-z0-9_-]`, forbid leading `.` or `-`, and forbid `/`, `\`, or `..`. Reject case-only package ID collisions inside one project (avoiding overwrites on macOS/Windows and export `Case mismatch` warnings, `#119526`). Because many Godot plugins hardcode `res://addons/<canonical_name>/...` in code and `.tscn` files, emit a loud warning (error under `--strict`) when a key in `dependencies` differs from the upstream `godot.json.name` or final `subfolder` segment instead of renaming silently.
2. **Path sandbox constraints.** `subfolder`, `exclude[*]`, `bin.*`, `executable_paths[*]`, and `resource_pack` must all be normalized paths inside the package root. `install_root` must stay inside `res://`.
3. **Dependency confusion prevention.** Never fall back silently from a private registry alias to `"default"` or another source when a package is missing. Abort immediately with `ERR_SOURCE_CONFLICT` (exit code `3`) whenever two sources claim the same package name ambiguously.
4. **Zero embedded credentials.** Do not place plaintext tokens or passwords in `registries` URLs. Supply credentials via environment variables or Git-ignored `.gdpmrc` (see [Multi-Registry Adapters](./registries.md)).

---

## 2. Deterministic lockfile `godot-lock.json` specification (Spec Gap #1)

`godot-lock.json` records the deterministic result of dependency resolution `[Baseline]` so every operating system, branch, and CI runner installs **byte-for-byte identical** packages.

> **Specification boundaries**:
>
> - **`[Baseline]`**: The lockfile must store the exact SemVer version, final archive URL, archive SHA-256 digest, subdirectory stripping settings, transitive dependencies, and file-level integrity hashes for CAS validation.
> - **`[Confirmed Spec]`**: The full `lockfile_version: 1` JSON structure, field names, `manifest_hash` drift check, and `files` (SHA-256) map below are finalized under RFC-01.

### 2.1 `godot-lock.json` (`lockfile_version: 1`) full example `[Confirmed Spec]`

<!-- gdpm:schema=lock -->

```json
{
  "gdpm_version": "0.1.0",
  "godot_version_constraint": ">=4.7.0 <5.0.0",
  "lockfile_version": 1,
  "manifest_hash": "sha256:9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
  "packages": {
    "ai_core": {
      "auto_enable": false,
      "bin": {},
      "dependencies": {
        "shared_math": "^2.0.0"
      },
      "download": {
        "archive_sha256": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        "url": "https://github.com/org/ai-core/releases/download/v1.2.4/ai_core-1.2.4.zip"
      },
      "extraction": {
        "exclude": [],
        "executable_paths": [],
        "strip_single_root": true,
        "subfolder": "addons/ai_core"
      },
      "files": {
        "ai_core.gd": {
          "executable": false,
          "sha256": "1111111111111111111111111111111111111111111111111111111111111111",
          "size": 4820
        },
        "ai_core.gd.uid": {
          "executable": false,
          "sha256": "2222222222222222222222222222222222222222222222222222222222222222",
          "size": 31
        },
        "plugin.cfg": {
          "executable": false,
          "sha256": "3333333333333333333333333333333333333333333333333333333333333333",
          "size": 215
        }
      },
      "godot_version": ">=4.7.0 <5.0.0",
      "overridden": false,
      "requires_editor": false,
      "resolved_from": {
        "registry": "default",
        "registry_url": "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json"
      },
      "source": "registry",
      "version": "1.2.4"
    },
    "dialogue_manager": {
      "auto_enable": false,
      "bin": {},
      "dependencies": {},
      "download": {
        "archive_sha256": "2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae",
        "url": "https://github.com/nathanhoad/godot_dialogue_manager/archive/refs/tags/v3.4.2.zip"
      },
      "extraction": {
        "exclude": ["examples/**"],
        "executable_paths": [],
        "strip_single_root": true,
        "subfolder": "addons/dialogue_manager"
      },
      "files": {
        "plugin.cfg": {
          "executable": false,
          "sha256": "4444444444444444444444444444444444444444444444444444444444444444",
          "size": 268
        }
      },
      "godot_version": ">=4.7.0 <5.0.0",
      "overridden": false,
      "requires_editor": false,
      "resolved_from": {
        "repo": "nathanhoad/godot_dialogue_manager",
        "tag": "v3.4.2"
      },
      "source": "github",
      "version": "3.4.2"
    },
    "my_local_kit": {
      "auto_enable": false,
      "dependencies": {},
      "link": true,
      "local_path": "../my_local_kit",
      "source": "local",
      "version": "0.0.0-local"
    },
    "shared_math": {
      "auto_enable": false,
      "bin": {},
      "dependencies": {},
      "download": {
        "archive_sha256": "4e07408562bedb8b60ce05c1decfe3ad16b72230967de01f640b7e4729b49fce",
        "url": "https://github.com/org/shared-math/releases/download/v2.1.0/shared_math-2.1.0.zip"
      },
      "extraction": {
        "exclude": [],
        "executable_paths": [],
        "strip_single_root": true,
        "subfolder": "addons/shared_math"
      },
      "files": {
        "math_ext.gd": {
          "executable": false,
          "sha256": "5555555555555555555555555555555555555555555555555555555555555555",
          "size": 1920
        }
      },
      "godot_version": ">=4.7.0 <5.0.0",
      "overridden": true,
      "requires_editor": false,
      "resolved_from": {
        "registry": "default",
        "registry_url": "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json"
      },
      "source": "registry",
      "version": "2.1.0"
    }
  },
  "root_dependencies": {
    "ai_core": "~1.2.0",
    "dialogue_manager": "^3.4.0",
    "my_local_kit": "local:../my_local_kit"
  }
}
```

### 2.2 Lockfile field specification

| Field path | Type | Description |
| :--- | :--- | :--- |
| `lockfile_version` | `integer` | Lockfile format version, fixed at `1`. Future breaking formats increment this integer; clients reject unknown versions and instruct you to upgrade `gdpm`. |
| `gdpm_version` | `string` | Version of `gdpm` that generated the lockfile. Informational only; does not trigger reinstalls. |
| `godot_version_constraint` | `string` | Engine constraint copied from `godot.json`'s `godot_version` when the lockfile was generated. |
| `manifest_hash` | `string` | SHA-256 of the normalized resolution-affecting subset of `godot.json` (`godot_version`, `engine_flavor`, `install_root`, `registries`, `dependencies`, `dev_dependencies`, and `overrides`, including `exclude`). Detects drift between manifest and lockfile quickly. |
| `root_dependencies` | `object` | Snapshot of direct constraints from the root manifest (`pkg_id -> range_or_local_ref`), distinguishing direct from transitive packages. |
| `packages.<pkg_id>` | `object` | Complete flattened dependency table (direct and transitive). Each key matches `res://addons/<pkg_id>/`. |
| `packages.<pkg_id>.version` | `string` | Exact resolved SemVer version (no `^` or `~` range operators). |
| `packages.<pkg_id>.dev` | `boolean` | Marks packages reachable only through `dev_dependencies`, used by `ci-install --production` and export trimming. |
| `packages.<pkg_id>.source` | `string` | Source adapter type (`registry`, `github`, `assetlib`, `asset_store`, or `local`). |
| `packages.<pkg_id>.resolved_from` | `object` | Provenance metadata (`repo`, `tag`, `commit_sha`, `registry_url`, `asset_id`) for auditing, source consistency checks, and tag drift detection. |
| `packages.<pkg_id>.download` | `object` | Exact download `url` (without credentials) and whole-archive `archive_sha256` (64-character lowercase hex). |
| `packages.<pkg_id>.extraction` | `object` | Extraction settings: `strip_single_root` (mirrors `open_asset(file, true)` in `editor_asset_installer.cpp`), `subfolder`, `exclude` glob list, and allowlisted `executable_paths`. |
| `packages.<pkg_id>.dependencies` | `object` | Direct transitive dependencies declared by the package (`dep_id -> semver_range`), used to reconstruct the graph and check conflicts. |
| `packages.<pkg_id>.overridden` | `boolean` | `true` when root `overrides` forced this package's final version or source. |
| `packages.<pkg_id>.files` | `object` | **File-level CAS integrity map**: keys are `/`-separated paths relative to `res://addons/<pkg_id>/`; values contain `sha256` (64-char lowercase hex computed via native C++ `HashingContext.HASH_SHA256`), `size` (bytes), and `executable` (boolean). |

### 2.3 Two-layer integrity verification and `local` dependency rules

1. **Two-layer SHA-256 verification:**
   - **Transport layer (`archive_sha256`)**: Verifies the downloaded ZIP digest to block silent GitHub tag or release overwrites and man-in-the-middle tampering `[Baseline]`. For dynamic GitHub tag archives where upstream compressor upgrades change archive bytes, `gdpm` pairs `resolved_from.commit_sha` with full `files.*.sha256` checks to separate harmless recompression drift warnings from content tampering (see [Multi-Registry Adapters](./registries.md) §3.2).
   - **Storage and materialization layer (`files.*.sha256`)**: Uses native C++ `HashingContext.HASH_SHA256` (mbedTLS, avoiding slow scripted SHA-512) to verify every file on CAS ingestion and materialization into `res://addons/<pkg>/` (see [Storage and Linking](./storage-and-linking.md)).
2. **Rules for `source: "local"` in lockfiles and CI** `[Confirmed Spec]`:
   - Records only relative `local_path`, `link`, and declared transitive `dependencies`. Omits host absolute paths and volatile `files` hashes so local edits do not spam lockfile diffs.
   - **Nested `local` path anchoring and cycle detection in monorepos**: When local package A declares a relative `source: "local"` dependency B, resolve B's `path` relative to **A's `godot.json` parent directory** (never the process `cwd` or root project). Track visited `canonical_path` entries to prevent infinite recursion through nested folders or symlink loops.
   - Any remote transitive dependencies declared inside a local package still enter flat resolution and lock normally in `packages`.
   - **CI behavior**: `ci-install` materializes or links relative paths that exist in a monorepo checkout. In standalone repo CI where `local_path` is absent, `ci-install` fails fast with exit code `6` instead of silently skipping a dependency.

### 2.4 Deterministic serialization and byte-for-byte cross-runtime parity `[Confirmed Spec]`

To stop lockfile churn across teams and keep the C++20 core and pure GDScript fallback **100% byte-for-byte identical**:

- **Godot 4.x `JSON.parse_string()` integer coercion invariant**: Godot 4.x parses every JSON number as `float`, so integer `1` would serialize back as `1.0` and break cross-runtime parity. Before writing output, the pure GDScript core must explicitly coerce every schema-defined integer field (`lockfile_version`, `size`, `exit_code`, `schema_version`, `duration_ms`, and similar fields) using `int()`.
- **Recursive lexicographical key sorting (RFC 8785 style)**: Both C++20 and GDScript sort all object keys recursively by UTF-8 code point order (GDScript calls `JSON.stringify(lock_data, "  ", true)` with `sort_keys = true`).
- **Fixed encoding, indentation, and newlines**: Always UTF-8 without BOM, 2-space indentation, LF (`\n`) line endings, and a single trailing newline (matching `.gitattributes`).
- **No volatile metadata**: Never write `generated_at` timestamps or machine-specific absolute paths into the lockfile.
- **Strict read-only CI mode**: `ci-install` compares `manifest_hash` against `godot.json` first and exits non-zero on mismatch without modifying `godot-lock.json`.

---

## 3. Interoperability with Godot 4.7.2 native metadata

### 3.1 Coexistence of `godot.json` and `plugin.cfg` `[Baseline]`

`gdpm` does not replace Godot's native `plugin.cfg`. Each file owns distinct metadata:

| Dimension | `plugin.cfg` (Godot native) | `godot.json` (`gdpm` manifest) |
| :--- | :--- | :--- |
| Consumer | Godot editor plugin system (`ProjectSettings` / `EditorPlugin`) | `gdpm` core and `gdx` runner |
| Responsibility | Editor display name, description, author, version, and `EditorPlugin` script path | Engine version range, transitive dependencies, registries, storage policy, `bin` entries, `requires_editor`, `executable_paths` |
| Presence | Required only for editor plugins (plain script libraries and CLI tools can omit it) | Used by all projects, libraries, editor plugins, and `gdx` tools managed by `gdpm` |
| Version sync | `version="x.y.z"` under `[plugin]` | Top-level `"version": "x.y.z"` (`gdpm pack` fails if they diverge) |

### 3.2 `.uid` and `.import` sidecar management and `gdpm pack` rules `[Baseline]`

From Godot 4.4 through 4.7.2, scripts and shaders generate `.gd.uid` and `.shader.uid` sidecars alongside `.import` files for binary assets (`.png`, `.glb`), and Godot recommends committing `.uid` files to Git. When a project ignores managed `res://addons/<pkg>/` directories, a conflict arises:

> If an upstream plugin ZIP omits `.uid` and `.import` files, developer A and developer B generate **different random UIDs** when opening the project. Any `uid://` reference saved inside host scenes (`.tscn`) or resources (`.tres`) then breaks across machines or creates noisy diffs.

`gdpm` resolves this on both the publish and consume sides `[Baseline]`:

1. **Publish side (`gdpm pack`):**
   - Scans the plugin directory before creating the release archive to check that scripts, shaders, and binary assets include editor-generated `.uid` and `.import` files.
   - Emits a warning on missing sidecars (or aborts under `--strict`), advising authors to import the plugin once in Godot before packing so downstream consumers share identical UIDs.
   - Excludes temporary caches (`.godot/`, `.godot_pm/`) and checks that `godot.json` and `plugin.cfg` versions match.
2. **Consume side (deterministic UID synthesis and isolated re-import):**
   - **Deterministic `.uid` synthesis**: For legacy GitHub repositories that omit `.gd.uid` or `.shader.uid`, after materialization and before `EditorFileSystem.scan()`, `gdpm` hashes `SHA-256("<pkg_id>/<rel_path>")`, truncates it to a valid 63-bit positive integer (clamping `0` or `ResourceUID.INVALID_ID` to `1`), formats it via `ResourceUID.id_to_text()`, and writes the local `.uid` file next to the script. This **never overwrites upstream `.uid` files, never writes back to CAS, and never alters `godot-lock.json` `files` entries**, giving all developers and CI identical `uid://` values with zero lockfile drift.
   - Binary assets (`.png`, `.glb`) generate local `.import` files inside each project's **real, isolated directory** `res://addons/<pkg>/`. File-level reflinks or hardlinks keep projects from polluting each other (see [Storage and Linking](./storage-and-linking.md)).

### 3.3 Best practices for `res://` vs `uid://` references `[Baseline]`

| Reference style | Best use case | Risk and guidance |
| :--- | :--- | :--- |
| `res://addons/<pkg>/...` | **Application code referencing managed third-party scripts and assets (preferred)** | Bound to the package directory name; loads reliably in both editor and exported builds whether or not upstream ships `.uid` files. |
| `uid://...` | Host project assets (with `.uid` committed to Git), or managed plugins known to bundle `.uid` | **Use cautiously for third-party scripts at runtime.** Known community issues show `ResourceLoader.get_resource_uid()` may return `-1` in exported builds, breaking runtime UID lookups. |

### 3.4 Coordination with `Godot_mono` (C#), GDExtension (C++), and WASM packages `[Confirmed Spec]`

1. **`Godot_mono` (C#) project coordination:**
   - When a plugin sets `"engine_flavor": "mono"` or `"runtime": "csharp"`, the solver checks whether the host is `Godot_mono` (looking for `.csproj` or `Engine.has_singleton("GodotSharp")`). Installing into standard Godot fails with exit code `3` and prompts you to switch to the .NET edition.
   - After installing or removing a package containing `.cs` files, `editor_bridge` requests a C# solution refresh or rebuild after `EditorFileSystem.scan()` (CI runs `dotnet build` before the import step as needed). External NuGet dependencies are only flagged for visibility; manage them via `<PackageReference>` in `.csproj` and `dotnet restore`.
2. **GDExtension (C++) multi-platform binaries:**
   - Review dialogs highlight native binaries in any package containing `.gdextension`. Beyond checking macOS `.app` symlinks (`#109075`), `export-prepare --platform <target>` parses the `[libraries]` section of `.gdextension` and confirms that every required `.dylib`, `.so`, `.dll`, or `.wasm` exists under `res://addons/`, aborting export early if any is missing.
3. **WASM (Web export and Web editor):**
   - Packages declaring `"runtime": "wasm"` or containing `.wasm` assets materialize via safe copy on Web targets instead of native hardlinks or desktop `DirAccess.create_temp()`.

---

## 4. Flat single-version SemVer resolution engine

### 4.1 Why Godot cannot install nested duplicate versions `[Baseline]`

Unlike Node.js with nested `node_modules/<pkg>` trees, **Godot 4.7.2 requires flat single-version resolution across the entire project**. Only one version of any package ID may live at `res://addons/<pkg>/`. Two engine-wide namespaces enforce this constraint:

1. **Global script class cache (`.godot/global_script_class_cache.cfg`)**: Every `class_name Foo` declared anywhere under `res://` registers into one global table with no directory-scoped module namespace.
2. **Global singletons (`Autoload`)**: `Autoload` entries registered in `project.godot` also share one global scope.

Whenever a project contains both `1.x` and `2.x` of a library declaring the same `class_name`, or collides with an `Autoload`, the editor fails with:

```text
Class "..." hides a global script class
```

This causes cascading script compile errors or silent plugin load failures. The `gdpm` solver must converge the whole graph to a **flat, fork-free single-version set** before writing a single file to disk.

### 4.2 SemVer 2.0.0 range syntax `[Confirmed Spec]`

The solver implements SemVer 2.0.0 range parsing and comparison with support for:

| Syntax | Example | Equivalent interval | Notes |
| :--- | :--- | :--- | :--- |
| Exact version | `1.2.3` | `>=1.2.3 <=1.2.3` | Matches one version only |
| Caret | `^3.4.0` | `>=3.4.0 <4.0.0` | Locks leftmost non-zero digit; `^0.2.3` is `>=0.2.3 <0.3.0`; `^0.0.3` is `>=0.0.3 <0.0.4` |
| Tilde | `~1.2.0` | `>=1.2.0 <1.3.0` | Allows patch upgrades while locking major and minor |
| Comparators | `>=4.7.0 <5.0.0` | `[4.7.0, 5.0.0)` | Whitespace means logical AND (intersection); supports `>`, `>=`, `=`, `<=`, `<` |
| Logical OR | `^1.5.0 \|\| ^2.0.0` | `[1.5.0, 2.0.0) ∪ [2.0.0, 3.0.0)` | Allows plugins to declare multi-major compatibility |
| Prerelease tags | `^1.2.0-beta.1` | Explicit opt-in | Standard ranges (like `^1.2.0`) **exclude** prereleases unless a bound specifies a matching prerelease tuple |

> **Engine version filter (`godot_version`)**: Every candidate version's `godot_version` must match the running host engine (such as `4.7.2`). Incompatible candidates are dropped before intersection; if none survive, the error states that no candidate supports Godot 4.7.2.

### 4.3 Flat intersection, backtracking, diamond dependencies, and cycles

#### Core solver steps `[Confirmed Spec]`

1. **Collect inputs and prefer the lockfile.**
   - Read `dependencies` and `overrides` from root `godot.json`.
   - When a valid `godot-lock.json` exists and the run is not a full upgrade, place the locked version first in each package's candidate queue to minimize unrelated version churn.
2. **Prefetch metadata lazily and filter by engine version.**
   - Query candidate versions via `RegistryAdapter` (see [Multi-Registry Adapters](./registries.md)), drop entries incompatible with host `godot_version` or marked `yanked: true`, and sort descending by integer-encoded SemVer (with locked versions first).
   - **Top-1 lazy manifest fetch**: Fetch `godot.json` only for the top candidate version instead of pre-fetching older releases. Fetch lower candidates only when backtracking after a conflict.
3. **Verify source consistency, intersect integer intervals, and backtrack with MRV memoization.**
   - **Cross-source conflict check**: Before intersecting versions for package `pkg`, confirm every requester points to the same canonical source identifier (such as `github:owner/repo`, `registry:<url>:<pkg>`, or `assetlib:<id>`). If `pkg_a` and `pkg_b` pull `pkg` from different repositories or registries without a root `overrides` rule, abort immediately with exit code `3` and print the source conflict chain.
   - **Fast heuristics**: Parse SemVer intervals once into integers for O(1) intersection. Expand packages in **MRV (Minimum Remaining Values)** order and memoize incompatible pairs so diamond backtracking does not re-explore dead branches.
   - Track `constraints[pkg] = [(requester, range), ...]`, compute $I(pkg) = \bigcap_i R_i$, and expand transitive dependencies for the highest allowed candidate.
4. **Diamond dependency convergence.**
   - Example: `pkg_a` requests `shared_math: ^2.0.0` and `pkg_b` requests `shared_math: ^2.3.0`.
   - Their intersection `[2.3.0, 3.0.0)` resolves to the highest version compatible with Godot 4.7.2 (such as `2.5.1`), installed once at `res://addons/shared_math/`.
5. **Circular dependency handling.**
   - Example: `pkg_a@1.2.0 -> pkg_b (^1.0.0) -> pkg_a (^1.1.0)`.
   - The solver tracks states (`UNVISITED`, `RESOLVING`, `RESOLVED`). When hitting an active `pkg_a`, it merges `^1.1.0` into `constraints["pkg_a"]` instead of recursing forever and checks whether `1.2.0` satisfies it.
   - If satisfied, resolution continues with `WARN: circular dependency detected (pkg_a -> pkg_b -> pkg_a)`. Otherwise, the solver backtracks or fails with a conflict report.
6. **Fail-fast conflict abort and diagnostics.**
   - If backtracking exhausts all candidates with an empty intersection, **abort before modifying `res://addons/` or `godot-lock.json`** and print the full conflict chain:

```text
[gdpm ERROR] Dependency version conflict: no single version of "shared_math" satisfies all constraints (Godot requires flat single-version installation)

Constraint chain:
  ├─ root (my-godot-game) -> ai_core@1.2.4 -> shared_math (^1.4.0)
  └─ root (my-godot-game) -> combat_fx@2.0.1 -> shared_math (^2.1.0)

Intersection: empty intersection
Remediation:
  1. Upgrade or adjust one of the direct dependency constraints; or
  2. Pin a single version in root godot.json under "overrides", for example:
     "overrides": { "shared_math": "2.1.0" }
```

### 4.4 Precedence and rules for `overrides`

Only `overrides` in the **root project's `godot.json`** takes effect. `overrides` inside transitive packages are ignored so sub-packages cannot hijack the dependency graph `[Baseline]`:

- **Shorthand (version override)**: `"shared_math": "2.1.0"` or `"shared_math": "^2.1.0"` replaces constraints on `shared_math` across the graph.
- **Full object form (source replacement, such as pointing to a patched fork)** `[Confirmed Spec]`:

  <!-- gdpm:schema=none -->

  ```json
  {
    "overrides": {
      "shared_math": {
        "source": "github",
        "repo": "my-org/shared_math_fork",
        "version": "2.1.1-hotfix.1",
        "subfolder": "addons/shared_math"
      }
    }
  }
  ```

- **Explicit warning**: When an override picks a version outside a consumer's declared range, the solver permits it, emits a `WARN` in the terminal and editor panel, and sets `"overridden": true` in `godot-lock.json`.

### 4.5 Dependency resolution and conflict-detection pipeline diagram

```mermaid
flowchart TD
    Start["Read root godot.json and existing godot-lock.json"] --> Validate["Validate package IDs and path constraints"]
    Validate --> InitQueue["Initialize constraint table and apply root overrides"]
    InitQueue --> FetchMeta["Fetch candidate versions and transitive deps via RegistryAdapter"]
    FetchMeta --> FilterGodot["Filter out candidates incompatible with Godot 4.7.2"]
    FilterGodot --> HasCompat{"Compatible candidates exist?"}
    HasCompat -- "No" --> FailCompat["Abort and report engine incompatibility chain"]
    HasCompat -- "Yes" --> Intersect["Intersect all SemVer ranges for the package"]
    Intersect --> NonEmpty{"Intersection non-empty?"}
    NonEmpty -- "No" --> CanBacktrack{"Can backtrack upstream candidate?"}
    CanBacktrack -- "Yes" --> Backtrack["Backtrack and try next compatible version"]
    Backtrack --> FetchMeta
    CanBacktrack -- "No" --> FailConflict["Abort and print conflict chain plus overrides hint"]
    NonEmpty -- "Yes" --> PickVer["Select unique version (lockfile first, then highest SemVer)"]
    PickVer --> CheckCycle{"Hit package currently in RESOLVING cycle?"}
    CheckCycle -- "Yes" --> VerifyCycle["Verify chosen version satisfies back-edge and log WARN"]
    CheckCycle -- "No" --> ExpandDeps["Expand transitive dependencies into constraint table"]
    VerifyCycle --> MoreDeps{"More unresolved dependencies?"}
    ExpandDeps --> MoreDeps
    MoreDeps -- "Yes" --> FetchMeta
    MoreDeps -- "No" --> CheckClass["Emit flat single-version plan and godot-lock.json"]
    CheckClass --> ReadyInstall["Proceed to download verification and CAS materialization"]
```

---

## 5. Summary of confirmed design decisions

All formerly open decisions below are finalized (consolidated in [Security and Roadmap](./security-and-roadmap.md) §4):

1. **`godot-lock.json` file-level hashes and exclusions (RFC-01 / RFC-06)**: File-level hashes use native C++ **SHA-256** (64-char lowercase hex; half the size of SHA-512 with zero scripting overhead), with inline `files` maps and `extraction.exclude`. For 1 GB+ art asset packages, a future `compact` shard mode can externalize `files` into `.gdpm-files/<pkg>.sha256` without breaking compatibility.
2. **`overrides` rollout**: Phase 1 and Phase 2 ship string version overrides first; full object-form source replacement (fork substitution) ships in the Phase 2 solver.
3. **Prerelease matching policy**: Matches npm and Cargo defaults by excluding `-alpha`, `-beta`, and `-rc` unless requested explicitly in the constraint. An optional `--pre` flag can be added later.
