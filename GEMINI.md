# GEMINI.md — gdpm Workspace Instructions

See [AGENTS.md](./AGENTS.md) for the full architecture map and change checklist.

## Non-Negotiable Invariants

- **7 JSON Schemas** in `schemas/v1/` (verbatim-embedded in `core_cpp/src/embedded_schemas.hpp`).
- **7 C ABI exports** in `core_cpp/include/gdpm_c_api.h`.
- **23 canonical `ERR_*` codes** aligned across `core_cpp/src/agent_support.hpp`, C++ core emissions, `addons/gdpm/core/gdpm_result.gd`, and `skills/gdpm/references/error-remediation.md`.
- **10 MCP tools** (5 exposed under `--read-only`), **5 MCP resources**, **4 MCP prompts**.
- **Zero extra third-party runtime dependencies** in `core_cpp/` (links only system `zlib`, `libcurl`, and `dl`) with strict `-Wall -Wextra -Werror`.
- **Markdown Docs SSOT**: `python3 scripts/check_docs_engineering.py` and `python3 scripts/generate_docs.py --check`.
- **Bilingual Documentation SSOT**: 30 EN/`zh-CN` pairs (5 ADRs) verified by `python3 scripts/sync_i18n_docs.py --check`; stamp updated canonical EN docs with `python3 scripts/sync_i18n_docs.py --stamp <path>`.
- **Multi-Agent Environment**: `python3 scripts/check_agent_environment.py` and `python3 scripts/doctor_agents.py --portable --json`.
- **SHA-pinned Node-24 GitHub Actions** with minimal `permissions:`, explicit `timeout-minutes:`, and zero secrets or personal paths.

## Verification Command

```bash
python3 scripts/verify_local.py
```
