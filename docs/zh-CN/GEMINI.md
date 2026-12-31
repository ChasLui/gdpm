# GEMINI.md — gdpm 工作区指令

<!-- gdpm:i18n canonical=GEMINI.md sha256=85eaf6ab1f8ebbd9 -->

> [English](../../GEMINI.md) · **简体中文**

完整的架构地图与变更检查清单请参阅 [AGENTS.md](./AGENTS.md)。

## 不可协商的不变式

- **`schemas/v1/` 中保留 7 份 JSON Schema**（原文内嵌于 `core_cpp/src/embedded_schemas.hpp`）。
- **`core_cpp/include/gdpm_c_api.h` 中保留 7 个 C ABI 导出函数**。
- **23 个标准 `ERR_*` 错误码**在 `core_cpp/src/agent_support.hpp`、C++ 核心错误输出、`addons/gdpm/core/gdpm_result.gd` 与 `skills/gdpm/references/error-remediation.md` 之间保持一致。
- **10 个 MCP 工具**（`--read-only` 下暴露 5 个）、**5 个 MCP 资源**、**4 个 MCP 提示词**。
- **`core_cpp/` 零额外第三方运行时依赖**（仅链接系统 `zlib`、`libcurl` 与 `dl`），严格启用 `-Wall -Wextra -Werror` 编译。
- **Markdown 文档 SSOT**：执行 `python3 scripts/check_docs_engineering.py` 与 `python3 scripts/generate_docs.py --check`。
- **双语文档 SSOT**：30 对英文/`zh-CN` 文档（含 5 份 ADR）由 `python3 scripts/sync_i18n_docs.py --check` 校验；更新英文规范源后须运行 `python3 scripts/sync_i18n_docs.py --stamp <path>`。
- **多 Agent 环境**：执行 `python3 scripts/check_agent_environment.py` 与 `python3 scripts/doctor_agents.py --portable --json`。
- **SHA 固定的 Node-24 GitHub Actions**：配置最小 `permissions:`、显式 `timeout-minutes:`，禁止包含密钥或个人路径。

## 验证命令

```bash
python3 scripts/verify_local.py
```
