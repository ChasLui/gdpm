# AGENTS.md — gdpm 仓库护栏规范

<!-- gdpm:i18n canonical=AGENTS.md sha256=36bc87d9fef0056a -->

> [English](../../AGENTS.md) · **简体中文**

## 架构地图

- `core_cpp/`：C++20 核心（`libgdpm_core`、C ABI `include/gdpm_c_api.h`，零 vendored 第三方依赖，仅链接系统 `zlib`、`libcurl` 与 `dl`）、原生 CLI（`targets/cli_native/`）、GDExtension、`libgodot` 宿主与 WASM 桥接。
  - `src/agent_support.hpp`：23 个标准 `ERR_*` 错误码、默认修复建议、密钥脱敏、点号路径 `--fields` 投影与非交互检测的单一事实源。
  - `src/engine.cpp`（及模块化 `engine_util.cpp`、`schema_codegen.cpp`、`cmd_{manifest,store,workspace,install,exec}.cpp`）：命令引擎、确定性锁文件、CAS 安装与回收、重载信号、TS/PYI 存根生成以及内建 MCP stdio Server。
- `addons/gdpm/`：纯 GDScript 兜底插件与编辑器 UI 桥接。
- `bindings/`：基于 C ABI 或 CLI 的五语言 SDK（`python/`、`nodejs/`、`csharp/`、`rust/`、`go/`）。
- `web/`：静态门户资源（`web/site/`）与浏览器 WASM/OPFS 演练场（`web/playground/`）。
- `docker/`：非 root 多阶段 OCI 定义（`slim.Dockerfile`、`godot-ci.Dockerfile`）。
- `schemas/v1/`：7 份 Draft 2020-12 JSON Schema（全部启用 `additionalProperties: false`），通过 `scripts/sync_embedded_schemas.py` 原文同步至 `core_cpp/src/embedded_schemas.hpp`。
- `skills/gdpm/`：渐进式 Agent Skill（`SKILL.md` 与 `references/`）。
- `.agents/`、`.claude/`、`.mcp.json`、`.codex/`、`.gemini/`、`GEMINI.md`、`.omp/`、`.pi/`、`.dsh/`、`.devcontainer/`：8 套多 Agent Harness 配置（7/8 通过 `scripts/gdpm_mcp_launcher.py` 默认配置 `--read-only` MCP，`.devcontainer` 不含 MCP），共享 `scripts/agent_guard_hook.py`、`scripts/doctor_agents.py` 与 `scripts/check_agent_environment.py`。
- `docs/`：文档中心（`docs/README.md` 与 `docs/zh-CN/README.md`）、12 份核心规范（英文规范源及 1:1 `docs/zh-CN/` 镜像）、5 份 ADR（`docs/adr/`）与自动生成的双语 SSOT 参考矩阵（`docs/reference-matrix.md` 与 `docs/zh-CN/reference-matrix.md`）。
- `llms.txt`（及 `llms-zh.txt`）：由 `scripts/generate_docs.py` 生成的根目录双语 LLM 友好文档索引。
- `.markdownlint-cli2.jsonc`：针对全部文档文件强制执行的声明式 Markdown lint 策略。
- `tests/`：端到端、安全、跨运行时、Agent、Git/GitHub、Markdown 文档、多 Agent 环境、GitHub Pages 与硬化测试套件（`T1–T93`）。
- `.githooks/`：纳入版本控制的 Git 钩子（`pre-commit`、`commit-msg`、`pre-push`），通过 `python3 scripts/install_git_hooks.py` 安装。
- `.github/`：治理模板、`CODEOWNERS`、Dependabot、标签规则、声明式 `repo-settings.json` 以及 SHA 固定的 Node-24 工作流（`ci.yml`、`pages.yml`、`pr-governance.yml`、`security.yml`、`release.yml`）。
- `scripts/_audit_common.py`：共享隐私、密钥令牌、冲突标记与 WASM 魔数检查辅助模块。
- `scripts/sync_embedded_schemas.py`：`schemas/v1/*.schema.json` 到 `core_cpp/src/embedded_schemas.hpp` 的原文同步与漂移校验工具。
- `scripts/check_github_hygiene.py`：静态 Git/GitHub 供应链与卫生检查器（由 `verify_local.py` 与 CI 强制执行）。
- `scripts/generate_docs.py`：确定性双语 SSOT 文档生成器（`--write` / `--check`），负责生成 `docs/reference-matrix.md`、`docs/zh-CN/reference-matrix.md`、`docs/README.md`、`docs/zh-CN/README.md`、`llms.txt` 与 `llms-zh.txt`。
- `scripts/sync_i18n_docs.py`：双语文档 SSOT 与防双写脑裂门禁（`--check`、`--staged`、`--stamp`、`--status`），校验全部 30 对英文/`zh-CN` 文档的源哈希与结构一致性。
- `scripts/check_docs_engineering.py`：零依赖 Markdown、链接/锚点、Mermaid、实时 JSON Schema 示例与文档到代码漂移审计工具。
- `scripts/check_agent_environment.py`：零依赖多 Agent Harness 配置、MCP 一致性、钩子路径与隐私审计工具。
- `scripts/build_pages_site.py` 与 `scripts/pages/`：确定性 GitHub Pages 文档门户构建器与完整性校验器（`--verify`）。
- `scripts/verify_local.py`：统一的静态审计、Release 构建与 ASan+UBSan 验证门禁（支持 `--static-only`、`--skip-asan`）。

