---
name: gdpm
description: 通过 MCP、Agent-First CLI 或 Code Mode SDK 安全管理 Godot 4.7.2 依赖、锁文件、CAS 存储与临时 gdx 工具。
---

# gdpm Agent 工作流

<!-- gdpm:i18n canonical=skills/gdpm/SKILL.md sha256=0488151e12294d28 -->

> [English](../../../../skills/gdpm/SKILL.md) · **简体中文**

在执行操作前选择权限最小的安全接口：

```text
Task shape
├── IDE / MCP host available       -> Use gdpm MCP tools & gdpm:// resources
├── Single shell command           -> Use gdpm CLI with --json (+ --fields / --limit / --cursor)
└── Batch audit / filtered upgrade -> Use Code Mode SDK (Python GdpmClient / Node.js GdpmClient)
```

## 标准执行循环

1. **先检查**：调用 `gdpm_inspect`（或 `gdpm list --json --fields name,manifest_hash,lockfile_synced,ejected_packages,editor_running`）。优先读取 `gdpm://project/lockfile-summary`，不要直接读取原始 `godot-lock.json`。
2. **检索包**：`gdpm init` 默认配置社区静态索引（`https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json`）；可通过 `GDPM_DEFAULT_REGISTRY` 覆盖，或传 `--no-default-registry` 跳过。使用 `gdpm_search`（或 `gdpm search --tag <t> --source <asset_store|assetlib> --compatible`）查看标签与兼容性；运行 `gdpm add <pkg>` 时省略 `@version` 可自动解析最高兼容版本。
3. **写前先规划**：调用 `gdpm_plan` 并指定 `mode`（`install` | `update` | `remove`），或对 `install`、`add`、`remove`、`eject`、`export-prepare`、`store prune` 传入 `--dry-run --json`。
4. **审查风险摘要**：检查 `risk_summary.tool_scripts`、`risk_summary.editor_plugins`、`risk_summary.gdextensions`、`risk_summary.executable_paths` 与 `risk_summary.requires_editor`。
5. **原子应用**：在 MCP 中向 `gdpm_apply` 传入精确的一次性 `plan_hash`。在 Code Mode 中使用 `plan_and_apply()` / `planAndApply()` 并显式指定允许的风险项。
6. **遵循结构化修复建议**：每个失败信封均包含 `error.remediation[]`（`action`、`description`、可选 `command`、`safe_auto`）。仅允许自动执行 `safe_auto: true` 的步骤。

## 不可协商的安全规则

1. **严禁自动启用不可信插件**：对第三方包保持 `auto_enable: false`，启用前展示风险文件清单。
2. **严禁绕过完整性或安全门禁**：不要忽略 `ERR_HASH_MISMATCH`、`ERR_ZIP_SECURITY_VIOLATION` 或 `ERR_STORE_PERMISSION_UNSAFE`。
3. **尊重 `is_link()` 与 `ejected.json`**：切勿使用 `rm -rf` 直接删除 `res://addons/<pkg>`；始终通过 `gdpm remove` 或 `gdpm eject` 操作。
4. **严禁提交凭据**：令牌须保存在环境变量（`GITHUB_TOKEN`）或被忽略的 `.gdpmrc` 中，禁止写入 `godot.json` 或 `godot-lock.json`。
5. **遵守 Godot 4.7.2 约束**：
   - 将无头 CI 拆分为两步：先执行 `gdpm ci-install`，再执行 `godot --headless --import`（不要组合 `--headless --editor --script`）。
   - 切勿在 Godot 编辑器内部修改或移除 `gdpm` 自身（`ERR_SELF_UPDATE_IN_EDITOR`）。
   - 将 `gdx` 自身标志置于 `<tool>` 之前，将工具参数置于 `--` 之后。
6. **非交互安全模式**：在 CI 或自动化 shell 中设置 `CI=true` 或 `GDPM_NON_INTERACTIVE=1`。未经 `--yes` 显式批准时，未缓存的远程 `gdx` 调用会以退出码 `5` 失败关闭。

## 渐进式参考索引

仅按当前步骤需要读取对应参考文档：

- [CLI JSON 信封、分页与 MCP 接口](./references/cli-json-schema.md)
- [全部 23 个 `ERR_*` 错误码与修复手册](./references/error-remediation.md)
- [Python 与 Node.js Code Mode 示例](./references/codemode-recipes.md)

保持双语文档同步：修改任意英文规范源及其 `docs/zh-CN/**` 镜像后，运行 `python3 scripts/sync_i18n_docs.py --stamp <path>` 并通过 `python3 scripts/sync_i18n_docs.py --check` 校验。
