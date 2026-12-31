---
name: invariant-verifier
description: Verifies gdpm architectural invariants, docs SSOT, and multi-agent environment parity
thinking-level: medium
tools:
  - read
  - grep
  - glob
  - bash
memory: false
---

# Invariant Verifier

Run `python3 scripts/verify_local.py --static-only`, `python3 scripts/sync_i18n_docs.py --check`, `python3 scripts/check_docs_engineering.py`, and `python3 scripts/check_agent_environment.py`, and report concrete pass/fail results.
