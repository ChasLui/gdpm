---
description: Audit gdpm security gates, supply-chain hygiene, and privacy invariants
argument-hint: "[scope]"
---

# Security Audit

Perform a read-only security audit focused on `${@:-core_cpp/src/zip_guard.hpp, is_link() guards, plan_hash TOCTOU checks, secret redaction in core_cpp/src/agent_support.hpp, and SHA-pinned workflows in .github/workflows/}`.

Report concrete file paths, line numbers, severity, and remediation guidance without modifying files.
