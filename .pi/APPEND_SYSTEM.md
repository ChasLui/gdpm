# gdpm Workspace Guardrails for Pi

Follow root [AGENTS.md](../AGENTS.md) and [skills/gdpm/SKILL.md](../skills/gdpm/SKILL.md) for all repository changes.

- Keep 7 JSON Schemas, 7 C ABI exports, 23 canonical `ERR_*` codes, and 10 MCP tools (5 read-only) / 5 resources / 4 prompts in sync.
- Keep canonical English docs and 1:1 `zh-CN` mirrors synced via `python3 scripts/sync_i18n_docs.py --check`.
- Keep the project MCP server defaulting to `--read-only` via `scripts/gdpm_mcp_launcher.py`.
- Never disable `zip_guard.hpp`, `is_link()` deletion guards, single-use `plan_hash` TOCTOU checks, or secret redaction.
- Run `python3 scripts/verify_local.py` before opening or updating any Pull Request.
