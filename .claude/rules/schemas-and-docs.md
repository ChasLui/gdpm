---
paths:
  - "schemas/**"
  - "docs/**"
  - "skills/**"
---

# Schemas and Documentation Engineering Rules

- Maintain 7 Draft 2020-12 JSON Schemas in `schemas/v1/` verbatim-synced with `core_cpp/src/embedded_schemas.hpp`.
- Keep `additionalProperties: false` on `cli-envelope.schema.json` and `mcp-plan.schema.json`.
- Tag every JSON fenced block in docs with `<!-- gdpm:schema=<target> -->` (or `none`).
- Keep canonical English docs and 1:1 `zh-CN` mirrors (`README.zh-CN.md`, `docs/zh-CN/**`) synced using `python3 scripts/sync_i18n_docs.py --stamp <path>` and `--check`.
- Run `python3 scripts/generate_docs.py --write` after changing schemas, C ABI, `ERR_*` codes, MCP surface, CLI commands, or tests.
- Ensure `python3 scripts/check_docs_engineering.py`, `python3 scripts/sync_i18n_docs.py --check`, `markdownlint-cli2`, and `mermaid-lint` exit 0.
