---
description: Synchronize and audit SSOT Markdown documentation and reference matrix
argument-hint: "[--check|--write]"
---

# Sync Documentation

Run `python3 scripts/generate_docs.py ${1:---check}`, then run `python3 scripts/sync_i18n_docs.py --check` and `python3 scripts/check_docs_engineering.py --gdpm-bin build/gdpm` and report any drift, broken links, schema errors, or Mermaid issues.
