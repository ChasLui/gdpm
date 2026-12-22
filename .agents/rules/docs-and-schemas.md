# Schemas and Documentation Rules

- Maintain exactly **7 Draft 2020-12 JSON Schemas** in `schemas/v1/`, verbatim-embedded in `core_cpp/src/embedded_schemas.hpp`.
- Preserve `additionalProperties: false` on `cli-envelope.schema.json` and `mcp-plan.schema.json`.
- Tag every JSON example in Markdown docs with `<!-- gdpm:schema=<target> -->` (or `none`) so live `gdpm validate` verifies 7/7 schemas.
- After changing schemas, C ABI, `ERR_*` codes, MCP surface, CLI commands, or test suites, run `python3 scripts/generate_docs.py --write`.
- Validate Markdown with `python3 scripts/check_docs_engineering.py`, `markdownlint-cli2`, and `mermaid-lint`.
