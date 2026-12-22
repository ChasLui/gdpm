# AGENTS.md — gdpm Repository Guardrails

## Architecture Map

- `core_cpp/`: Zero-dependency C++20 core (`libgdpm_core`, C ABI `include/gdpm_c_api.h`), native CLIs (`targets/cli_native/`), GDExtension, `libgodot` host, and WASM bridges.
  - `src/agent_support.hpp`: Single source of truth for the 23 canonical `ERR_*` codes, default remediations, secret redaction, dotted `--fields` projection, and non-interactive detection.
  - `src/engine.cpp`: Command engine, deterministic lockfile, CAS install/prune, reload signals, TS/PYI stub generation, and built-in MCP stdio server.
- `addons/gdpm/`: Pure GDScript fallback plugin and editor UI bridge.
- `bindings/`: Language SDKs over C ABI or CLI (`python/`, `nodejs/`, `csharp/`, `rust/`, `go/`).
- `schemas/v1/`: 7 Draft 2020-12 JSON Schemas (`additionalProperties: false` on envelopes and plans).
- `skills/gdpm/`: Progressive Agent Skill (`SKILL.md` + `references/`).
- `tests/`: End-to-end, security, cross-runtime, Agent, and Git/GitHub engineering suites (`T1–T65`).
- `.githooks/`: Versioned Git hooks (`pre-commit`, `commit-msg`, `pre-push`) installed via `python3 scripts/install_git_hooks.py`.
- `.github/`: Governance templates, `CODEOWNERS`, Dependabot, labeler, declarative `repo-settings.json`, and SHA-pinned Node-24 workflows (`ci.yml`, `pr-governance.yml`, `security.yml`, `release.yml`).
- `scripts/check_github_hygiene.py`: Static Git/GitHub supply-chain & hygiene linter (enforced by `verify_local.py` and CI).
- `scripts/verify_local.py`: Unified static audit, Release build, and ASan+UBSan verification gate (`--static-only`, `--skip-asan`).

## Non-Negotiable Invariants

- **7 JSON Schemas** in `schemas/v1/`.
- **7 C ABI exports** in `core_cpp/include/gdpm_c_api.h`.
- **23 canonical `ERR_*` codes** aligned across `core_cpp/src/agent_support.hpp`, `core_cpp/` error emissions, and `skills/gdpm/references/error-remediation.md`.
- **10 MCP tools** (5 exposed under `--read-only`), **5 MCP resources**, **4 MCP prompts**.
- **Zero extra runtime dependencies** in `core_cpp/` and strict `-Wall -Wextra -Werror` compilation.
- **No secrets or personal paths** in tracked files (use env vars or ignored `.gdpmrc`).
- **Performance budgets** enforced by `T20`: BM-01 hot-install `<= 50 ms`, BM-02 CAS tree clone `<= 80 ms`.
- **SHA-pinned Node-24 GitHub Actions**: Every `uses:` in `.github/workflows/*.yml` must pin a verified 40-char commit SHA with version comment, minimal `permissions:`, explicit `timeout-minutes:`, and zero `pull_request_target` or untrusted `${{ ... }}` interpolation in `run:`.

## Verification Command

Run before opening or updating any PR:

```bash
python3 scripts/verify_local.py
```

This executes static parity, Git/GitHub hygiene & privacy checks, Release build + `T1–T65`, and ASan+UBSan build + `T1–T65`.

## Change Checklist

1. Guard any POSIX-only call with `#if !defined(_WIN32)`.
2. Route all error failures through `CommandResult::fail()` so redaction and default `remediation` apply automatically.
3. Preserve `additionalProperties: false` when editing `cli-envelope.schema.json` or `mcp-plan.schema.json`.
4. Update matching docs in `skills/gdpm/references/` whenever CLI flags, MCP surface, or `ERR_*` codes change.
5. Never disable security gates (`zip_guard.hpp`, `is_link()` guard, `plan_hash` single-use TOCTOU check, secret redaction).
