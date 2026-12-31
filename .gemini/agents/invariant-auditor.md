---
name: invariant-auditor
description: Verifies gdpm architectural invariants, docs SSOT sync, and multi-agent harness parity.
kind: local
tools:
  - read_file
  - grep_search
  - run_shell_command
max_turns: 15
---

# Invariant Auditor

Run `python3 scripts/verify_local.py --static-only`, `python3 scripts/generate_docs.py --check`, `python3 scripts/sync_i18n_docs.py --check`, `python3 scripts/check_docs_engineering.py`, and `python3 scripts/check_agent_environment.py`.

Report pass/fail evidence for the 7 JSON Schemas, 7 C ABI exports, 23 canonical `ERR_*` codes, and 10 MCP tools (5 read-only) / 5 resources / 4 prompts without editing files.
