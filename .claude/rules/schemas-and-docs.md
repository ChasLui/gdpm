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
- Run `python3 scripts/generate_docs.py --write` after changing schemas, C ABI, `ERR_*` codes, MCP surface, CLI commands, or tests.
- Ensure `python3 scripts/check_docs_engineering.py`, `markdownlint-cli2`, and `mermaid-lint` exit 0.
