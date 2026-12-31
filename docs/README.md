# gdpm Documentation Hub

> **English** · [简体中文](./zh-CN/README.md) · Return to [Repository Overview](../README.md) · Online portal: [GitHub Pages](https://chaslui.github.io/gdpm/) ([简体中文](https://chaslui.github.io/gdpm/zh-CN/)) · Live sandbox: [VFS + OPFS + WASM Playground](https://chaslui.github.io/gdpm/playground/) · Auto-generated SSOT details: [Reference Matrix](./reference-matrix.md) · LLM index: [llms.txt](../llms.txt).

This hub organizes all specifications, Architecture Decision Records (ADRs), and machine-generated reference matrices for `gdpm` & `gdx` (Godot 4.7.2).

## Reading Paths by Role

| Role | Recommended Path |
| --- | --- |
| **Godot Developer** | [Repository Overview](../README.md) -> [Manifests & Resolution](./manifests-and-resolution.md) -> [CLI & CI/CD](./cli-and-ci.md) -> [`gdx` Runner](./gdx-runner.md) |
| **Core / Binding Contributor** | [System Architecture](./architecture.md) -> [Module Contracts](./module-contracts.md) -> [Storage & Linking](./storage-and-linking.md) -> [Performance](./performance.md) -> [ADRs](./adr/0001-single-core-eleven-entrypoints.md) |
| **AI Agent / MCP Integrator** | [Agent Integration](./agent-integration.md) -> [Reference Matrix](./reference-matrix.md) -> [JSON Schema](./json-schema.md) -> [Agent Skill](../skills/gdpm/SKILL.md) -> [llms.txt](../llms.txt) |
| **Security & CI Maintainer** | [Security & Roadmap](./security-and-roadmap.md) -> [Testing & Verification](./testing-and-verification.md) -> [Registries](./registries.md) -> [SECURITY.md](../SECURITY.md) |

## Documentation-as-Code Pipeline

```mermaid
flowchart LR
    SSOT["Source SSOT (core_cpp / schemas/v1 / tests)"] --> Gen["scripts/generate_docs.py"]
    Gen --> RefMatrix["docs/reference-matrix.md"]
    Gen --> HubMarkers["docs/README.md"]
    Gen --> LlmsIndex["llms.txt"]
    RefMatrix --> Audit["scripts/check_docs_engineering.py"]
    HubMarkers --> Audit
    LlmsIndex --> Audit
    Specs["docs/*.md & docs/adr/*.md"] --> Audit
    Audit --> SchemaVal["gdpm validate --schema"]
    Audit --> MermaidLint["mermaid-lint & markdownlint-cli2"]
    SchemaVal --> Gate["verify_local.py & CI static-audit"]
    MermaidLint --> Gate
```

## Live Invariant Summary

<!-- BEGIN:GDPM_GENERATED:INVARIANT_SUMMARY -->
| Invariant | Source of Truth | Count |
| --- | --- | :---: |
| Draft 2020-12 JSON Schemas | `schemas/v1/*.schema.json` | `7` |
| C ABI Exports | `core_cpp/include/gdpm_c_api.h` | `7` |
| Canonical `ERR_*` Codes | `core_cpp/src/agent_support.hpp` | `23` |
| MCP Tools | `core_cpp/src/engine.cpp` | `10` |
| MCP Resources | `core_cpp/src/engine.cpp` | `5` |
| MCP Prompts | `core_cpp/src/engine.cpp` | `4` |
| CLI Commands | `core_cpp/targets/cli_native/main.cpp` | `18` |
| Verification Cases (`T1–T93`) | `tests/*.py` | `93` |
<!-- END:GDPM_GENERATED:INVARIANT_SUMMARY -->

## Specification Catalog

<!-- BEGIN:GDPM_GENERATED:DOC_CATALOG -->
| Document | Title | Mermaid Diagrams | Tagged JSON Examples |
| --- | --- | :---: | :---: |
| [agent-integration.md](./agent-integration.md) | AI agent integration specification (CLI, MCP, Skill, and Code Mode) | `1` | `2` |
| [architecture.md](./architecture.md) | System architecture and Godot 4.7.2 multi-target engine design | `2` | `0` |
| [cli-and-ci.md](./cli-and-ci.md) | CLI Specification, CI/CD Pipelines, and Editor UX Design | `1` | `1` |
| [gdx-runner.md](./gdx-runner.md) | Ephemeral Tool Runner and Scaffolding (`gdx` Runner) | `2` | `1` |
| [json-schema.md](./json-schema.md) | JSON Schema specification and cross-runtime validation contract (Draft 2020-12) | `1` | `1` |
| [manifests-and-resolution.md](./manifests-and-resolution.md) | Manifest specification, deterministic lockfile, and flat dependency resolution | `1` | `3` |
| [module-contracts.md](./module-contracts.md) | Core module interface contracts and error code specification | `0` | `0` |
| [performance.md](./performance.md) | Performance engineering and hot-path optimization | `0` | `0` |
| [registries.md](./registries.md) | Multi-Registry Adapters and Network Reliability Design | `1` | `3` |
| [security-and-roadmap.md](./security-and-roadmap.md) | Security boundaries, threat model, and phased roadmap | `1` | `0` |
| [storage-and-linking.md](./storage-and-linking.md) | Storage engine and hybrid linking (Storage & Linking) | `3` | `1` |
| [testing-and-verification.md](./testing-and-verification.md) | Testing Strategy, Cross-Platform Verification, and Performance Benchmark Matrix | `0` | `0` |
| [reference-matrix.md](./reference-matrix.md) | SSOT Auto-Generated Reference Matrix | `0` | `0` |
<!-- END:GDPM_GENERATED:DOC_CATALOG -->

## Architecture Decision Records (ADRs)

<!-- BEGIN:GDPM_GENERATED:ADR_INDEX -->
| ADR | Title | Status |
| --- | --- | --- |
| [0000-template.md](./adr/0000-template.md) | ADR-0000: Architecture Decision Record Template | Proposed \| Accepted \| Deprecated \| Superseded by ADR-XXXX |
| [0001-single-core-eleven-entrypoints.md](./adr/0001-single-core-eleven-entrypoints.md) | ADR-0001: Single C++20 Core, 7-Function C ABI, and Eleven Entrypoints | Accepted |
| [0002-flat-semver-and-volume-sharded-cas.md](./adr/0002-flat-semver-and-volume-sharded-cas.md) | ADR-0002: Flat Single-Version SemVer and Volume-Sharded SHA-256 CAS | Accepted |
| [0003-agent-first-mcp-and-schema-ssot.md](./adr/0003-agent-first-mcp-and-schema-ssot.md) | ADR-0003: Agent-First MCP, Verbatim-Embedded Schemas, and Documentation SSOT | Accepted |
| [0004-bilingual-documentation-ssot-and-anti-split-brain.md](./adr/0004-bilingual-documentation-ssot-and-anti-split-brain.md) | ADR-0004: Bilingual Documentation SSOT and Anti-Split-Brain Gates | Accepted |
<!-- END:GDPM_GENERATED:ADR_INDEX -->
