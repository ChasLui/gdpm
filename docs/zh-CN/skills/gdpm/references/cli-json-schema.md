# gdpm CLI `--json` 信封、分页与 MCP 参考

<!-- gdpm:i18n canonical=skills/gdpm/references/cli-json-schema.md sha256=05a700870b77dd79 -->

> [English](../../../../../skills/gdpm/references/cli-json-schema.md) · **简体中文** · 返回 [Agent Skill](../SKILL.md)

所有 `gdpm ... --json` 命令都会向 `stdout` 输出单个 JSON 对象：

<!-- gdpm:schema=cli-envelope -->

```json
{
  "schema_version": 1,
  "command": "inspect",
  "gdpm_version": "0.1.0",
  "ok": true,
  "exit_code": 0,
  "duration_ms": 2,
  "data": {},
  "warnings": [],
  "error": null
}
```

所有 `warnings`、`error.message` 与 `error.context` 字符串均经过内建密钥脱敏门禁（覆盖 `Authorization`、`Cookie`、`Set-Cookie`、URL userinfo、敏感查询参数与常见令牌前缀）。

## Agent-First CLI 标志

- `--dry-run --json`：预览 `install`、`add`、`remove`、`eject`、`export-prepare`、`pack` 与 `store prune`，不修改磁盘。
- `--fields <csv>`：从 `data` 中投影顶层或嵌套点号路径字段（例如 `plan_hash,risk_summary.tool_scripts`）。CLI、GDScript 兜底与 C ABI 绑定行为一致。
- `--limit <n>`：限制 `list`/`inspect`、`search` 与 `outdated` 的返回条数（默认 `50`）。
- `--cursor <n>`：`list`/`inspect`、`search` 与 `outdated` 的分页偏移游标。分页响应包含 `total_count`、`truncated` 与 `next_cursor`（`integer | null`）。
- `--template <game|addon|tool>`、`--no-default-registry` 与 `--write-git-config`：在 `init` 时生成项目清单（默认将 `registries.default` 设为 `https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json`）以及推荐的 `.gitignore`/`.gitattributes` 规则。
- `--tag <tag>`、`--source <asset_store|assetlib|native>`、`--compatible`、`--host-godot-version <ver>` 与 `--host-engine-flavor <standard|mono>`：过滤 `search` 结果并覆盖目标引擎兼容性检查。缺少 `godot.json` 时，独立运行 `gdpm search` 会回退到默认社区注册表。
- `--exact`：运行 `add` 时移除前导 `^`/`~` 范围前缀（省略 `@version` 时自动从注册表解析最高兼容版本；`asset_store:<pkg>` 可桥接 `store_url`）。
- `--quarantine` 与 `--repair`：在 `store verify` 期间隔离或重新下载损坏的 CAS 对象。
- `--check-only` 与 `--platform <macos|windows|linux>`：在 `export-prepare` 期间过滤 `.gdextension` 审查。
- `--package <spec>`：在 `gdx`/`dlx` 中从指定包解析 `bin` 入口（支持 `inline` 与 `sharded` 注册表）。
- 多文件 `validate`：可一次传入多个文件（`gdpm validate godot.json godot-lock.json --json`），或通过 `--schema <target>` 指定 7 份 Draft 2020-12 Schema 中的任意一份。
- 选择性 `update`：传入包 ID（`gdpm update pkg_one`）仅刷新目标包并保持其余包锁定。
- 非交互检测：设置 `CI=true` 或 `GDPM_NON_INTERACTIVE=1`（或通过管道重定向 `stdin`）会禁用交互提示；需要批准时以退出码 `5` 失败关闭。

## 退出码

`0` 成功 | `1` 运行时错误 | `2` 参数或清单无效 | `3` SemVer 或引擎形态冲突 | `4` 注册表或网络错误 | `5` 安全或完整性错误 | `6` 文件系统或链接错误 | `7` 锁文件漂移 | `130` 已取消

## 内建 MCP Server（`gdpm mcp`）

通过 `gdpm mcp --project <dir>` 启动（审查沙箱可加 `--read-only`）。支持 `initialize`（含 `instructions`）、`ping`、`tools/list`、`tools/call`、`resources/list`、`resources/read`、`prompts/list` 与 `prompts/get`。

### 工具（共 10 个，`--read-only` 下暴露 5 个）

| 工具 | `readOnlyHint` | `destructiveHint` | `idempotentHint` | `openWorldHint` | 关键输入 |
| --- | :---: | :---: | :---: | :---: | --- |
| `gdpm_inspect` | `true` | `false` | `true` | `false` | `limit`, `cursor`, `fields` |
| `gdpm_search` | `true` | `false` | `true` | `true` | `query`, `tag`, `bridge_source`, `compatible_only`, `limit`, `cursor`, `registry` |
| `gdpm_outdated` | `true` | `false` | `true` | `true` | `limit`, `cursor`, `offline` |
| `gdpm_plan` | `true` | `false` | `true` | `true` | `mode` (`install`/`update`/`remove`), `pkg`, `production`, `offline`, `store_dir` |
| `gdpm_store_status` | `true` | `false` | `true` | `false` | `store_dir` |
| `gdpm_apply` | `false` | `false` | `true` | `true` | `plan_hash`（必填，一次性 TOCTOU 校验） |
| `gdpm_eject` | `false` | `false` | `true` | `false` | `pkg`（必填）, `dry_run` |
| `gdpm_export_prepare` | `false` | `false` | `true` | `false` | `dereference`, `restore`, `force`, `dry_run` |
| `gdpm_store_prune` | `false` | `true` | `false` | `false` | `dry_run`（默认 `true`）, `max_age_days`, `force`, `store_dir` |
| `gdpm_gdx_run` | `false` | `true` | `false` | `true` | `tool`（必填）, `yes`, `no_cache`, `godot_bin` |

### 资源（5 个 URI）

- `gdpm://project/manifest`：经密钥脱敏的 `godot.json`。
- `gdpm://project/lockfile-summary`：精简的包版本、来源与依赖边，不包含冗长的 `files` 映射。
- `gdpm://project/health`：实时 `inspect` 信封，含 `lockfile_synced`、`ejected_packages` 与 `editor_running`。
- `gdpm://store/status`：CAS 对象数量、总字节数与已注册项目列表。
- `gdpm://errors/catalog`：全部 23 个标准 `ERR_*` 错误码的结构化数组，含 `exit_code`、`action`、`description`、可选 `command` 与 `safe_auto`。

### 提示词（4 个内建工作流）

- `gdpm_safe_upgrade`：两阶段过期检查、风险审查与 `plan_hash` 应用。
- `gdpm_security_audit`：健康状态、CAS 权限、`@tool`/`EditorPlugin`/`.gdextension`/`executable_paths` 与软链接审查。
- `gdpm_resolve_conflict`：诊断目标包 `package` 的 `ERR_SEMVER_CONFLICT` 冲突链路并提出最小覆盖方案。
- `gdpm_ci_setup`：确认锁文件同步并配置两步无头 CI。
