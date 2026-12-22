---
alwaysApply: true
agents:
  - main
  - implementer
  - reviewer
---

# gdpm Guardrails for Oh My Pi

Follow root `AGENTS.md` for all architectural invariants and change checklists:

- Keep 7 JSON Schemas, 7 C ABI exports, 23 `ERR_*` codes, and 10 MCP tools (5 read-only) / 5 resources / 4 prompts in sync.
- Run `python3 scripts/verify_local.py` before opening or updating any Pull Request.
- Never commit secrets, credentials, or personal machine paths.
