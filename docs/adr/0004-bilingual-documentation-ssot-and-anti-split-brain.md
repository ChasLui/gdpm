# ADR-0004: Bilingual Documentation SSOT and Anti-Split-Brain Gates

> Return to [Repository Overview](../../README.md) · [Documentation Hub](../README.md) · [简体中文](../zh-CN/adr/0004-bilingual-documentation-ssot-and-anti-split-brain.md)

- **Status**: Accepted
- **Date**: 2026-12-31
- **Deciders**: Core Maintainers

## Context

Previously, `gdpm` kept twelve technical specifications, `README.md`, and `docs/README.md` in Simplified Chinese while ADRs, Agent Skills, governance files, `docs/reference-matrix.md`, and `llms.txt` stayed in English. GitHub Pages built both `/` and `/zh-CN/` portals from those single-language files and injected a `source-lang-notice` fallback banner whenever a page did not match the selected locale. Maintaining separate ad-hoc translations without structural checks risks silent split-brain drift across prose, schema examples, error codes, and agent instructions.

## Decision

1. **Canonical English with 1:1 `zh-CN` mirrors**: Keep all canonical sources in English at standard discovery paths (`README.md`, `docs/*.md`, `docs/adr/*.md`, `skills/gdpm/**`, root governance files, and `llms.txt`). Map every Simplified Chinese mirror deterministically through `scripts/sync_i18n_docs.py`:
   - `README.md` maps to `README.zh-CN.md`.
   - `llms.txt` maps to `llms-zh.txt`.
   - `docs/<subpath>` maps to `docs/zh-CN/<subpath>`.
   - `skills/gdpm/<subpath>` maps to `docs/zh-CN/skills/gdpm/<subpath>`.
   - Root `<FILE>.md` maps to `docs/zh-CN/<FILE>.md`.
2. **Dual-language SSOT generation**: Generate `docs/reference-matrix.md`, `docs/zh-CN/reference-matrix.md`, `llms.txt`, `llms-zh.txt`, and the generated marker blocks in both `docs/README.md` and `docs/zh-CN/README.md` from one source extraction pass in `scripts/generate_docs.py`.
3. **Cryptographic source-hash and structural parity gate**: Stamp every non-generated `zh-CN` mirror with `<!-- gdpm:i18n canonical=<path> sha256=<16-hex> -->`. Enforce hash freshness, language purity, H1/H2 counts, fenced code block languages, Mermaid diagram types, parsed `<!-- gdpm:schema=... -->` JSON examples, `ERR_*` codes, `gdpm://` URIs, `schemas/v1/*.schema.json` paths, MCP tool names, and `T1–T<N>` test ranges inside `scripts/sync_i18n_docs.py`.
4. **Five-layer enforcement**: Run parity and anti-split-brain checks across `scripts/sync_i18n_docs.py`, `scripts/check_docs_engineering.py`, `.githooks/pre-commit` (staged blob inspection), `scripts/verify_local.py` / GitHub Actions `static-audit`, and `scripts/pages/verifier.py` (banning `source-lang-notice` and enforcing HTML body language purity). Reference `scripts/sync_i18n_docs.py` across all agent harness doc rules and `sync-docs` commands.

## Consequences

- Every GitHub Markdown document and GitHub Pages route serves native English and Simplified Chinese content without fallback banners.
- Agent harness discovery paths (`AGENTS.md`, `CLAUDE.md`, `GEMINI.md`, `skills/gdpm/SKILL.md`) stay unique with zero duplicate shadowing.
- Editing a canonical English file requires updating its `zh-CN` mirror and running `python3 scripts/sync_i18n_docs.py --stamp <path>` before commit; pre-commit and CI block stale or half-staged translations.
- Adding a new specification, ADR, or skill reference increases work to maintain two language files, offset by deterministic scaffolding and automated parity verification.
