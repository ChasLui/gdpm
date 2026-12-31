# gdpm 错误修复手册（23 个标准 `ERR_*` 错误码）

<!-- gdpm:i18n canonical=skills/gdpm/references/error-remediation.md sha256=27d1c72fbd95b30c -->

> [English](../../../../../skills/gdpm/references/error-remediation.md) · **简体中文** · 返回 [Agent Skill](../SKILL.md)

| 错误码 | 退出码 | `safe_auto` | 动作与推荐命令 |
| :--- | :---: | :---: | :--- |
| `ERR_INVALID_ARGS` | `2` | `false` | `fix_cli_args` — 检查命令标志、位置参数与整数边界（`gdpm --help`）。 |
| `ERR_MANIFEST_INVALID` | `2` | `false` | `validate_manifest` — 修复 `godot.json` 或 `godot-lock.json` 中报告的 RFC 6901 违规项（`gdpm validate --json`）。 |
| `ERR_LOCKFILE_UNSUPPORTED` | `2` | `false` | `upgrade_gdpm` — 升级 `gdpm` 以支持 `godot-lock.json` 中的 `lockfile_version`。 |
| `ERR_SEMVER_CONFLICT` | `3` | `false` | `add_override` — 在根 `godot.json` 的 `overrides` 中固定冲突包版本（`gdpm override <pkg> <version>`）。 |
| `ERR_SOURCE_CONFLICT` | `3` | `false` | `align_package_source` — 确保该包的所有引用指向同一注册表、仓库或本地路径（`gdpm list --json`）。 |
| `ERR_GODOT_VERSION_INCOMPATIBLE` | `3` | `false` | `adjust_godot_version` — 选择匹配宿主 Godot 版本的包版本，或升级宿主 Godot（`gdpm outdated --json`）。 |
| `ERR_ENGINE_FLAVOR_MISMATCH` | `3` | `false` | `switch_engine_flavor` — 在标准版 Godot 与 `Godot_mono`（.NET）之间切换，或更新 `godot.json` 中的 `engine_flavor`。 |
| `ERR_REGISTRY_NOT_FOUND` | `4` | `false` | `verify_registry_url` — 确认 `godot.json` 中的包名与注册表 URL（`gdpm search <query> --json`）。 |
| `ERR_AUTH_REQUIRED` | `4` | `false` | `configure_credentials` — 导出 `GITHUB_TOKEN` 或在被忽略的 `.gdpmrc` 中配置凭据（切勿将令牌提交至 `godot.json`）。 |
| `ERR_RATE_LIMITED` | `4` | `false` | `wait_or_authenticate` — 等待限流重置、配置 `GITHUB_TOKEN` 或改用静态 JSON 注册表索引。 |
| `ERR_UPSTREAM_5XX` | `4` | `true` | `retry_with_backoff` — 短暂等待后重试，或使用 `--offline` 从已缓存的 CAS 安装（`gdpm ci-install --offline`）。 |
| `ERR_NETWORK_TIMEOUT` | `4` | `false` | `check_network_or_offline` — 检查网络连通性与 `.gdpmrc` 镜像源，或在 CAS 已就绪时改用 `--offline` 重试（`gdpm ci-install --offline`）。 |
| `ERR_SCHEMA_INVALID` | `4` | `false` | `fix_registry_payload` — 验证上游注册表索引或包元数据返回符合 `schemas/v1` 的合法 JSON。 |
| `ERR_UNSUPPORTED_OPERATION` | `4` | `false` | `use_supported_source` — 改用静态 JSON 注册表索引或 `source='github'`，避免调用实验性端点。 |
| `ERR_HASH_MISMATCH` | `5` | `false` | `verify_integrity` — 切勿绕过哈希校验；排查上游归档完整性并巡检 CAS 存储（`gdpm store verify --json`）。 |
| `ERR_ZIP_SECURITY_VIOLATION` | `5` | `false` | `reject_archive` — 因路径穿越、软链接、大小写冲突、CRC 不匹配或体积超限拒绝该归档。 |
| `ERR_USER_REJECTED` | `5` | `false` | `confirm_explicitly` — 先审查风险；仅在可信 CI 中对远程 `gdx` 传 `--yes`，或确需丢弃本地修改时传 `--force`。 |
| `ERR_STORE_PERMISSION_UNSAFE` | `5` | `false` | `restrict_store_permissions` — 移除 CAS 存储目录的全局可写权限（`chmod 700`）。 |
| `ERR_FS_IO_FAILED` | `6` | `false` | `check_filesystem_state` — 检查磁盘空间、文件权限与锁文件归属后重试（`gdpm store status --json`）。 |
| `ERR_LOCAL_DEP_MISSING` | `6` | `false` | `restore_local_path` — 验证本地依赖相对路径在声明它的 `godot.json` 所在目录中真实存在。 |
| `ERR_SELF_UPDATE_IN_EDITOR` | `6` | `false` | `update_outside_editor` — 关闭 Godot 编辑器后再修改或移除 `gdpm` 插件自身。 |
| `ERR_LOCKFILE_DRIFT` | `7` | `false` | `refresh_plan_or_lock` — 在本地运行 `gdpm install` 更新 `godot-lock.json`，或在调用 `gdpm_apply` 前重新运行 `gdpm_plan`（`gdpm install`）。 |
| `ERR_CANCELLED` | `130` | `false` | `retry_if_needed` — 操作在完成前已取消；准备就绪后可安全重试。 |
