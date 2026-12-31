# Sync SSOT Documentation

Regenerate and validate all documentation artifacts:

- `python3 scripts/generate_docs.py --write`
- `python3 scripts/generate_docs.py --check`
- `python3 scripts/sync_i18n_docs.py --check`
- `python3 scripts/check_docs_engineering.py`
- `markdownlint-cli2 "**/*.md" ".agents/**/*.md" ".claude/**/*.md" ".gemini/**/*.md" ".omp/**/*.md" ".pi/**/*.md" "#build/**"`
- `mermaid-lint README.md README.zh-CN.md AGENTS.md GEMINI.md docs/*.md docs/adr/*.md docs/zh-CN/*.md docs/zh-CN/adr/*.md`
