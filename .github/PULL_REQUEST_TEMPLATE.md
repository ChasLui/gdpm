## Summary

<!-- Briefly describe what changed and why. -->

## Type of Change

- [ ] `feat` (new feature)
- [ ] `fix` (bug fix)
- [ ] `perf` (performance improvement)
- [ ] `refactor` (code restructuring without behavior change)
- [ ] `docs` / `chore` / `ci` / `build` / `test`
- [ ] Breaking change (`!` in title)

## Linked Issues

Closes #

## Local Verification

- [ ] `python3 scripts/verify_local.py` passed locally (Static + Release `T1–T82` + ASan/UBSan `T1–T82`)
- [ ] `T20` performance budgets met (`BM-01 <= 50 ms`, `BM-02 <= 80 ms`)

## Guardrails & Security Checklist (`AGENTS.md`)

- [ ] Preserved 7 JSON Schemas (verbatim-synced with `core_cpp/src/embedded_schemas.hpp`)
- [ ] Preserved 7 C ABI exports in `core_cpp/include/gdpm_c_api.h`
- [ ] Preserved 23 canonical `ERR_*` codes across C++ core, `agent_support.hpp`, `skills/gdpm/`, and `gdpm_result.gd`
- [ ] Preserved 10 MCP tools (5 read-only), 5 resources, and 4 prompts
- [ ] POSIX-only calls guarded with `#if !defined(_WIN32)` and failures routed through `CommandResult::fail()`
- [ ] No secrets, tokens, or personal paths introduced; security gates intact (`zip_guard.hpp`, `is_link()`, `plan_hash` TOCTOU, secret redaction)
- [ ] GitHub Actions workflows pin actions to verified 40-char SHAs with minimal permissions
- [ ] `python3 scripts/check_docs_engineering.py` and `python3 scripts/generate_docs.py --check` passed
- [ ] `python3 scripts/check_agent_environment.py` passed