## 不可协商的不变式

- **`schemas/v1/` 中保留 7 份 JSON Schema**。
- **`core_cpp/include/gdpm_c_api.h` 中保留 7 个 C ABI 导出函数**。
- **23 个标准 `ERR_*` 错误码**在 `core_cpp/src/agent_support.hpp`、`core_cpp/` 错误输出与 `skills/gdpm/references/error-remediation.md` 之间保持一致。
- **10 个 MCP 工具**（`--read-only` 下暴露 5 个）、**5 个 MCP 资源**、**4 个 MCP 提示词**。
- **`core_cpp/` 零额外第三方运行时依赖**（仅链接系统 `zlib`、`libcurl` 与 `dl`），并严格启用 `-Wall -Wextra -Werror` 编译。
- **已跟踪文件中禁止包含密钥或个人本机路径**（改用环境变量或被忽略的 `.gdpmrc`）。
- **性能预算**由 `T20` 强制门禁校验：BM-01 热安装 `<= 50 ms`，BM-02 CAS 目录树克隆 `<= 80 ms`。
- **SHA 固定的 Node-24 GitHub Actions**：`.github/workflows/*.yml` 中的每条 `uses:` 必须固定为经验证的 40 位提交 SHA 并附版本注释、最小化 `permissions:`、显式 `timeout-minutes:`，且禁止 `pull_request_target` 或在 `run:` 中插入不可信 `${{ ... }}`。
- **Markdown 文档工程 SSOT**：所有文档必须通过 `python3 scripts/check_docs_engineering.py`（链接、锚点、Mermaid、7/7 Schema 校验 JSON 示例、零陈旧/孤立/SSOT 漂移）与 `python3 scripts/generate_docs.py --check`。
- **双语文档 SSOT**：英文规范文档与 `README.zh-CN.md`、`llms-zh.txt` 及 `docs/zh-CN/**` 保持 1:1 映射（共 30 对，涵盖核心规范、5 份 ADR、Agent Skill 与 6 份根目录治理文档）。更新任意英文规范源后须运行 `python3 scripts/sync_i18n_docs.py --stamp <path>`；`python3 scripts/sync_i18n_docs.py --check` 与 pre-commit 暂存区检查会阻断陈旧哈希和结构漂移。
- **多 Agent 环境一致性**：全部 8 套 Harness 配置（`.agents/`、`.claude/`、`.codex/`、`.gemini/`、`.omp/`、`.pi/`、`.dsh/`、`.devcontainer/`）必须通过 `python3 scripts/check_agent_environment.py`，且不得泄漏个人路径或密钥；其中 7/8 默认通过 `scripts/gdpm_mcp_launcher.py` 配置 `--read-only` MCP（`.devcontainer` 不含 MCP）。

## 验证命令

创建或更新任意 Pull Request 前运行：

```bash
python3 scripts/verify_local.py
```

该命令依次执行静态一致性、Git/GitHub 卫生与隐私检查、Markdown 文档工程与 SSOT 同步、双语文档一致性、多 Agent 环境审计、GitHub Pages 构建验证、Release 构建与 `T1–T93`，以及 ASan+UBSan 构建与 `T1–T93`。

## 变更检查清单

1. 所有仅限 POSIX 的调用均须用 `#if !defined(_WIN32)` 保护。
2. 所有错误失败路径均须经过 `CommandResult::fail()`，以自动执行密钥脱敏与默认 `remediation` 填充。
3. 修改 `cli-envelope.schema.json` 或 `mcp-plan.schema.json` 时保持 `additionalProperties: false`。
4. 当 CLI 标志、MCP 接口或 `ERR_*` 错误码变更时，同步更新 `skills/gdpm/references/` 中的对应文档（及对应 `docs/zh-CN/` 镜像，然后运行 `python3 scripts/sync_i18n_docs.py --stamp <canonical-path>`）。
5. 切勿禁用安全门禁（`zip_guard.hpp`、`is_link()` 守卫、`plan_hash` 一次性 TOCTOU 校验、密钥脱敏）。
