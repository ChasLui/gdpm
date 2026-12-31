# gdpm 文档中心

<!-- gdpm:i18n canonical=docs/README.md sha256=9163953f40387710 -->

> [English](../README.md) · **简体中文** · 返回 [项目总览](../../README.zh-CN.md) · 在线门户：[GitHub Pages](https://chaslui.github.io/gdpm/zh-CN/)（[English](https://chaslui.github.io/gdpm/)）· 在线演练场：[VFS + OPFS + WASM Playground](https://chaslui.github.io/gdpm/playground/) · 自动生成 SSOT 详情：[参考矩阵](./reference-matrix.md) · LLM 索引：[llms-zh.txt](../../llms-zh.txt)。

本中心汇聚 `gdpm` 与 `gdx`（Godot 4.7.2）的全部核心规范、架构决策记录（ADR）以及自动生成的参考矩阵。

## 按角色阅读路径

| 角色 | 推荐路径 |
| --- | --- |
| **Godot 开发者** | [项目总览](../../README.zh-CN.md) -> [清单规范与依赖解析](./manifests-and-resolution.md) -> [CLI、CI/CD 与编辑器 UX](./cli-and-ci.md) -> [`gdx` 运行器](./gdx-runner.md) |
| **核心与绑定贡献者** | [系统架构](./architecture.md) -> [模块接口契约](./module-contracts.md) -> [存储与混合链接](./storage-and-linking.md) -> [高性能架构](./performance.md) -> [ADR](./adr/0001-single-core-eleven-entrypoints.md) |
| **AI Agent 与 MCP 集成方** | [AI Agent 友好架构](./agent-integration.md) -> [参考矩阵](./reference-matrix.md) -> [JSON Schema](./json-schema.md) -> [Agent Skill](./skills/gdpm/SKILL.md) -> [llms-zh.txt](../../llms-zh.txt) |
| **安全与 CI 维护者** | [安全边界与路线图](./security-and-roadmap.md) -> [测试策略与验证](./testing-and-verification.md) -> [多注册表适配器](./registries.md) -> [SECURITY.md](./SECURITY.md) |

## 文档即代码流水线

```mermaid
flowchart LR
    SSOT["源码 SSOT (core_cpp / schemas/v1 / tests)"] --> Gen["scripts/generate_docs.py"]
    Gen --> RefMatrix["docs/reference-matrix.md & zh-CN"]
    Gen --> HubMarkers["docs/README.md & zh-CN"]
    Gen --> LlmsIndex["llms.txt & llms-zh.txt"]
    RefMatrix --> Audit["scripts/check_docs_engineering.py"]
    HubMarkers --> Audit
    LlmsIndex --> Audit
    Specs["docs/*.md, docs/adr/*.md & docs/zh-CN/**"] --> Audit
    Audit --> SchemaVal["gdpm validate --schema"]
    Audit --> MermaidLint["mermaid-lint & markdownlint-cli2"]
    SchemaVal --> Gate["verify_local.py & CI static-audit"]
    MermaidLint --> Gate
```

## 实时不变式摘要

<!-- BEGIN:GDPM_GENERATED:INVARIANT_SUMMARY -->
| 不变量 | 权威来源 | 数量 |
| --- | --- | :---: |
| Draft 2020-12 JSON Schema | `schemas/v1/*.schema.json` | `7` |
| C ABI 导出函数 | `core_cpp/include/gdpm_c_api.h` | `7` |
| 规范 `ERR_*` 错误码 | `core_cpp/src/agent_support.hpp` | `23` |
| MCP 工具 | `core_cpp/src/engine.cpp` | `10` |
| MCP 资源 | `core_cpp/src/engine.cpp` | `5` |
| MCP 提示词 | `core_cpp/src/engine.cpp` | `4` |
| CLI 命令 | `core_cpp/targets/cli_native/main.cpp` | `18` |
| 验证用例（`T1–T93`） | `tests/*.py` | `93` |
<!-- END:GDPM_GENERATED:INVARIANT_SUMMARY -->

## 核心规范目录

<!-- BEGIN:GDPM_GENERATED:DOC_CATALOG -->
| 文档 | 标题 | Mermaid 图 | 已标注 JSON 示例 |
| --- | --- | :---: | :---: |
| [agent-integration.md](./agent-integration.md) | AI Agent 友好架构规范（CLI / MCP / Skill / Code Mode） | `1` | `2` |
| [architecture.md](./architecture.md) | 系统架构与 Godot 4.7.2 多入口引擎协同设计 | `2` | `0` |
| [cli-and-ci.md](./cli-and-ci.md) | CLI 规范、CI/CD 流水线与编辑器 UX 设计 | `1` | `1` |
| [gdx-runner.md](./gdx-runner.md) | 临时工具执行器与脚手架机制（`gdx` Runner） | `2` | `1` |
| [json-schema.md](./json-schema.md) | JSON Schema 规范与跨运行时校验契约（Draft 2020-12） | `1` | `1` |
| [manifests-and-resolution.md](./manifests-and-resolution.md) | 清单规范、确定性锁文件与扁平化依赖解析 | `1` | `3` |
| [module-contracts.md](./module-contracts.md) | 核心模块接口契约与错误码规范（Module Contracts） | `0` | `0` |
| [performance.md](./performance.md) | 高性能架构与热路径优化规范（Performance Engineering） | `0` | `0` |
| [registries.md](./registries.md) | 多注册表适配器与网络可靠性设计 | `1` | `3` |
| [security-and-roadmap.md](./security-and-roadmap.md) | 安全边界、威胁模型与分阶段实施路线 | `1` | `0` |
| [storage-and-linking.md](./storage-and-linking.md) | 存储引擎与混合链接机制（Storage & Linking） | `3` | `1` |
| [testing-and-verification.md](./testing-and-verification.md) | 测试策略、跨平台验证与性能基准矩阵（Testing & Verification） | `0` | `0` |
| [reference-matrix.md](./reference-matrix.md) | SSOT 自动生成参考矩阵 | `0` | `0` |
<!-- END:GDPM_GENERATED:DOC_CATALOG -->

## 架构决策记录（ADR）

<!-- BEGIN:GDPM_GENERATED:ADR_INDEX -->
| ADR | 标题 | 状态 |
| --- | --- | --- |
| [0000-template.md](./adr/0000-template.md) | ADR-0000：架构决策记录模板 | Proposed \| Accepted \| Deprecated \| Superseded by ADR-XXXX |
| [0001-single-core-eleven-entrypoints.md](./adr/0001-single-core-eleven-entrypoints.md) | ADR-0001：单一 C++20 核心、7 函数 C ABI 与十一类入口 | Accepted |
| [0002-flat-semver-and-volume-sharded-cas.md](./adr/0002-flat-semver-and-volume-sharded-cas.md) | ADR-0002：单版本扁平化 SemVer 与按卷分库 SHA-256 CAS | Accepted |
| [0003-agent-first-mcp-and-schema-ssot.md](./adr/0003-agent-first-mcp-and-schema-ssot.md) | ADR-0003：Agent-First MCP、原文内嵌 Schema 与文档 SSOT | Accepted |
| [0004-bilingual-documentation-ssot-and-anti-split-brain.md](./adr/0004-bilingual-documentation-ssot-and-anti-split-brain.md) | ADR-0004：双语文档单一事实源与防双写脑裂门禁 | Accepted |
<!-- END:GDPM_GENERATED:ADR_INDEX -->
