# gdpm-dev Plugin Guardrails

Follow the canonical repository rules in root `AGENTS.md` and the progressive workflow in `skills/gdpm/SKILL.md`.

- Run `python3 scripts/verify_local.py` before opening or updating any Pull Request.
- Prefer read-only MCP inspection (`gdpm_inspect`, `gdpm_plan`) before any mutating command.
- Keep all agent environment configs passing `python3 scripts/check_agent_environment.py`.
