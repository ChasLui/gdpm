# ADR-0004：双语文档单一事实源与防双写脑裂门禁

<!-- gdpm:i18n canonical=docs/adr/0004-bilingual-documentation-ssot-and-anti-split-brain.md sha256=91404810b09039f9 -->

> 返回 [项目总览](../../../README.zh-CN.md) · [文档中心](../README.md) · [English](../../adr/0004-bilingual-documentation-ssot-and-anti-split-brain.md)

- **Status**：Accepted
- **Date**：2026-12-31
- **Deciders**：Core Maintainers

## Context

此前，`gdpm` 将 12 份技术规范、`README.md` 与 `docs/README.md` 写作简体中文，而 ADR、Agent Skill、治理文档、`docs/reference-matrix.md` 与 `llms.txt` 为英文。GitHub Pages 基于同一批单语文件构建 `/` 与 `/zh-CN/` 站点，并在页面语言与所选语言不一致时注入 `source-lang-notice` 回退提示横幅。若缺少结构化校验，人工维护双份翻译极易在正文、Schema 示例、错误码与 Agent 规则之间产生双写脑裂。

## Decision

1. **英文规范源与 1:1 `zh-CN` 镜像**：将所有规范源文件统一保留在标准发现路径下的英文版本（`README.md`、`docs/*.md`、`docs/adr/*.md`、`skills/gdpm/**`、根目录治理文档与 `llms.txt`）。所有简体中文镜像由 `scripts/sync_i18n_docs.py` 按固定规则映射：
   - `README.md` 映射为 `README.zh-CN.md`。
   - `llms.txt` 映射为 `llms-zh.txt`。
   - `docs/<subpath>` 映射为 `docs/zh-CN/<subpath>`。
   - `skills/gdpm/<subpath>` 映射为 `docs/zh-CN/skills/gdpm/<subpath>`。
   - 根目录 `<FILE>.md` 映射为 `docs/zh-CN/<FILE>.md`。
2. **双语 SSOT 联合生成**：`scripts/generate_docs.py` 在单次源码提取中同步生成 `docs/reference-matrix.md`、`docs/zh-CN/reference-matrix.md`、`llms.txt`、`llms-zh.txt`，以及 `docs/README.md` 与 `docs/zh-CN/README.md` 中的全部自动生成标记块。
3. **源哈希与结构一致性门禁**：每份非自动生成的 `zh-CN` 镜像均写入 `<!-- gdpm:i18n canonical=<path> sha256=<16-hex> -->`。`scripts/sync_i18n_docs.py` 统一校验哈希新鲜度、语言纯度、H1/H2 数量、代码块语言列表、Mermaid 图类型、`<!-- gdpm:schema=... -->` 解析后 JSON 一致性、`ERR_*` 错误码、`gdpm://` URI、`schemas/v1/*.schema.json` 路径、MCP 工具名与 `T1–T<N>` 测试范围。
4. **五层防脑裂防线**：在 `scripts/sync_i18n_docs.py`、`scripts/check_docs_engineering.py`、`.githooks/pre-commit`（检查暂存区 blob）、`scripts/verify_local.py` / GitHub Actions `static-audit` 以及 `scripts/pages/verifier.py`（禁止 `source-lang-notice` 并校验 HTML 正文语言纯度）五个层级执行同一契约，并在所有 Agent harness 文档规则与 `sync-docs` 命令中显式引用 `scripts/sync_i18n_docs.py`。

## Consequences

- GitHub 仓库 Markdown 与 GitHub Pages 全站路由均提供原生英文与简体中文正文，不再出现语言回退提示横幅。
- Agent harness 发现路径（`AGENTS.md`、`CLAUDE.md`、`GEMINI.md`、`skills/gdpm/SKILL.md`）保持唯一，不会出现重复影子文件。
- 修改英文规范源时必须同步更新对应 `zh-CN` 镜像并运行 `python3 scripts/sync_i18n_docs.py --stamp <path>`；pre-commit 与 CI 会阻断陈旧或仅暂存单侧的提交。
- 新增规范、ADR 或技能参考文档时需同时维护双语版本，但确定性生成脚本与自动一致性门禁可显著降低人工核对成本。
