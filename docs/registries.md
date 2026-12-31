# Multi-Registry Adapters and Network Reliability Design

> **Document status**: Implemented and verified continuously by `T1–T93` automated gates (canonical schemas live in `schemas/v1/`). · [简体中文](./zh-CN/registries.md)
> **Target engine**: Godot 4.7.2 (built-in `HTTPRequest`, `TLSOptions`, and `ZIPReader`)
> **Legend**: This document distinguishes **`[Baseline]`** (architecture and backend selection from the core design) from **`[Approved Spec]`** (reviewed RFC-01 index schema and RFC-03 auth, redirect, rate-limit, and retry specifications).

Related docs: [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [Architecture](./architecture.md) · [Manifests and Resolution](./manifests-and-resolution.md) · [JSON Schema Specification](./json-schema.md) · [Storage and Linking](./storage-and-linking.md) · [`gdx` Runner](./gdx-runner.md) · [CLI and CI/CD Specification](./cli-and-ci.md) · [Performance Architecture](./performance.md) · [Core Module Contracts](./module-contracts.md) · [Security Boundaries and Roadmap](./security-and-roadmap.md)

---

## 1. Registry Selection Strategy `[Baseline]`

During the Godot 4.7.2 ecosystem transition, `gdpm` uses a **GitHub-first strategy with legacy Asset Library compatibility plus an experimental adapter and bridge entries for the new official Asset Store**:

- **Why the new official Asset Store (`https://store.godotengine.org/api/v1`) cannot be the sole backend yet**:
  1. Although Godot 4.7.2 switched the built-in editor store endpoint to `https://store.godotengine.org/api/v1` and cleared the old `asset_library/available_urls` setting on startup, the new store remains in **Beta**.
  2. Official documentation does not define inter-package dependency declarations, and legacy AssetLib plugins were not auto-migrated; authors must re-upload them manually.
  3. Integration notes from `godot-store-mcp` report Keycloak OIDC authentication and HTMX server-rendered pages, with no public, stable JSON REST API specification.
  4. Between late September and early October 2026, community reports on desktop and Steam builds of Godot 4.7.2 confirmed `Request failed, return code: 500` responses from `/api/v1`.
- **Practical rollout path**: Use **GitHub static JSON indexes** (recommended primary) and **direct GitHub repositories** (zero-config default) for core distribution and transitive resolution, keep **legacy Asset Library** for existing 4.x addons, and bridge new Asset Store entries through static indexes.

### Four-Adapter Capability Overview

| Registry adapter | `source` value | Protocol and base endpoint | Metadata and transitive dependency support | Godot 4.7.2 role |
| :--- | :--- | :--- | :--- | :--- |
| **GitHub static JSON index** | `registry` | HTTPS fetch of JSON indexes on GitHub Raw or Pages | Full SemVer version lists, SHA-256 digests, `dependencies`, and Asset Store bridges | **Primary recommended mode** (one or a few static requests resolve the whole tree; suits team and community registries) |
| **Direct GitHub repo** | `github` | GitHub Releases/Tags API, raw `godot.json`, and Release Asset or Tag Archive ZIP | Prereads `godot.json` via raw URLs to resolve transitive dependencies and `godot_version` | **Zero-config default mode** (references `owner/repo` directly for quick open-source adoption) |
| **Legacy official Asset Library** | `assetlib` | `https://godotengine.org/asset-library/api` | Public JSON REST API, but no transitive dependency declarations | **Legacy compatibility mode** (largely read-only and missing newer 4.7 packages; covers older 4.x plugins) |
| **New official Asset Store** | `asset_store` | `https://store.godotengine.org/api/v1` (Beta) | Supports 1 GB packages, multi-version releases, changelogs, and Godot version ranges, but no inter-package dependency field | **Experimental reserved mode** (no public JSON API spec yet and recorded 500 outages; bridged via static indexes during transition) |

---

## 2. Unified `RegistryAdapter` GDScript Contract

To decouple the dependency resolver from backend protocols, `gdpm` defines an abstract `RegistryAdapter` contract (logical `RefCounted` base class) and routes each dependency by its `source` field.

### 2.1 Core Method Interface Contract `[Approved Spec]`

| Method signature | Async | Responsibility and contract |
| :--- | :---: | :--- |
| `get_adapter_id() -> String` | No | Return the unique adapter identifier (`registry`, `github`, `assetlib`, or `asset_store`). |
| `get_capabilities() -> Dictionary` | No | Declare capability flags: `supports_semver_list`, `supports_transitive_deps`, `supports_search`, `supports_sha256`, and `experimental`. |
| `list_versions(pkg_spec: Dictionary, ctx: ResolveContext) -> AdapterResult` | Yes | Return available versions (SemVer, `godot_version`, `yanked`) for initial solver filtering. |
| `fetch_version_manifest(pkg_spec: Dictionary, version: String, ctx: ResolveContext) -> AdapterResult` | Yes | Return the manifest view for one version (`dependencies`, `godot_version`, `bin`, `requires_editor`, `executable_paths`). Static index adapters answer from memory with zero extra requests. |
| `resolve_download(pkg_spec: Dictionary, version: String, ctx: ResolveContext) -> AdapterResult` | Yes | Resolve final download URL, known `archive_sha256` (if any), `strip_single_root` and `subfolder` extraction rules, and provenance `resolved_from`. |
| `search(query: String, filters: Dictionary, ctx: ResolveContext) -> AdapterResult` | Yes | Optional search hook for the editor browse panel and CLI search command (filtered by `godot_version`). |

### 2.2 Unified Return Model and Error Codes `[Approved Spec]`

Every async method returns a structured `AdapterResult` (`ok: bool`, `data: Variant`, `error: AdapterError`, `from_cache: bool`) to hide backend HTTP and JSON differences:

- **`PackageVersionMeta` (`list_versions` element)**:
  - `version: String` (canonical SemVer)
  - `godot_version: String` (compatible engine range)
  - `yanked: bool` (excluded from new resolutions, though already-locked projects restore with a warning)
  - `prerelease: bool`
- **`DownloadSpec` (`resolve_download` output)**:
  - `url: String` (canonical download URL without credentials)
  - `archive_sha256: String` (known digest; empty when upstream omits it, then pinned into `godot-lock.json` on first download)
  - `strip_single_root: bool`
  - `subfolder: String`
  - `resolved_from: Dictionary` (for example, `{"repo": "...", "tag": "v3.4.2", "commit_sha": "..."}`)
- **Unified error enum (`AdapterError.code`, aligned with [Core Module Contracts](./module-contracts.md) section 1.2)**:
  - `ERR_REGISTRY_NOT_FOUND`: package, repo, or version does not exist (404)
  - `ERR_AUTH_REQUIRED`: missing or invalid token on a private source (401 or non-rate-limit 403)
  - `ERR_RATE_LIMITED`: upstream rate limit hit (403 RateLimit or 429), carrying `retry_after_sec` and `reset_epoch`
  - `ERR_UPSTREAM_5XX`: upstream server failure (such as 500 from `/api/v1`)
  - `ERR_NETWORK_TIMEOUT`: connect/read timeout or TLS verification failure
  - `ERR_SCHEMA_INVALID`: response is not valid JSON (for example, HTML login pages or HTMX fragments) or misses required fields
  - `ERR_UNSUPPORTED_OPERATION`: adapter lacks the requested capability (such as transitive dependencies on legacy AssetLib or disabled experimental adapter)

### 2.3 Caching Hooks `[Approved Spec]`

All adapters share `HttpCacheLayer` with a two-level cache:

1. **In-process memory cache and request coalescing (singleflight)**: Concurrent metadata lookups for the same `(adapter_id, cache_key)` during one `install` or `update` resolution collapse into a single in-flight request with zero duplicate round trips.
2. **Conditional disk cache plus binary mirror (`.godot_pm/cache/registry/`)**:
   - Places a `.gdignore` file automatically to block editor scanning.
   - Keys raw JSON payloads and headers (`etag`, `last_modified`, `fetched_at`, `ttl_sec`) by `SHA-256(normalized_url)`. Large static indexes also keep a sibling `*.bin` mirror (`FileAccess.store_var(..., false)` and `get_var(false)` with **`allow_objects = false`**), loading 10x–30x faster than `JSON.parse_string()` and rebuilding automatically on version or source SHA-256 mismatch.
   - Sends `If-None-Match` and `If-Modified-Since` on revalidation. A `304 Not Modified` response reuses the local cache and **does not consume GitHub API hourly rate limits**.
   - Supports `--offline` (local cache and CAS only, zero network) and `--refresh` (ignore TTL and revalidate).

---

## 3. Detailed Design of the Four Registry Adapters

### 3.1 GitHub Static JSON Index Adapter (`source: "registry"`, Recommended Primary)

> **RFC-01 completion**: This section defines the complete `index.json` and sharded `packages/<name>.json` JSON schemas `[Approved Spec]` supporting single-request or minimal-request SemVer resolution, SHA-256 digests, transitive dependencies, and official Asset Store bridge entries `[Baseline]`.

#### Index Layouts

Static indexes live on GitHub Raw, GitHub Pages, or any internal HTTPS server and support two layouts:

1. **Single-file inline (`layout: "inline"`)**: Best for small and mid-sized teams or curated community feeds (`< 200` packages). One HTTPS GET fetches `index.json` and resolves the entire dependency graph locally.
2. **Sharded index (`layout: "sharded"`)**: Best for large public registries. `index.json` stores a lightweight catalog and path template; the solver fetches only the needed `packages/<pkg_id>.json` shards in parallel.

#### Root `index.json` Schema Example `[Approved Spec]`

<!-- gdpm:schema=registry-index -->

```json
{
  "index_version": 1,
  "name": "org-gdpm-registry",
  "generated_at": "2026-10-05T08:00:00Z",
  "layout": "sharded",
  "packages_path_template": "packages/{name}.json",
  "packages": {
    "ai_core": {
      "latest": "1.2.4",
      "description": "Behavior tree and utility AI toolkit for Godot 4.7+",
      "godot_versions": ">=4.7.0 <5.0.0",
      "tags": ["ai", "gameplay"]
    },
    "terrain3d": {
      "latest": "1.0.2",
      "description": "Bridged entry for Godot Asset Store terrain plugin",
      "godot_versions": ">=4.7.0 <5.0.0",
      "bridge_source": "asset_store",
      "tags": ["3d", "terrain"]
    }
  }
}
```

> When `layout` is `"inline"`, the root index can embed `"package_details": { "<name>": { ... } }` matching the shard schema below so one request fetches all versions and dependencies.

#### Sharded `packages/<name>.json` Schema Example (with Asset Store Bridge) `[Approved Spec]`

<!-- gdpm:schema=registry-package -->

```json
{
  "schema_version": 1,
  "name": "ai_core",
  "homepage": "https://github.com/org/ai-core",
  "license": "MIT",
  "versions": {
    "1.2.4": {
      "godot_version": ">=4.7.0 <5.0.0",
      "download_url": "https://github.com/org/ai-core/releases/download/v1.2.4/ai_core-1.2.4.zip",
      "archive_sha256": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "strip_single_root": true,
      "subfolder": "addons/ai_core",
      "dependencies": {
        "shared_math": "^2.0.0"
      },
      "bin": {},
      "requires_editor": false,
      "executable_paths": [],
      "yanked": false
    }
  }
}
```

**New official Asset Store bridge entry example** (standard transition path before a stable official JSON API ships `[Baseline]`):

<!-- gdpm:schema=registry-package -->

```json
{
  "schema_version": 1,
  "name": "terrain3d",
  "bridge": {
    "type": "asset_store",
    "store_url": "https://store.godotengine.org/asset/tokisan/terrain3d/",
    "publisher": "tokisan",
    "slug": "terrain3d"
  },
  "versions": {
    "1.0.2": {
      "godot_version": ">=4.7.0 <5.0.0",
      "download_url": "https://github.com/TokisanGames/Terrain3D/releases/download/v1.0.2/terrain3d-1.0.2.zip",
      "archive_sha256": "8f434346648f6b96df89dda901c5176b10a6d83961dd3c1ac88b59b2dc327aa4",
      "strip_single_root": true,
      "subfolder": "addons/terrain_3d",
      "dependencies": {},
      "requires_editor": false,
      "executable_paths": [
        "bin/libterrain.linux.template_release.x86_64.so"
      ],
      "yanked": false
    }
  }
}
```

#### Registry Maintenance Automation `[Approved Spec]`

Teams and communities maintaining an index repository can run GitHub Actions on new plugin releases to download the archive, compute SHA-256, validate `godot.json`, regenerate the package shard and root `index.json`, and push to `main` or GitHub Pages with no database or backend service.

#### Official Community Index and Default Override `[Approved Spec]`

`gdpm` defaults to the curated community static index `https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json` (`layout: "inline"`), which indexes and bridges quality `asset_store` and legacy `assetlib` plugins with `archive_sha256`, `subfolder`, `godot_version`, and `tags`.

- `gdpm init` writes `registries.default` into `godot.json` by default; pass `--no-default-registry` to emit an empty `registries: {}`.
- Read-only `gdpm search` falls back to this default index when `godot.json` is absent or omits `registries.default`. `install`, `plan`, and `update` still honor only the `registries` explicitly declared in `godot.json`.
- Enterprise intranets and custom mirrors can override the default via `GDPM_DEFAULT_REGISTRY` or `[registry "default"]` `url = "..."` in `.gdpmrc`.
- A separate scheduled workflow (`.github/workflows/registry-smoke.yml`, running `scripts/check_live_registry.py`) monitors the live index without blocking deterministic offline PR CI.

---

### 3.2 Direct GitHub Repository Adapter (`source: "github"`, Zero-Config Default)

For zero-infrastructure adoption `[Baseline]`, declare `"source": "github", "repo": "owner/repo", "version": "^3.4.0"` in `godot.json`:

1. **Releases and tags enumeration with pagination cap**:
   - Query `GET https://api.github.com/repos/{owner}/{repo}/releases?per_page=100` first (with `ETag` caching), skipping `draft: true`. Follow `Link` pagination while no candidate matches the constraint, capped at **5 pages (500 entries)** by default to avoid exhausting rate limits.
   - For exact constraints (such as `1.2.3`) that miss page 1, probe `GET /repos/{owner}/{repo}/releases/tags/v{ver}` and `tags/{ver}` directly.
   - If no GitHub Releases exist, fall back to `GET /repos/{owner}/{repo}/tags?per_page=100`.
   - Normalize `tag_name` to SemVer (strip a leading `v`, turning `v3.4.2` into `3.4.2`; skip non-SemVer tags) and record the resolved `commit_sha` in `resolved_from`.
2. **Raw `godot.json` preread (resolve transitive dependencies before downloading ZIPs)**:
   - For candidate tags passing the range check, send lightweight `GET` requests to:
     1. `https://raw.githubusercontent.com/{owner}/{repo}/{tag}/godot.json`
     2. If `subfolder` is set and the root manifest is missing, try `https://raw.githubusercontent.com/{owner}/{repo}/{tag}/{subfolder}/godot.json`
   - If both return `404`, treat the repo as a legacy Godot addon with no transitive dependencies (`dependencies: {}`) and probe `plugin.cfg` for basic health checks.
3. **Archive source priority and tag-archive drift protection**:
   - **Prefer Release Assets**: When a release attaches a `.zip` asset (preferring names matching the package or `gdpm`, skipping source tarballs), download that immutable prebuilt asset first because it commonly includes `gdpm pack` outputs such as `.uid`/`.import` files or precompiled GDExtension binaries.
   - **Tag Archive fallback and two-layer recompression check**: Without a matching asset, fall back to `https://github.com/{owner}/{repo}/archive/refs/tags/{tag}.zip` (private repos use the API zipball endpoint). Because GitHub does not guarantee generated tag archives remain byte-identical across compressor updates, an `archive_sha256` mismatch triggers two checks:
     1. Confirm upstream `commit_sha` matches and verify every **per-file SHA-256** listed in `godot-lock.json` after sandbox extraction.
     2. If all files match 100% byte-for-byte, classify it as upstream recompression drift, emit a clear `WARN` advising a lockfile refresh, and allow the build. If any file bytes or entries differ, treat it as tampering and abort immediately with exit code `5`.
4. **Wrapper directory stripping**:
   - GitHub Tag Archives wrap files inside `{repo}-{tag}/`. Matching Godot 4.7.2 `editor_asset_installer.cpp` `open_asset(file, true)` `[Baseline]`, when `strip_single_root: true` and the archive top level has exactly one directory, strip that wrapper directory before extracting `subfolder` (such as `addons/dialogue_manager`) into the same-volume CAS.

---

### 3.3 Legacy Official Asset Library Adapter (`source: "assetlib"`, Compatibility Mode)

Covers existing Godot 4.x addons not yet migrated to the new store `[Baseline]`:

- **Base endpoint**: `https://godotengine.org/asset-library/api`
  - Search: `GET /asset?filter=<query>&godot_version=4.7`
  - Details: `GET /asset/{asset_id}`
- **Field mapping**:
  - `version_string`: parse as SemVer when possible; normalize non-standard strings (such as `1.2` or `2026.03`) to `1.2.0` or allow exact matches only with a console warning.
  - `download_url`: download archive URL (typically a GitHub commit or tag ZIP with `strip_single_root: true`).
  - `godot_version`: mapped as an engine compatibility hint.
- **Capability boundaries**:
  - The legacy API has **no transitive dependency field**; `dependencies` defaults to empty (if an extracted archive turns out to include `godot.json`, prompt the user before resolving its child dependencies).
  - The legacy library is largely read-only and lacks newer 4.7 packages, so use it only as a compatibility fallback rather than the default primary source.

---

### 3.4 New Official Asset Store Adapter (`source: "asset_store"`, Experimental)

Targets the next-generation official store at `https://store.godotengine.org/api/v1` `[Baseline]`:

- **Confirmed current limitations**:
  1. Still in **Beta**, with no public, stable JSON REST API specification.
  2. Uses **Keycloak OIDC** authentication and **HTMX server-rendered** pages (external tools like `godot-store-mcp` rely on browser automation or HTML scraping, which is unsuitable for a stable package manager core).
  3. Supports packages up to 1 GB, multi-version releases, changelogs, and min/max Godot version ranges, but **has no inter-package dependency schema**.
  4. Community reports on both desktop and Steam builds of Godot 4.7.2 have reproduced `Request failed, return code: 500` on `https://store.godotengine.org/api/v1`.
- **Current behavior and safe fallback**:
  - **Disabled / experimental** by default. Referencing `source: "asset_store"` without opting into the experimental flag tells the user to switch to a static index `bridge` entry or `source: "github"`.
  - When experimental probing is enabled, `500` responses or non-`application/json` payloads (HTML or HTMX fragments) map cleanly to `ERR_UPSTREAM_5XX` or `ERR_SCHEMA_INVALID` with downgrade guidance and zero crashes.
- **Smooth upgrade path**:
  - Keep the `RegistryAdapter` abstraction and `bridge.store_url` metadata aligned. Once Godot publishes a stable Asset Store v1 OpenAPI spec (and dependency fields), only `AssetStoreAdapter` internals need updating; project manifests and lockfiles stay unchanged.

---

## 4. Authentication, Rate Limits, and Network Reliability (Spec Gap #3)

> **Scope note**: This section finalizes RFC-03 rules for credentials, cross-host redirect stripping, SSH Git fallback, HTTP caching and rate limits, retries, and Godot 4.7.2 `HTTPRequest` constraints `[Approved Spec]`, building on the `mbedTLS` fix (GH-121759), `DirAccess.create_temp` fix (GH-121315), and optional system SSH Git baseline rules `[Baseline]`.

### 4.1 Credential Layering and `.gdpmrc` Format `[Approved Spec]`

Resolve credentials in this order and **never commit tokens into `godot.json` or `godot-lock.json`**:

1. **Environment variables (highest priority, preferred for CI/CD)**:
   - `GITHUB_TOKEN` (or `GH_TOKEN`): used for GitHub API, private repo Release Assets, and raw manifests.
   - `GDPM_TOKEN_<UPPER_ALIAS>`: Bearer token for named private registries in `godot.json` (for example, `registries.corp` reads `GDPM_TOKEN_CORP`).
2. **Project-local `.gdpmrc` (must be listed in `.gitignore`)**: project-level private source overrides.
3. **User-global `~/.gdpmrc`** (`%USERPROFILE%\.gdpmrc` on Windows): shared credentials across local projects; restrict permissions to owner-only (`0600` on POSIX).

**`.gdpmrc` example (INI / ConfigFile syntax parsed natively by Godot `ConfigFile`)**:

```ini
[auth]
github_token="ghp_xxxxxxxxxxxxxxxxxxxx"

[registry "corp"]
token="gdpm_corp_secret_token"
ca_bundle="/etc/ssl/certs/corp-root-ca.pem"

[mirrors]
; Enterprise mirror prefix rewrite: leaves committed godot.json / godot-lock.json untouched and still enforces original archive_sha256 and per-file SHA-256
https://github.com/="https://artifacts.corp.internal/github-mirror/"
https://raw.githubusercontent.com/="https://artifacts.corp.internal/github-raw/"

[network]
max_concurrency=4
request_timeout_sec=30
max_retries=3
```

**Air-gapped enterprise networks and transparent mirror rewriting**:

- **Zero-edit `[mirrors]` rewriting**: Configure URL prefix rewrites in `.gdpmrc` `[mirrors]` inside controlled intranets or mirror setups. The core replaces the endpoint only when sending the HTTPS request, **never modifies canonical URLs committed in `godot.json` or `godot-lock.json`**, and still enforces identical `archive_sha256` and per-file `files.*.sha256` verification.
- **Fully offline air-gapped CI**: Sync a pre-seeded same-volume CAS volume onto read-only internal media and run `gdpm ci-install --offline --store-dir <preseeded_cas>` to restore and verify dependencies byte-for-byte with zero external requests.

**Credential redaction**:

- Redact `Authorization`, `Cookie`, and sensitive URL query parameters from all logs, error traces, and diagnostic reports before printing.
- Never store signed temporary tokens or Basic Auth credentials in `godot-lock.json` `download.url`.

### 4.2 Private Repository Access and SSH Git Fallback

1. **HTTPS + Token first (native engine path)**:
   - For private GitHub or GitHub Enterprise repos, send `Authorization: Bearer <GITHUB_TOKEN>` and `Accept: application/vnd.github+json` via built-in `HTTPRequest` (use `Accept: application/octet-stream` when downloading private Release Assets).
   - **Mandatory manual redirects and header stripping**: Set `max_redirects = 0` on every `HTTPRequest` carrying `Authorization` and follow `301/302/307/308` `Location` headers manually (up to 5 hops). Whenever the destination host differs from the original host (such as redirecting to AWS S3 or CDN presigned URLs), **strip both `Authorization` and `Cookie`** before issuing the second request. This prevents token leakage and avoids `400 Bad Request` rejections from object storage.
2. **Optional SSH Git fallback (intranets without HTTPS tokens)** `[Baseline]`:
   - Invoke the system `git` binary only when a repo specifies an SSH URL (such as `git@git.corp.internal:team/pkg.git`) or `prefer_ssh = true` without an HTTPS token:
     - List tags with `git ls-remote --tags --refs <ssh_url>`.
     - Fetch via `git archive --format=zip --remote=<ssh_url> <tag>` (if the server disables `git archive --remote`, fall back to `git clone --depth 1 --branch <tag>` in a temp directory, remove `.git`, and archive it).
     - Feed the resulting archive and files through the same archive and per-file SHA-256 CAS verification and materialization pipeline.

### 4.3 Rate Limits, HTTP Caching, and Exponential Backoff `[Approved Spec]`

| Mechanism | Policy |
| :--- | :--- |
| **Conditional request cache** | Store `ETag` and `Last-Modified` for metadata requests (indexes, Releases/Tags, raw `godot.json`) and send `If-None-Match` / `If-Modified-Since`; GitHub `304` responses do not count against rate limits. |
| **Rate-limit detection and guidance** | Parse `X-RateLimit-Remaining`, `X-RateLimit-Reset`, and `Retry-After`. Unauthenticated GitHub API access allows only 60 requests per hour; when `Remaining == 0`, print the exact reset time and advise configuring `GITHUB_TOKEN` (5,000 requests per hour) or switching to a static JSON index. |
| **Exponential backoff retries** | Retry `429`, `500`, `502`, `503`, `504`, and transient timeouts up to `3` times with `1s -> 2s -> 4s` delays plus `±20%` jitter. Honor `Retry-After` when within the cap (default `30s`); fail fast beyond the cap so CI does not hang. |
| **Fast fail on non-retryable errors** | Do not retry `400`, `401`, non-rate-limit `403`, `404`, or SHA-256 mismatches; emit explicit error codes and remediation steps immediately. |

### 4.4 Godot 4.7.2 `HTTPRequest` and TLS Engineering Constraints `[Baseline]`

`gdpm` runs on Godot 4.7.2's built-in networking stack and follows these engine constraints:

1. **Use 4.7.2 fixes**:
   - Godot 4.7.2 fixes `mbedTLS` entropy gathering (**GH-121759**), making built-in `HTTPRequest` + `TLSOptions` reliable across desktop platforms.
   - Godot 4.7.2 fixes `DirAccess::create_temp` empty-prefix handling (**GH-121315**). Desktop downloads write into `DirAccess.create_temp("gdpm_", true)` (`keep = true` prevents early deletion on refcount drop); non-desktop platforms (such as Android editor) fall back to `user://.gdpm_tmp/`.
2. **Required node settings**:
   - `accept_gzip = true` to shrink JSON indexes and API payloads.
   - `use_threads = true` so large downloads and TLS handshakes do not stall the editor UI thread.
   - `max_redirects = 0` (mandatory on authenticated requests) so manual redirect logic strips `Authorization` and `Cookie` across hosts.
   - `timeout = 30.0` (overridable in `.gdpmrc`) to prevent half-open hangs.
   - `set_tls_options(TLSOptions.client(trusted_ca))` to enforce system root certificates by default. Internal self-signed CAs must be configured via `ca_bundle` in `.gdpmrc`; **never default to `TLSOptions.client_unsafe()`**.
3. **Streaming downloads, single-pass hashing, and concurrency pool**:
   - Keep metadata JSON requests in memory with `body_size_limit` (such as `16 MiB`) to prevent OOM from oversized responses.
   - Stream ZIP archive downloads straight to disk via `download_file` instead of buffering in `PackedByteArray`, supporting multi-hundred-MB or 1 GB art and GDExtension packages.
   - Because each `HTTPRequest` node serves one request at a time, the pure GDScript core runs a **dual-queue `HTTPRequest` pool** (default total limit `8`, isolating lightweight metadata requests from large archive streams; configurable in `.gdpmrc`) so big downloads never block manifest fetches.
   - **Native C++20 core (`libgdpm_core`) transport acceleration**: Uses HTTP/2 multiplexing per host and TLS session resumption; feeds streaming disk chunks directly into hardware-accelerated `SHA256_Update()` (single-pass download and archive hash). When a remote ZIP supports `Accept-Ranges: bytes` (`206 Partial Content`), resolution prereads only the trailing 64 KB central directory and the `godot.json` entry (reusing the full stream if `200 OK` arrives). **Split-view protection**: after downloading and extracting the full ZIP, compare the extracted `godot.json` digest against the preread `godot.json`; any mismatch aborts immediately with `ERR_HASH_MISMATCH` (exit code `5`), and full archive SHA-256 verification is never skipped before materialization.

---

## 5. Multi-Registry Routing, Caching, and Fallback Flow

```mermaid
flowchart TD
    Req["Resolver requests package metadata or download spec"] --> Route{"Route adapter by dependency source"}

    Route -- "registry" --> StaticCache["Check local ETag cache (.godot_pm/cache/registry/)"]
    StaticCache --> StaticFetch["HTTPS GET static index.json or shard packages/name.json"]
    StaticFetch --> BridgeCheck{"Asset Store bridge entry?"}
    BridgeCheck -- "Yes" --> BridgeMeta["Read bridged dependencies and SHA-256"]
    BridgeCheck -- "No" --> StaticMeta["Parse SemVer list and transitive dependencies"]
    BridgeMeta --> DownloadPool
    StaticMeta --> DownloadPool

    Route -- "github" --> AuthCheck["Load GITHUB_TOKEN or .gdpmrc credentials"]
    AuthCheck --> GhApi["Query Releases API (with If-None-Match) or fall back to Tags API"]
    GhApi --> RateCheck{"Hit 429 or rate limit?"}
    RateCheck -- "Yes" --> Backoff["Exponential backoff or advise Token and static index"]
    RateCheck -- "No" --> RawManifest["Preread raw godot.json (404 falls back to no deps)"]
    RawManifest --> AssetPick["Prefer Release Asset ZIP, else Tag Archive ZIP"]
    AssetPick --> DownloadPool

    Route -- "assetlib" --> LegacyApi["GET godotengine.org/asset-library/api"]
    LegacyApi --> LegacyMap["Map version and download_url (no transitive deps)"]
    LegacyMap --> DownloadPool

    Route -- "asset_store" --> ExpFlag{"Experimental flag enabled?"}
    ExpFlag -- "No" --> SuggestBridge["Abort and recommend static index bridge or github source"]
    ExpFlag -- "Yes" --> StoreProbe["Probe store.godotengine.org/api/v1"]
    StoreProbe --> StoreOk{"Valid JSON and not 500?"}
    StoreOk -- "No" --> SuggestBridge
    StoreOk -- "Yes" --> DownloadPool

    DownloadPool["HTTPRequest pool streams to temp dir (TLSOptions + SHA-256 check)"] --> CasIngest["Strip wrapper dir and subfolder, then ingest into same-volume CAS"]
```

---

## 6. Approved Design Decisions Summary

The items below were reviewed and finalized (see [Security Boundaries and Roadmap](./security-and-roadmap.md) section 4):

1. **Static index layouts (RFC-01)**: Support both single-file `inline` and `sharded` layouts, dispatched automatically from `layout` in root `index.json`.
2. **`.gdpmrc` format and redirect guard (RFC-03)**: Use Godot's native `ConfigFile` (INI) format with zero extra dependencies; force `max_redirects = 0` on authenticated downloads and strip `Authorization` headers across hosts.
3. **Private repo SSH fallback timing (RFC-03)**: Complete HTTPS + `GITHUB_TOKEN` in Phase 1, and schedule SSH `git` fallback for late Phase 2 or Phase 3 as needed.
