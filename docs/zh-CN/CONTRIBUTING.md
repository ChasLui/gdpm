# 参与贡献 gdpm

<!-- gdpm:i18n canonical=CONTRIBUTING.md sha256=bb66a8668a0751e7 -->

> [English](../../CONTRIBUTING.md) · **简体中文**

感谢为 `gdpm` 做出贡献！在修改代码前，请先阅读 [AGENTS.md](./AGENTS.md) 了解不可协商的架构不变式。

## 本地开发初始化

配置纳入版本控制的 Git 钩子、提交消息模板、histogram diff、`zdiff3` 冲突标记与 `rerere`：

```bash
python3 scripts/install_git_hooks.py
python3 scripts/install_git_hooks.py --check
```

## 分支与提交规范

- 禁止直接向 `main` 推送；请始终创建功能分支（`feat/...`、`fix/...`、`ci/...`、`docs/...`）并发起 Pull Request。
- 遵循 [Conventional Commits](https://www.conventionalcommits.org/)：
  - `<type>(<optional-scope>)<!>: <description>`
  - 允许的类型：`feat`、`fix`、`docs`、`style`、`refactor`、`perf`、`test`、`build`、`ci`、`chore`、`revert`
  - 推荐作用域：`core`、`cli`、`gdx`、`mcp`、`gdscript`、`bindings`、`schemas`、`docker`、`ci`、`github`、`docs`、`tests`、`release`
- 本地 `.githooks/commit-msg` 与 CI（`pr-governance.yml`）均会强制校验 Conventional Commits 格式。

## 验证

迭代期间运行快速静态门禁：

```bash
python3 scripts/verify_local.py --static-only
```

创建或更新任意 Pull Request 前运行全量验证门禁（静态审计 + Release `T1–T93` + ASan/UBSan `T1–T93`）：

```bash
python3 scripts/verify_local.py
```

### 仓库不变式

- 在 `schemas/v1/` 中维护 **7 份 JSON Schema**（与 `core_cpp/src/embedded_schemas.hpp` 原文同步）。
- 在 `core_cpp/include/gdpm_c_api.h` 中维护 **7 个 C ABI 导出函数**。
- 维护 **23 个标准 `ERR_*` 错误码**，并在 `core_cpp/src/agent_support.hpp`、C++ 核心输出、`skills/gdpm/references/error-remediation.md` 与 `addons/gdpm/core/gdpm_result.gd` 之间保持一致。
- 维护 **10 个 MCP 工具**（5 个只读）、**5 个 MCP 资源**与 **4 个 MCP 提示词**。
- `core_cpp/` 零额外第三方运行时依赖（仅链接系统 `zlib`、`libcurl` 与 `dl`），严格使用 `-Wall -Wextra -Werror` 编译。
- 所有 GitHub Actions 引用均须固定为经验证的 40 位提交 SHA，且运行在 Node 24 上。
- 禁止提交密钥、凭据或个人本机路径。

## Pull Request 要求

- 完整填写 `.github/PULL_REQUEST_TEMPLATE.md`。
- 尽量保持 PR 聚焦且体量精简。
- 当 CLI 标志、MCP 工具或 Schema 变更时，同步更新 `docs/` 或 `skills/gdpm/references/` 中的对应文档，并重新运行 `python3 scripts/generate_docs.py --write` 与 `python3 scripts/check_docs_engineering.py`。
- 确保全部多 Agent Harness 配置（`.agents/`、`.claude/`、`.codex/`、`.gemini/`、`.omp/`、`.pi/`、`.dsh/`、`.devcontainer/`）通过 `python3 scripts/check_agent_environment.py`。
- 确保所有必需 CI 检查（`static-audit`、`build-and-test`、`docker-build`、`conventional-title` 与安全扫描）全部通过。
