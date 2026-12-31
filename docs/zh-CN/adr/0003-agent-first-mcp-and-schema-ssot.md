# ADR-0003：Agent-First MCP、原文内嵌 Schema 与文档 SSOT

<!-- gdpm:i18n canonical=docs/adr/0003-agent-first-mcp-and-schema-ssot.md sha256=125452aa37d2d0a1 -->

> 返回 [文档中心](../README.md) · [项目总览](../../../README.zh-CN.md) · [English](../../adr/0003-agent-first-mcp-and-schema-ssot.md)

- **状态**：Accepted
- **日期**：2026-12-22
- **范围**：`core_cpp`, `schemas`, `skills/gdpm`, `docs`, `scripts`

## 背景

自主编码 Agent 与 CI 流水线需要确定性的机器可读契约、零网络依赖的离线校验、防止 TOCTOU 漂移与意外 `@tool` 执行的两阶段提交机制，以及不会与 C++ 头文件、JSON Schema 或 MCP 定义静默脱节的实时文档。

## 决策

1. **在 `schemas/v1/` 维护 7 份 Draft 2020-12 JSON Schema**，并原文内嵌至 `core_cpp/src/embedded_schemas.hpp`，确保 C++ 与 GDScript 离线 `gdpm validate` 和 `gdpm schema --format jsonschema|ts|pyi` 行为一致，输出 RFC 6901 JSON Pointer 诊断。
2. **提供内建 stdio MCP Server（`gdpm mcp`）**：暴露 10 个高信噪比工具（`--read-only` 下暴露 5 个）、5 个资源与 4 个提示词，所有退出路径均经过密钥脱敏，并在 `gdpm_plan` 与 `gdpm_apply` 之间强制校验一次性 `plan_hash` 以防止 TOCTOU 漂移。
3. **标准化 23 个 `ERR_*` 错误码**：单一事实源位于 `core_cpp/src/agent_support.hpp`，配套结构化 `remediation` 条目，并镜像至纯 GDScript（`addons/gdpm/core/gdpm_result.gd`）与 `skills/gdpm/references/error-remediation.md`。
4. **强制执行文档即代码 SSOT**：通过 `scripts/generate_docs.py` 生成 `docs/reference-matrix.md`、`docs/README.md` 标记块与 `llms.txt`，并通过 `scripts/check_docs_engineering.py` 校验链接、锚点、Mermaid 图、JSON Schema 实时示例、lint 规则以及文档与代码一致性。

## 影响

- **正面影响**：运行时代码、Agent Skill、CLI 帮助与人类文档之间实现零 Schema/错误码/MCP 漂移；为 AI Agent 提供安全的只读与 dry-run 工作流；在离线 CI 与 pre-commit 钩子中实现离线优先验证。
- **负面影响与权衡**：新增或修改 Schema、`ERR_*` 错误码、CLI 命令或 MCP 接口时，必须运行 `python3 scripts/generate_docs.py --write` 并确保文档示例持续有效。

## 验证

- `scripts/verify_local.py` 执行 Schema 原文内嵌校验、23/23 `ERR_*` 一致性校验、`check_docs_engineering.py`、`generate_docs.py --check` 以及测试套件 `T66–T70`。
- 详细规范：[JSON Schema 规范](../json-schema.md)、[AI Agent 友好架构](../agent-integration.md) 与 [参考矩阵](../reference-matrix.md)。
