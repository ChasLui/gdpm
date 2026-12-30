# Sync SSOT Documentation

Regenerate and validate all documentation artifacts:

- `python3 scripts/generate_docs.py --write`
- `python3 scripts/generate_docs.py --check`
- `python3 scripts/check_docs_engineering.py`
- `markdownlint-cli2 "**/*.md" ".agents/**/*.md" ".claude/**/*.md" ".gemini/**/*.md" ".omp/**/*.md" ".pi/**/*.md" "#build/**"`
- `mermaid-lint README.md AGENTS.md GEMINI.md docs/*.md docs/adr/*.md`
