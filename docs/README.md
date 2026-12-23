# gdpm Documentation Hub

> Return to [Repository Overview](../README.md) · Online portal: [GitHub Pages](https://chaslui.github.io/gdpm/) ([简体中文](https://chaslui.github.io/gdpm/zh-CN/)) · Live sandbox: [VFS + OPFS + WASM Playground](https://chaslui.github.io/gdpm/playground/) · Auto-generated SSOT details: [Reference Matrix](./reference-matrix.md) · LLM index: [llms.txt](../llms.txt).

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
| Verification Cases (`T1–T84`) | `tests/*.py` | `84` |
<!-- END:GDPM_GENERATED:INVARIANT_SUMMARY -->

## Specification Catalog

<!-- BEGIN:GDPM_GENERATED:DOC_CATALOG -->
| Document | Title | Mermaid Diagrams | Tagged JSON Examples |
| --- | --- | :---: | :---: |
| [agent-integration.md](./agent-integration.md) | AI Agent 友好架构规范（CLI / MCP / Skill / Code Mode） | `1` | `2` |
| [architecture.md](./architecture.md) | 系统架构与 Godot 4.7.2 多入口引擎协同设计 | `2` | `0` |
| [cli-and-ci.md](./cli-and-ci.md) | CLI 规范、CI/CD 流水线与编辑器 UX 设计 | `1` | `1` |
| [gdx-runner.md](./gdx-runner.md) | 临时工具执行器与脚手架机制（`gdx` Runner） | `2` | `1` |
| [json-schema.md](./json-schema.md) | JSON Schema 规范与跨运行时校验契约（Draft 2020-12） | `1` | `1` |
| [manifests-and-resolution.md](./manifests-and-resolution.md) | 清单规范、确定性锁文件与扁平化依赖解析 | `1` | `4` |
| [module-contracts.md](./module-contracts.md) | 核心模块接口契约与错误码规范（Module Contracts） | `0` | `0` |
| [performance.md](./performance.md) | 高性能架构与百倍加速工程规范（Performance Engineering） | `0` | `0` |
| [registries.md](./registries.md) | 多注册表适配器与网络可靠性设计 | `1` | `3` |
| [security-and-roadmap.md](./security-and-roadmap.md) | 安全边界、威胁模型与分阶段实施路线 | `1` | `0` |
| [storage-and-linking.md](./storage-and-linking.md) | 存储引擎与混合链接机制（Storage & Linking） | `3` | `2` |
| [testing-and-verification.md](./testing-and-verification.md) | 测试策略、跨平台验证与百倍性能基准矩阵（Testing & Verification） | `0` | `0` |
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
<!-- END:GDPM_GENERATED:ADR_INDEX -->
