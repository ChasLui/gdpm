# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Versioned Git engineering setup: `.editorconfig`, `.gitattributes` (diff drivers, generated/binary/export-ignore rules), `.gitignore` hardening, `.gitmessage`, `.git-blame-ignore-revs`, `.githooks/{pre-commit,commit-msg,pre-push}`, and `scripts/install_git_hooks.py`.
- GitHub governance & community files: `LICENSE` (MIT), `SECURITY.md`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `.github/CODEOWNERS`, `.github/PULL_REQUEST_TEMPLATE.md`, structured YAML Issue Forms, `.github/dependabot.yml`, `.github/labeler.yml`, `.github/release.yml`, and `.github/repo-settings.json`.
- Hardened Node-24 SHA-pinned GitHub Actions workflows: `ci.yml` (static audit, Ubuntu/macOS matrix, Docker smoke tests), `pr-governance.yml` (Conventional Commits title check, path/size labeling), `security.yml` (workflow supply-chain audit, CodeQL C++/Python, Dependency Review), and `release.yml` (cross-platform artifacts, GHCR OCI image, build provenance attestations, SHA256 checksums).
- `scripts/check_github_hygiene.py`, `scripts/sync_github_settings.py`, and automated Git/GitHub engineering test suite (`T61–T65`).
- Markdown Documentation Engineering upgrade: `.markdownlint-cli2.jsonc`, Documentation Hub (`docs/README.md`), ADRs (`docs/adr/0000–0003`), auto-generated SSOT matrix (`docs/reference-matrix.md`), `llms.txt`, `scripts/generate_docs.py`, `scripts/check_docs_engineering.py`, live schema validation for all 7/7 JSON Schemas across docs, and test suite `T66–T70`.
- Multi-Agent Environment Engineering upgrade: unified harness configs for Antigravity (`.agents/`), Claude Code (`.claude/` + `.mcp.json`), OpenAI Codex (`.codex/config.toml`), Gemini CLI (`.gemini/` + `GEMINI.md`), Oh My Pi (`.omp/`), Pi (`.pi/`), DeepSeek Harness (`.dsh/`), and Dev Container (`.devcontainer/devcontainer.json`), shared `scripts/gdpm_mcp_launcher.py` (7/8 configure MCP `--read-only`), `scripts/agent_guard_hook.py`, `scripts/doctor_agents.py`, `scripts/check_agent_environment.py`, and test suite `T71–T78`.
- GitHub Pages portal & WASM/OPFS Playground: bilingual (`en` + `zh-CN`) static documentation site built by `scripts/build_pages_site.py` + `scripts/pages/`, static assets in `web/site/`, browser sandbox in `web/playground/` (`worker.js`, `opfs-vfs.js`, `playground.js`), `pages.yml` workflow, and test suite `T79–T84`.
- Hardening & modularization pass (`T85–T92`): modularized `core_cpp/src/engine.cpp` into 7 focused translation units with single-pass hidden-visibility OBJECT build; tightened all 7 JSON Schemas with `additionalProperties: false` and `scripts/sync_embedded_schemas.py`; hardened all 5 language bindings and 16 pure GDScript fallback modules; fixed Pages placeholder NUL leak, XSS URI allowlist, and OPFS/worker races; unified `scripts/_audit_common.py`; hardened guard hooks, pre-commit, Dockerfiles, and CI workflows; removed stale documentation claims.

## [0.1.0] - 2026-12-22

### Added

- **PR #4 (Completeness Upgrade, `T51–T60`)**: Verbatim-embedded 7 JSON Schemas with offline RFC 6901 validators, multi-file `validate`, object-form `overrides`, selective `update`, multi-source `add`, `remove` lockfile/state sync, `init --template`/`--write-git-config`, `pack --dry-run`/`executable_paths`/`plugin.cfg` check, `store verify --quarantine/--repair`, `dlx_cache` pruning, `export-prepare --check-only --platform`, live progress callbacks, Windows portability guards, expanded WASM/GDExtension/`libgodot` bridges, full Pure GDScript CLI + 4-tab `GdpmPanel` UI + 23/23 GDScript remediations, and 5-language SDK helper parity.
- **PR #3 (Three-Phase Roadmap Full-Stack Landing, `T43–T50`)**: RFC-03 HTTP retry/ETag cache, Linux `FICLONE`, Asset Store Beta static bridge, 3-tier `gdx` with live Godot execution, Pure GDScript Godot 4.7.2 headless support, Rust/Go/C# SDK parity, `libgodot` symbol probing, WASM compilation target, and CI Node 24 migration.
- **PR #2 (Agent Engineering Upgrade, `T35–T42`)**: Canonical 23 `ERR_*` codes & remediations in `agent_support.hpp`, secret redaction, dotted `--fields` projection, non-interactive detection, full MCP server protocol (10 tools / 5 read-only, 5 resources, 4 prompts, single-use TOCTOU `plan_hash`), Code Mode SDK parity, `AGENTS.md`/`CLAUDE.md`, and `skills/gdpm/`.
- **PR #1 (Core Implementation, `T1–T34`)**: Zero-dependency C++20 core (`libgdpm_core` + C ABI), native `gdpm`/`gdx` CLIs, Pure GDScript fallback plugin, 7 Draft 2020-12 JSON Schemas, 5 language bindings, Docker OCI definitions, and end-to-end/security test suites.
