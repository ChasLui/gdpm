# ADR-0003: Agent-First MCP, Verbatim-Embedded Schemas, and Documentation SSOT

- **Status**: Accepted
- **Date**: 2026-12-22
- **Scope**: `core_cpp`, `schemas`, `skills/gdpm`, `docs`, `scripts`

> Return to [Documentation Hub](../README.md) · [Repository Overview](../../README.md).

## Context

Autonomous coding agents and CI pipelines require deterministic machine-readable contracts, zero network dependency for validation, safe two-phase execution to prevent TOCTOU drift or accidental `@tool` execution, and up-to-date documentation that cannot silently diverge from C++ headers, JSON Schemas, or MCP definitions.

## Decision

1. **Maintain 7 Draft 2020-12 JSON Schemas in `schemas/v1/`** verbatim-embedded inside `core_cpp/src/embedded_schemas.hpp` so offline `gdpm validate` and `gdpm schema --format jsonschema|ts|pyi` match across C++ and GDScript with RFC 6901 JSON Pointer diagnostics.
2. **Expose a built-in stdio MCP server (`gdpm mcp`)** with 10 high-signal tools (5 exposed under `--read-only`), 5 resources, 4 prompts, secret redaction on every exit path, and single-use `plan_hash` TOCTOU enforcement between `gdpm_plan` and `gdpm_apply`.
3. **Standardize 23 canonical `ERR_*` codes** in `core_cpp/src/agent_support.hpp` with structured `remediation` entries mirrored in Pure GDScript (`addons/gdpm/core/gdpm_result.gd`) and `skills/gdpm/references/error-remediation.md`.
4. **Enforce Documentation-as-Code SSOT** via `scripts/generate_docs.py` (generating `docs/reference-matrix.md`, `docs/README.md` marker blocks, and `llms.txt`) and `scripts/check_docs_engineering.py` (validating links, anchors, Mermaid diagrams, live JSON schema examples, lint rules, and doc-to-code parity).

## Consequences

- **Positive**: Zero schema/error/MCP drift across runtime code, Agent skills, CLI help, and human documentation; safe read-only and dry-run workflows for AI agents; offline-first verification in air-gapped CI and pre-commit hooks.
- **Negative / Trade-offs**: Any addition or change to schemas, `ERR_*` codes, CLI commands, or MCP surface requires running `python3 scripts/generate_docs.py --write` and keeping documentation examples valid.

## Verification

- `scripts/verify_local.py` runs verbatim schema embedding checks, 23/23 `ERR_*` parity checks, `check_docs_engineering.py`, `generate_docs.py --check`, and `T66–T70`.
- Detailed specification: [JSON Schema](../json-schema.md), [Agent Integration](../agent-integration.md), and [Reference Matrix](../reference-matrix.md).
