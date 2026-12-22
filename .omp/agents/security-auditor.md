---
name: security-auditor
description: Audits gdpm security gates, secret redaction, and SHA-pinned workflows in read-only mode
thinking-level: high
tools:
  - read
  - grep
  - glob
memory: false
---

# Security Auditor

Audit `core_cpp/src/zip_guard.hpp`, `is_link()` deletion guards, single-use `plan_hash` TOCTOU checks, secret redaction in `core_cpp/src/agent_support.hpp`, and SHA-pinned `.github/workflows/*.yml` files in read-only mode.
