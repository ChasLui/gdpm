# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.2.0] - 2026-12-31

### Added

- Community registry integration (PR #18): wired default `ChasLui/gdpm-registry` index (`GDPM_DEFAULT_REGISTRY` and `.gdpmrc` `[registry "default"] url` overrides) across C++ core (`init`/`search`/`add`/`outdated`), Pure GDScript fallback (`addons/gdpm/cli.gd`), MCP `gdpm_search`, and TS/PYI codegen.
- Discovery, bridge & live smoke checks (PR #18): added `--tag`, `--source`/`bridge_source`, and `--compatible` search filtering with deterministic ranking, auto-version resolution in `gdpm add`, `asset_store:` bridge support (including `outdated`), `--no-default-registry`, empty ZIP `subfolder` extraction guard (`ERR_SCHEMA_INVALID`), libcurl connect/low-speed timeout protection, live CORS `community-registry` Playground scenario, `scripts/check_live_registry.py`, SHA-pinned `.github/workflows/registry-smoke.yml`, and offline suite `T93`.
- Bilingual EN/`zh-CN` Documentation SSOT (PR #21): added `README.zh-CN.md`, `llms-zh.txt`, 30 canonical EN/`zh-CN` document pairs (5 ADRs including `ADR-0004`), `scripts/sync_i18n_docs.py` anti-split-brain hash and structural parity checker, bilingual `scripts/generate_docs.py`, and native bilingual GitHub Pages portal serving 70 HTML pages with zero fallback banners and `bilingual_pair_count: 30` in `api/ssot.json`.

### Changed

- Deterministic verification & docs SSOT hardening (PR #19, PR #20, PR #22): added `T1–T93` drift gate, variable-name-agnostic WASM `outPtr` ownership and virtual registry checks, JS `node --check`, 4-surface registry URL and 12-flag CLI parity, `paseo.json` and `scripts/paseo_run.py` audit, `configure_utf8_stdio()` across 5 scripts and `.githooks/pre-commit`, `ADR_INDEX` `Unknown` and `DOC_CATALOG`/`llms-zh.txt` governance leak guards, `.github/labeler.yml` YAML and `llms-zh.txt` parity, cross-surface version SSOT parity check in `scripts/verify_local.py`, and negative fixtures in `T61`/`T69`/`T75`/`T80`/`T92`.

### Fixed

- WASM Playground & Pages portal (PR #18): removed double-free of static `last_res` buffer in `web/playground/worker.js` `execCore()`, changed `scene-router@1.3.0` virtual registry dependency to SemVer string `"^2.1.0"`, preserved scenario banners and performed cold-start community registry fetch in `web/playground/playground.js`, fixed homepage CLI/`gdx` examples in `scripts/pages/templates.py`, and added regression guards in `T83` and `tests/test_wasm_runtime.mjs`.

## [0.1.1] - 2026-12-31

### Fixed

- Release packaging & OCI hygiene (PR #16): added `windows-x86_64` self-contained `.zip` release builds in `.github/workflows/release.yml` using SHA-256-verified static `zlib-1.3.1` and `curl-8.12.1` (Schannel) with MSVC `cl.exe` pinning, incremental `GITHUB_PATH` export, and isolated `dist\stage\` smoke checks; set `flavor: latest=false` on `meta-godot-ci` so `ghcr.io/chaslui/gdpm:latest` stays aligned with `:slim`; added `pattern: gdpm-dist-*` on `download-artifact` to stop `.dockerbuild` records from leaking into GitHub Releases; included `*.zip` in `SHA256SUMS.txt` and build provenance attestations.
- Windows toolchain compatibility (PR #16): added `_CRT_SECURE_NO_WARNINGS`, `NOMINMAX`, and `WIN32_LEAN_AND_MEAN` definitions for non-MSVC Win32 builds in `core_cpp/CMakeLists.txt`; explicitly selected `gcc`/`clang` and cleared `CXX` for Windows Go cgo tests in `tests/test_roadmap_fullstack.py` (`T48`) and `tests/test_hardening.py` (`T89`); locked all four release invariants (`windows-x86_64`, `latest=false`, `pattern: gdpm-dist-*`, `*.zip`) in `scripts/verify_local.py`.

## [0.1.0] - 2026-12-31

### Added

- Versioned Git engineering setup: `.editorconfig`, `.gitattributes` (diff drivers, generated/binary/export-ignore rules), `.gitignore` hardening, `.gitmessage`, `.git-blame-ignore-revs`, `.githooks/{pre-commit,commit-msg,pre-push}`, and `scripts/install_git_hooks.py`.
- GitHub governance & community files: `LICENSE` (MIT), `SECURITY.md`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `.github/CODEOWNERS`, `.github/PULL_REQUEST_TEMPLATE.md`, structured YAML Issue Forms, `.github/dependabot.yml`, `.github/labeler.yml`, `.github/release.yml`, and `.github/repo-settings.json`.
- Hardened Node-24 SHA-pinned GitHub Actions workflows: `ci.yml` (static audit, Ubuntu/macOS matrix, Docker smoke tests), `pr-governance.yml` (Conventional Commits title check, path/size labeling), `security.yml` (workflow supply-chain audit, CodeQL C++/Python, Dependency Review), and `release.yml` (cross-platform artifacts, GHCR `slim` and `godot-ci` OCI images with pinned `GODOT_SHA256`, build provenance attestations, SHA256 checksums).
- `scripts/check_github_hygiene.py`, `scripts/sync_github_settings.py`, and automated Git/GitHub engineering test suite (`T61–T65`).
- Markdown Documentation Engineering upgrade: `.markdownlint-cli2.jsonc`, Documentation Hub (`docs/README.md`), ADRs (`docs/adr/0000–0003`), auto-generated SSOT matrix (`docs/reference-matrix.md`), `llms.txt`, `scripts/generate_docs.py`, `scripts/check_docs_engineering.py`, live schema validation for all 7/7 JSON Schemas across docs, and test suite `T66–T70`.
- Multi-Agent Environment Engineering upgrade: unified harness configs for Antigravity (`.agents/`), Claude Code (`.claude/` + `.mcp.json`), OpenAI Codex (`.codex/config.toml`), Gemini CLI (`.gemini/` + `GEMINI.md`), Oh My Pi (`.omp/`), Pi (`.pi/`), DeepSeek Harness (`.dsh/`), and Dev Container (`.devcontainer/devcontainer.json`), shared `scripts/gdpm_mcp_launcher.py` (7/8 configure MCP `--read-only`), `scripts/agent_guard_hook.py`, `scripts/doctor_agents.py`, `scripts/check_agent_environment.py`, and test suite `T71–T78`.
- GitHub Pages portal & WASM/OPFS Playground: bilingual (`en` + `zh-CN`) static documentation site built by `scripts/build_pages_site.py` + `scripts/pages/`, static assets in `web/site/`, browser sandbox in `web/playground/` (`worker.js`, `opfs-vfs.js`, `playground.js`), `pages.yml` workflow, and test suite `T79–T84`.
- Hardening, modularization & edge-case remediation (`T85–T92`, PR #12 & PR #13): modularized `core_cpp/src/engine.cpp` into 7 focused translation units with single-pass hidden-visibility OBJECT build; tightened all 7 JSON Schemas with `additionalProperties: false` and `scripts/sync_embedded_schemas.py`; hardened all 5 language bindings and 16 pure GDScript fallback modules; fixed Pages placeholder NUL leak, XSS URI allowlist, and OPFS/worker races; unified `scripts/_audit_common.py`; hardened guard hooks, pre-commit, Dockerfiles, and CI workflows; removed stale documentation claims.
- Windows runtime parity & deterministic static gates (PR #14): implemented native Win32 `CreateProcessW` spawning in `core_cpp/src/cmd_exec.cpp`, fixed `T90` silent Godot `-s` parse-error pass with `T90_UNIT_OK` sentinel and live CLI assertions, fixed Windows `file:///` URI handling, `gdx.exe` suffix, Rust/Go cgo `PATH`/`LDFLAGS`, and C# `DefaultItemExcludes` (`CS0579`); encoded no-`PyYAML`, `PYTHONOPTIMIZE=1` AST, MSVC strict flags, Docker `--mount`, regex parity, and `CreateProcessW` structural checks in `scripts/verify_local.py`; verified 92/92 (`T1–T92`) zero-skip on `win11-dev` (Godot 4.7.2, Go 1.27.5, GCC 16.2.0, MSVC 2022).
- **PR #4 (Completeness Upgrade, `T51–T60`)**: Verbatim-embedded 7 JSON Schemas with offline RFC 6901 validators, multi-file `validate`, object-form `overrides`, selective `update`, multi-source `add`, `remove` lockfile/state sync, `init --template`/`--write-git-config`, `pack --dry-run`/`executable_paths`/`plugin.cfg` check, `store verify --quarantine/--repair`, `dlx_cache` pruning, `export-prepare --check-only --platform`, live progress callbacks, Windows portability guards, expanded WASM/GDExtension/`libgodot` bridges, full Pure GDScript CLI + 4-tab `GdpmPanel` UI + 23/23 GDScript remediations, and 5-language SDK helper parity.
- **PR #3 (Three-Phase Roadmap Full-Stack Landing, `T43–T50`)**: RFC-03 HTTP retry/ETag cache, Linux `FICLONE`, Asset Store Beta static bridge, 3-tier `gdx` with live Godot execution, Pure GDScript Godot 4.7.2 headless support, Rust/Go/C# SDK parity, `libgodot` symbol probing, WASM compilation target, and CI Node 24 migration.
- **PR #2 (Agent Engineering Upgrade, `T35–T42`)**: Canonical 23 `ERR_*` codes & remediations in `agent_support.hpp`, secret redaction, dotted `--fields` projection, non-interactive detection, full MCP server protocol (10 tools / 5 read-only, 5 resources, 4 prompts, single-use TOCTOU `plan_hash`), Code Mode SDK parity, `AGENTS.md`/`CLAUDE.md`, and `skills/gdpm/`.
- **PR #1 (Core Implementation, `T1–T34`)**: Zero-dependency C++20 core (`libgdpm_core` + C ABI), native `gdpm`/`gdx` CLIs, Pure GDScript fallback plugin, 7 Draft 2020-12 JSON Schemas, 5 language bindings, Docker OCI definitions, and end-to-end/security test suites.
