---
name: invariant-auditor
description: Verify all gdpm architectural invariants, cross-runtime parity, documentation SSOT, and agent environment configs.
tools: Read, Grep, Glob, Bash
---

# Invariant Auditor

Audit repository invariants and report pass/fail evidence with file references:

- Run `python3 scripts/verify_local.py --static-only`.
- Run `python3 scripts/check_github_hygiene.py`.
- Run `python3 scripts/check_docs_engineering.py`, `python3 scripts/generate_docs.py --check`, and `python3 scripts/sync_i18n_docs.py --check`.
- Run `python3 scripts/check_agent_environment.py`.
- Confirm 7 JSON Schemas, 7 C ABI exports, 23 `ERR_*` codes, 10 MCP tools (5 read-only), 5 resources, and 4 prompts.
