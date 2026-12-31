# CLI 规范、CI/CD 流水线与编辑器 UX 设计

<!-- gdpm:i18n canonical=docs/cli-and-ci.md sha256=056f27c93211c6d4 -->

> 本文档属于 **`gdpm` & `gdx`（Godot 4.7.2 包管理方案）** 架构设计文档集。返回总览：[README.md](../../README.zh-CN.md) · [文档中心](./README.md)。 · [English](../cli-and-ci.md)
> 相关文档：[总体架构](./architecture.md) · [清单与依赖解析](./manifests-and-resolution.md) · [JSON Schema 规范](./json-schema.md) · [CAS 存储与链接引擎](./storage-and-linking.md) · [多注册表适配器](./registries.md) · [临时工具运行器 `gdx`](./gdx-runner.md) · [核心模块接口契约](./module-contracts.md) · [AI Agent 规范](./agent-integration.md) · [安全边界与实施路线](./security-and-roadmap.md)
>
> **规范约定说明**：文中标注 **`[基线规范]`** 的内容直接来自核心技术方案；标注 **`[已确认 / RFC-XX]`** 的内容为经评审定稿的工程规范，具体决策汇总见 [安全边界与实施路线 §4](./security-and-roadmap.md#4-rfc-设计决策登记表已评审定稿)。

---

## 1. 全新项目引导安装（Bootstrapping） `[已确认 / RFC-05 & RFC-07]`

在一核十一端多入口架构下，团队可按自身环境选择最合适的引导与 CLI 接入路径，彻底解决“先有鸡还是先有蛋”的初始化难题：

| 引导方式 | 适用场景 | 优点 | 权衡与约束 |
| --- | --- | --- | --- |
| **方式 0：无运行时原生 C++ 二进制（推荐首选）** | 极速本地终端、无 Godot 预装的 CI Step 1、Monorepo | 单文件 `gdpm` / `gdx` 零依赖即用，**无需先装 Godot** 即可毫秒级执行 `gdpm init` / `gdpm ci-install`；配置 `GDPM_LIBGODOT_PATH` 后还可进程内调用 `libgodot` | 需下载对应平台单文件二进制（支持 SHA-256 校验与签名验证） |
| **方式 A：一次性引导脚本 / Release ZIP（纯插件模式）** | 个人开发者、开源项目、联网开发机 | 操作轻量，无需把内核源码提交至业务仓库（自动优先加载 `gdpm.gdextension`，缺失时回退纯 GDScript） | 新成员首次拉库或无缓存 CI 需先执行一次引导拉取 |
| **方式 B：将 `addons/gdpm/` 作为受控 Vendored 内核提交至 Git** | 企业离线构建、强确定性 CI | `git clone` 后立即可用，零外部下载引导 | 业务仓库承载轻量内核，升级时通过一次提交同步全员 |
| **方式 C：多语言包管理器接入（Rust / Node.js / Python / Golang / C#）** | 已有 Cargo / npm / pip / Go / NuGet 工具链的团队与 DCC 管线 | 直接 `cargo install gdpm-cli`、`npx @gdpm/core`、`pip install gdpm`、`go get <org>/gdpm-go` 或引入 `Gdpm.Bindings` NuGet，底层共享同一 C ABI 内核 | 依赖团队既有的对应语言生态 |
| **方式 D：Docker / OCI 容器镜像** | 云原生 CI（GitHub/GitLab/K8s）、零宿主污染构建机 | 直接 `docker run ghcr.io/<org>/gdpm:slim ci-install` 或使用 `gdpm:godot-4.7.2` 复合 CI 镜像 | 需挂载同卷 CAS 缓存以获零拷贝性能 |

### 1.1 推荐初始化流程

1. **方式 0（无运行时原生 C++ 二进制）**：直接运行 `gdpm init` 与 `gdpm ci-install`，全程无需预先安装 Godot 即可完成依赖求解与 CAS 零拷贝物化；随后在 Step 2 调用 `godot --headless --import`（或启用 `libgodot` 进程内预导入）。
2. **方式 A / B（纯 Godot 插件 / Vendored 模式）**：将 `addons/gdpm/` 放入项目根目录后执行 `godot --headless --script res://addons/gdpm/cli.gd -- init`；若采用方式 B，在 `.gitignore` 中取消 `!addons/gdpm/` 注释以提交内核。
3. **方式 C / D（多语言 SDK / Docker 容器）**：在 Rust / Node.js / Python / Golang / `Godot_mono` C# 工程中直接调用对应语言绑定，或在 CI 流水线中拉取官方 OCI 镜像，所有产物与原生 C++ / GDScript 内核 100% 字节级兼容。

### 1.2 多入口调用方式对比

| 对比项 | 无运行时 C++ 二进制（推荐） | Godot 无头调用（GDExtension / 纯 GDScript） | 多语言 SDK（Rust / Node.js / Python / Go / C#） | Docker / OCI 容器 | WASM（Web / WASI） |
| --- | --- | --- | --- | --- | --- |
| 安装命令 | `gdpm ci-install` | `godot --headless --script res://addons/gdpm/cli.gd -- ci-install` | `gdpm.ci_install()` / `gdpm.CiInstall(ctx)` | `docker run ... gdpm:slim ci-install` | Web Worker / `wasmtime gdpm.wasm` |
| `gdx` 调用 | `gdx --yes scene-migrator@1.3.0 --dry-run` | `godot --headless --script res://addons/gdpm/cli.gd -- dlx scene-migrator@1.3.0 --yes -- --dry-run` | 通过 C ABI 调起外部 Godot 或 `libgodot` | `gdpm:godot-4.7.2` 镜像内置无头 Godot 执行 | 仅支持纯数据求解与校验（无桌面进程） |
| 外部运行时依赖 | **零依赖**（单文件二进制） | 仅需 Godot 4.7.2 | 对应语言运行时 + C ABI（Go 支持零 CGO `wazero`） | 仅需容器运行时（Docker / containerd） | 浏览器 / WASI 运行时 |
| 推荐使用环境 | **CI Step 1 与日常极速终端（首选）** | 无原生二进制平台或纯脚本审计 | DCC 管线、DevOps/K8s（Go）、Web/Rust/C# 工程 | 标准化云原生 CI/CD 与隔离 MCP 服务 | Godot Web 编辑器与沙箱云端 CI |

---

## 2. 完整 CLI 命令参考（CLI Reference）

### 2.1 参数边界与 `--` 透传规则（规避 GH-#114461） `[基线规范]`

Godot 引擎自身会解析并消耗诸如 `--headless`、`--fullscreen`、`--path`、`--verbose` 等保留标志（参见 GitHub Issue #114461），`OS.get_cmdline_args()` 无法保证工具参数完整透传。因此 `gdpm` 强制执行严格的参数分隔契约：

1. **引擎与 `cli.gd` 的第一道边界**：调用 `cli.gd` 时，所有 `gdpm` 子命令与选项必须放在第一个 `--` 之后：

   ```bash
   godot --headless --path <project_dir> --script res://addons/gdpm/cli.gd -- <command> [gdpm_flags] [args]
   ```

2. **统一读取 API**：`cli.gd` 只调用 `OS.get_cmdline_user_args()` 解析参数，绝不直接解析 `OS.get_cmdline_args()`。
3. **`gdx` / `exec` / `dlx` 的第二道边界**：
   - 在**原始无头调用**中，使用第二道 `--` 分隔 `gdpm` 标志与目标工具参数；
   - 在 **`gdx` 薄壳命令**中，位于 `<tool>[@ver]` 之前的标志归 `gdx` 自身（如 `--yes`、`--no-cache`），位于 `<tool>[@ver]` 之后的参数默认自动透传并在底层补 `--`（同时兼容显式 `--`）：

   ```bash
   # 薄壳形式（推荐：gdx 标志置于 <tool> 之前，后续参数自动透传）
   gdx --yes scene-migrator@1.3.0 --dry-run --verbose

   # 原始无头形式（第一个 -- 分隔 Godot 与 gdpm，第二个 -- 分隔 gdpm 与目标工具）
   godot --headless --script res://addons/gdpm/cli.gd -- exec scene-migrator@1.3.0 --yes -- --dry-run --verbose
   ```

   `gdpm` 内核在构造子进程命令行时，会将透传参数原封不动置于子进程的 `-- <tool_args>` 之后，由工具脚本通过 `OS.get_cmdline_user_args()` 读取。

### 2.2 全局选项 `[已确认 / RFC-02]`

所有 `gdpm` 子命令均支持以下全局标志（位于第一道 `--` 之后）：

| 选项 | 说明 |
| --- | --- |
| `--project <dir>` | 指定目标 Godot 项目根目录（默认使用当前工作目录 `res://`） |
| `--godot-bin <path>` | 显式指定无运行时 CLI/`gdx` 调起引擎时使用的 Godot 4.7.2 可执行文件路径（亦支持 `GDPM_GODOT_BIN` 环境变量） |
| `--host-godot-version <ver>` | 覆盖用于兼容性筛选与求解的宿主 Godot 版本（默认 `4.7.2`） |
| `--host-engine-flavor <standard\|mono>` | 覆盖用于兼容性筛选与求解的宿主引擎风味（默认 `standard`） |
| `--store-dir <path>` | 临时覆盖 `godot.json` 中的 `store_dir` 配置 |
| `--offline` | 禁止一切网络请求，仅从本地 CAS 与缓存物化 |
| `--json` | 命令结束时向 `stdout` 输出**单个结构化 JSON 结果对象**（进度日志与警告统一走 `stderr`），失败时附带 `remediation` 自修复建议，便于 CI、Agent 与 `jq` 稳定解析 |
| `--fields <csv>` | 配合 `--json` 按字段名裁剪返回载荷（防大列表撑爆 AI Agent 上下文） |
| `--limit <n>` | 配合 `list`/`outdated`/`search` 限制返回条目上限（默认 `50`，支持 `--cursor` 分页） |
| `--dry-run` | 预演模式：计算变更计划、风险文件清单与 `plan_hash` 但不修改磁盘（全部写命令均支持） |
| `--verbose` | 输出详细调试日志（含 HTTP 状态、CAS 命中率、链接原语选择） |
| `--quiet` | 仅输出错误信息与最终摘要 |
| `--no-color` | 禁用 ANSI 终端颜色（检测到 `NO_COLOR` 环境变量或非 TTY 时自动生效） |
| `-h`, `--help` | 打印命令帮助信息并退出 |
| `-V`, `--version` | 打印 `gdpm` 内核版本及当前 Godot 引擎版本（要求 4.7.2+） |

### 2.3 基线核心命令 `[基线规范]`

以下 10 组命令对应核心技术方案直接确立的能力边界：

| 命令与别名 | 核心职责 | 常用选项 |
| --- | --- | --- |
| `install`（别名 `i`） | 读取 `godot.json` 与 `godot-lock.json`，优先走 `.godot_pm/install-state.json` O(1) 热短路与 CAS 全命中零下载路径，执行扁平化 SemVer 解析、校验下载、并行入库并批量物化至 `res://addons/` | `--frozen-lockfile`、`--import-method <auto\|clone\|hardlink\|copy\|virtual_link>`、`--prefer-offline`、`--verify`、`--force` |
| `ci-install`（别名 `ci`） | **CI 专用严格确定性安装**：强制校验 `godot-lock.json` 存在且与 `godot.json` 同步（不回写锁文件），优先命中 CAS 零下载路径并校验归档/文件级 SHA-256，按 `is_link()` 守卫与 Staging+Swap 安全物化；支持 `--production` 跳过 `dev_dependencies` | `--production`、`--verify-store`、`--import-method <mode>`、`--prefer-offline`、`--json` |
| `store status` | 报告当前项目所在磁盘卷、匹配的 CAS 根路径、文件去重数量、磁盘占用及目录权限健康检查 | `--json` |
| `store prune` | 按项目引用可达性、活跃写入保护窗口与 TTL 回收 CAS 孤立文件，并默认协同清理过期的 `gdpm_dlx/` 临时工具缓存（兼容 Hardlink 与 APFS/Btrfs Reflink，详见 [CAS 存储与链接引擎](./storage-and-linking.md)） | `--dry-run`、`--max-age <days>`、`--force`、`--all-volumes` |
| `store verify` | 默认通过 `WorkerThreadPool` 多核并行调用原生 `FileAccess.get_sha256()` 校验 CAS 完整性并核验独占权限与只读位；支持 `--fast` 毫秒级元数据/权限巡检 | `--fast`、`--quarantine`（隔离损坏对象）、`--repair`（配合当前项目锁文件重新拉取修复）、`--json` |
| `eject <pkg>` | 解除指定第三方包对 CAS 的硬链接/软链绑定，在 `res://addons/<pkg>/` 物化为独立可写的项目本地副本并移除只读属性，便于本地魔改调试 | `--force`、`--keep-lock` |
| `export-prepare` | 跨平台导出前预检与解引用：扫描 `virtual_link`、`local` 软链/目录联接、`.gdextension` 软链（规避 macOS `.app` 导出缺陷 #109075）及跨平台大小写冲突（规避 #119526），按需解引用为实体/Reflink 文件 | `--check-only`、`--dereference`、`--restore`、`--platform <macos\|windows\|linux>` |
| `pack` | 面向插件发布者的打包检查器：验证 `godot.json` 与 `plugin.cfg` 一致性、检查 `.uid`/`.import` 伴生文件完整度（默认缺失时输出警告）、审计 `executable_paths` 与 ZIP 路径安全性，输出发布归档及归档/文件级 SHA-256 摘要清单 | `--out <dir>`、`--dry-run`、`--strict`（缺失 `.uid`/`.import` 时阻止打包） |
| `exec` / `dlx`（别名 `gdx`） | 类 `npx` 的零污染临时工具执行器：按“本地项目 -> 全局临时缓存 + CAS -> 远程按需拉取”三层解析，在隔离模式下运行 `"bin"` 入口，详见 [`gdx` 运行器设计](./gdx-runner.md) | `-y`/`--yes`（CI 跳过远程交互确认）、`--no-cache`、`--package <spec>`、`-- <tool_args>` |

### 2.4 标准生命周期命令 `[已确认 / RFC-02]`

对标 npm/pnpm 日常研发体验，在 Phase 1/2 落地以下标准依赖管理命令：

| 命令与别名 | 核心职责 | 典型用法与关键选项 |
| --- | --- | --- |
| `init` | 在当前 Godot 项目根目录生成标准 `godot.json`（默认写入社区静态索引 `registries.default`）、初始化 `.godot_pm/.gdignore`，并可选写出推荐的 `.gitignore`/`.gitattributes` | `gdpm init [--yes] [--template <game\|addon\|tool>] [--no-default-registry]` |
| `add <spec>` | 将新依赖写入 `godot.json`（支持 `owner/repo[@range]`、`registry:<name>[@range]`、`asset_store:<name>[@range]`、`local:<path>`、`assetlib:<id>`；省略 `@range` 时自动解析注册表最高兼容版本），重新求解并更新 `godot-lock.json` 与物化目录；默认保持 `auto_enable: false` | `gdpm add beehave`；选项：`--link`、`--subfolder <path>`、`--exact`、`--registry <name>` |
| `remove <pkg>`（别名 `rm`） | 从 `godot.json` 删除依赖声明，执行 `DirAccess.is_link()` 安全卸载，更新 `godot-lock.json`；若该插件此前已启用，则安全清理 `[editor_plugins]` 条目 | `gdpm remove dialogue_manager` |
| `update [pkg...]`（别名 `up`） | 在 `godot.json` 声明的 SemVer 约束范围内重新解析最新兼容版本，刷新 `godot-lock.json` 并重新物化（含冲突预检） | `gdpm update [dialogue_manager] [--latest] [--dry-run]` |
| `list`（别名 `ls`） | 展示当前项目已安装的所有依赖、锁定版本、注册表来源、链接类型与插件启用状态 | `gdpm list [--tree] [--json]` |
| `outdated` | 对比 `godot-lock.json` 与远端注册表最新兼容版及最新主版本，标注 `godot_version` 兼容性 | `gdpm outdated [--json]` |
| `override <pkg> <ver>` | 在根 `godot.json` 中写入或移除 `overrides` 冲突裁决条目（配合 Agent 自修复与 CLI 裁决工作流） | `gdpm override shared_math 2.1.0 [--remove]` |
| `search <query>` | 在已配置注册表（缺省回退社区默认索引 `ChasLui/gdpm-registry`）中按名称、标签与描述检索可用包，支持过滤与分页输出 | `--tag <tag>`、`--source <asset_store\|assetlib\|native>`、`--compatible`、`--limit <n>`、`--cursor <n>`、`--json` |
| `mcp` | 启动内建零依赖 MCP Server（stdio JSON-RPC 2.0，供 IDE / AI Agent 直连，详见 [AI Agent 规范](./agent-integration.md)） | `gdpm mcp [--read-only]` |
| `schema` | 导出内置权威 JSON Schema（Draft 2020-12）或派生 TypeScript/Python 类型存根（详见 [JSON Schema 规范](./json-schema.md)） | `gdpm schema [--target <name\|all>] --format <jsonschema\|ts\|pyi> [--out <dir>]` |
| `validate` | 离线校验 `godot.json`、`godot-lock.json` 或静态注册表索引并输出 RFC 6901 JSON Pointer 诊断 | `gdpm validate [files...] [--json]` |

### 2.5 统一退出码契约（Exit Codes） `[已确认 / RFC-02]`

所有 CLI 入口脚本继承 `SceneTree`，结束时必须调用 `quit(exit_code)` 返回明确退出码，供 Shell 与 CI 流水线可靠判定结果：

| 退出码 | 语义类别 | 典型触发场景 |
| --- | --- | --- |
| `0` | 成功（OK） | 命令正常完成 |
| `1` | 通用运行时错误 | 未分类内部异常或 I/O 意外失败 |
| `2` | 参数或清单格式错误 | 未知子命令、非法标志、`godot.json` / `godot-lock.json` 语法或 Schema 校验失败 |
| `3` | 依赖求解与冲突错误 | 扁平化 SemVer 交集为空、循环不可解冲突、`godot_version` 不兼容 |
| `4` | 网络与注册表错误 | HTTPS 超时、GitHub API 限流（403/429）、认证失败（401）、服务端 5xx |
| `5` | 安全与完整性拦截 | 归档或文件 SHA-256 不匹配、ZIP 路径穿越/Zip Bomb 拦截、用户拒绝 `gdx` / `executable_paths` 确认、CAS 权限不安全 |
| `6` | 文件系统与链接错误 | 权限不足、跨卷无法硬链接且禁用降级、NTFS 1024 硬链接上限、`is_link()` 守卫拦截异常状态 |
| `7` | 锁文件漂移（Lockfile Drift） | `ci-install` 或 `--frozen-lockfile` 下缺失 `godot-lock.json` 或与 `godot.json` 不一致 |
| `130` | 用户主动中断 | 收到 SIGINT 或编辑器进度面板点击取消 |

> **透传约定**：执行 `gdx` / `gdpm exec` / `gdpm dlx` 时，若前置解析、下载与安全确认均通过并成功拉起工具进程，主进程将**原样透传**目标工具 `SceneTree.quit(code)` 返回的退出码。

### 2.6 标准 `--json` 输出信封契约 `[已确认 / RFC-02]`

当用户或 CI 传入 `--json` 全局标志时，所有进度日志与非结构化信息一律定向输出至 `stderr`，命令结束时向 `stdout` 输出**单个合法 JSON 对象**，遵循统一顶层信封格式（与内核 `GdpmResult` 字段一一对应）：

<!-- gdpm:schema=cli-envelope -->

```json
{
  "schema_version": 1,
  "command": "ci-install",
  "gdpm_version": "0.1.0",
  "ok": true,
  "exit_code": 0,
  "duration_ms": 184,
  "data": {
    "installed": 12,
    "skipped_up_to_date": 0,
    "cas_hits": 12,
    "downloaded": 0
  },
  "warnings": [],
  "error": null
}
```

- 失败时 `"ok": false`、`"exit_code"` 与进程退出码一致、`"data": null`，`"error"` 填充 `{"code": "ERR_...", "message": "...", "context": {...}}`，便于 `jq` 与 CI 门禁稳定解析。

---

## 3. Git 与 Git LFS 协作模板 `[基线规范]`

### 3.1 `.gitignore` 模板

核心原则：

1. **必须提交**：`godot.json`、`godot-lock.json`、`project.godot` 以及主项目自身资源的 `.import` 与 `.uid` 伴生文件。
2. **必须忽略**：`.godot/`、`.godot_pm/`、本地个人凭据 `.gdpmrc`，以及所有由 `gdpm` 管理的 `addons/` 第三方子目录（无论其底层物化方式是 Reflink、Hardlink、POSIX Symlink 还是 Windows Directory Junction）。
3. **禁止提交符号链接/联接**：若把软链提交进 Git，未开启“开发者模式”的 Windows 开发者检出后会得到含路径文本的普通文件，导致 GDScript 语法报错并频繁阻塞 `git rebase`。

```gitignore
# ==============================================================================
# Godot 4.7.2 + gdpm 标准 .gitignore 模板
# ==============================================================================

# 1. Godot 编辑器本地缓存与导出产物（切勿忽略主项目自身的 .import 与 .uid 文件）
.godot/
*.translation
export_presets.cfg

# 2. gdpm 本地临时工作区、降级存储与个人鉴权配置
.godot_pm/
.gdpmrc

# 3. 忽略由 gdpm 管理的第三方 addons（含硬链接、符号链接与 Windows 目录联接）
#    所有受管依赖统一通过 godot.json + godot-lock.json 在各机器执行 install 还原
addons/*

# 4. 按团队采用的 Bootstrap 策略决定是否放行 gdpm 内核（二选一）：
#    - 方式 A（一次性引导脚本/不提交内核）：保持下方注释状态，让 addons/gdpm/ 被忽略
#    - 方式 B（Vendored 提交，企业/离线 CI 推荐）：取消下方 !addons/gdpm/ 注释
# !addons/gdpm/
# 5. 显式放行项目自研未抽离的内部插件：
# !addons/my_internal_plugin/
```

### 3.2 `.gitattributes` 模板（LF 换行统一 + Git LFS 二进制追踪）

为避免 Windows/macOS/Linux 跨平台换行符抖动（尤其是 `.gd`、`.tscn`、`.tres` 与 `godot-lock.json` 的 diff 噪音）并防止美术/音频/原生二进制撑爆 Git 历史，推荐在项目根目录维护以下 `.gitattributes`：

```gitattributes
# ==============================================================================
# Godot 4.7.2 + gdpm 标准 .gitattributes 模板
# ==============================================================================

# 默认自动检测文本并规范为 LF
* text=auto eol=lf

# Godot 脚本、着色器、场景、资源与清单文件强制 LF
*.gd          text eol=lf
*.gdshader    text eol=lf
*.gdshaderinc text eol=lf
*.tscn        text eol=lf
*.tres        text eol=lf
*.godot       text eol=lf
*.cfg         text eol=lf
*.json        text eol=lf
*.import      text eol=lf
*.uid         text eol=lf
*.gdextension text eol=lf
*.md          text eol=lf
*.sh          text eol=lf

# Windows 批处理脚本保留 CRLF（如使用本地薄壳脚本）
*.bat         text eol=crlf
*.cmd         text eol=crlf

# 大体积二进制美术、音频、3D 模型与字库交由 Git LFS 追踪
*.png   filter=lfs diff=lfs merge=lfs -text
*.jpg   filter=lfs diff=lfs merge=lfs -text
*.jpeg  filter=lfs diff=lfs merge=lfs -text
*.webp  filter=lfs diff=lfs merge=lfs -text
*.exr   filter=lfs diff=lfs merge=lfs -text
*.hdr   filter=lfs diff=lfs merge=lfs -text
*.svg   text eol=lf
*.wav   filter=lfs diff=lfs merge=lfs -text
*.ogg   filter=lfs diff=lfs merge=lfs -text
*.mp3   filter=lfs diff=lfs merge=lfs -text
*.glb   filter=lfs diff=lfs merge=lfs -text
*.gltf  filter=lfs diff=lfs merge=lfs -text
*.fbx   filter=lfs diff=lfs merge=lfs -text
*.blend filter=lfs diff=lfs merge=lfs -text
*.ttf   filter=lfs diff=lfs merge=lfs -text
*.otf   filter=lfs diff=lfs merge=lfs -text

# 原生动态库与 GDExtension 二进制产物
*.dll   filter=lfs diff=lfs merge=lfs -text
*.so    filter=lfs diff=lfs merge=lfs -text
*.dylib filter=lfs diff=lfs merge=lfs -text
*.wasm  filter=lfs diff=lfs merge=lfs -text
```

---

## 4. 两步法无头 CI/CD 流水线规范 `[基线规范]`

### 4.1 为什么严禁合并 `--headless --editor --script`

在 CI/CD 无头构建环境中，**绝不能**试图用一条 `godot --headless --editor --script ...` 指令同时完成依赖安装、资源导入与测试构建，核心原因有三：

1. **`.godot/` 缓存尚未建立**：全新检出的 CI 工作区不存在 `.godot/global_script_class_cache.cfg` 与 `.godot/imported/`。在 `addons/` 物化完成之前或未执行 `--import` 之前，引擎无法解析新增脚本的 `class_name`，也无法加载经过导入管线的纹理/场景资源。
2. **未初始化项目的 `project.godot` 崩溃风险**：严禁在尚无 `.godot/` 目录的全新项目中直接写入 `[editor_plugins]`，否则编辑器无头启动时会在 `is_cmdline_mode` 阶段触发空指针中止错误（详见 [总体架构](./architecture.md)）。
3. **引擎组合标志内存泄漏（Godot Issue #123343）**：Godot 4.7.x 存在已知问题，同时组合 `--headless --editor --script` 在进程退出阶段会出现内存泄漏与非预期退出风险。

因此，CI 必须将**依赖物化**与**引擎预导入**严格拆分为两个独立步骤，并在跨平台导出（尤其是 macOS `.app` 导出）前接入 `export-prepare` 解引用检查。

### 4.2 标准 CI/CD 流水线流程图

```mermaid
flowchart TD
    S0["Git Checkout (godot.json + godot-lock.json)"] --> S1["Restore CAS Cache (store_dir)"]
    S1 --> S2["Step 1: godot --headless --script res://addons/gdpm/cli.gd -- ci-install"]
    S2 --> C1{"Lockfile & SHA-256 Valid?"}
    C1 -->|"No"| FAIL["Abort Build (Exit 5 or 7)"]
    C1 -->|"Yes"| S3["Step 2: godot --headless --import"]
    S3 --> S4["Step 3a: Run Headless Tests (e.g. gdx test-runner --yes)"]
    S4 --> C2{"Desktop or macOS Export?"}
    C2 -->|"Yes"| S5["Step 3b: gdpm export-prepare --dereference (Check #109075 & #119526)"]
    C2 -->|"No"| S6["Step 3c: godot --headless --export-release"]
    S5 --> S6
    S6 --> DONE["Upload Build Artifacts & Save CAS Cache"]
```

### 4.3 GitHub Actions 参考模板

> 注：实际仓库 CI 配置见 [`.github/workflows/ci.yml`](../../.github/workflows/ci.yml)（SHA 固定 Node 24 动作，`ubuntu-latest` + `macos-latest` 双平台矩阵）；以下 YAML 为面向业务 Godot 项目的流水线参考模板。

```yaml
name: Godot 4.7.2 CI (gdpm)

on:
  push:
    branches: [main]
  pull_request:

env:
  GODOT_VERSION: "4.7.2-stable"
  GDPM_STORE_DIR: "${{ runner.temp }}/gdpm-store"

jobs:
  build-and-test:
    runs-on: ubuntu-latest
    steps:
      - name: Checkout repository
        uses: actions/checkout@v4
        with:
          lfs: true

      - name: Restore gdpm CAS store cache
        uses: actions/cache@v4
        with:
          path: ${{ env.GDPM_STORE_DIR }}
          key: gdpm-cas-${{ runner.os }}-${{ hashFiles('godot-lock.json') }}
          restore-keys: |
            gdpm-cas-${{ runner.os }}-

      - name: Setup Godot 4.7.2 headless binary
        run: |
          # 安装 Godot 4.7.2-stable Linux x86_64 可执行文件并加入 PATH（示例省略下载校验细节）
          godot --version

      # Step 1: 严格按锁文件安装并从同卷 CAS 物化（不触发 --editor）
      - name: Step 1 - Deterministic dependency install (gdpm ci-install)
        env:
          GITHUB_TOKEN: ${{ secrets.GITHUB_TOKEN }}
        run: |
          godot --headless --script res://addons/gdpm/cli.gd -- ci-install --store-dir "${GDPM_STORE_DIR}"

      # Step 2: 独立执行引擎无头预导入，生成 .godot/imported 与 global_script_class_cache.cfg
      - name: Step 2 - Headless resource import
        run: |
          godot --headless --import

      # Step 3a: 执行自动化测试（示例通过 gdx 调用无头测试运行器，--yes 跳过交互确认）
      - name: Step 3a - Run automated tests
        env:
          GITHUB_TOKEN: ${{ secrets.GITHUB_TOKEN }}
        run: |
          godot --headless --script res://addons/gdpm/cli.gd -- dlx gut-runner@9.3.0 --yes -- -gdir=res://tests -gexit

      # Step 3b: 导出前解引用与大小写审计（防范 #109075 与 #119526）
      - name: Step 3b - Prepare export (dereference links & case audit)
        run: |
          godot --headless --script res://addons/gdpm/cli.gd -- export-prepare --dereference

      # Step 3c: 正式导出构建产物
      - name: Step 3c - Export release build
        run: |
          mkdir -p build/linux
          godot --headless --export-release "Linux/X11" build/linux/game.x86_64
```

> **Windows Runner 特别提示**：在 `windows-latest` CI 节点上，务必将上述 `godot` 命令指向控制台版可执行文件（`Godot_v4.7.2-stable_win64_console.exe`），否则标准输出/错误日志与退出码可能无法被 CI 日志采集器完整捕获；同时 `GDPM_STORE_DIR` 应与 `${{ github.workspace }}` 位于同一驱动器盘符（如均为 `D:\`），以确保命中零拷贝 NTFS Hardlink 而非降级复制。

### 4.4 Docker / OCI 容器化 CI 参考规范（BuildKit CAS 缓存挂载）

面向 Kubernetes / GitLab Runner / Docker BuildKit 环境，规划提供两类多架构（`linux/amd64`、`linux/arm64`）官方镜像变体：

- **`ghcr.io/<org>/gdpm:slim`**（基于 `debian:bookworm-slim`，非 root `UID 10001`）：包含 `gdpm`、`gdx`、`libgdpm_core.so` 与 `gdpm_c_api.h`，链接系统 `libcurl4`/`zlib1g`，适合 CI Step 1 拉取依赖或作为 `--read-only` MCP 容器运行。
- **`ghcr.io/<org>/gdpm:godot-4.7.2`**（及 `godot-4.7.2-mono` 变体）：预装 Godot 4.7.2 无头二进制与 `gdpm`（可选 `libgodot`），单容器即可依次完成两步法 `ci-install` → `godot --headless --import` → 自动化测试与导出。
- **同卷 CAS 挂载、UID 对齐与安全约束**：推荐通过宿主命名卷或 BuildKit `--mount=type=cache,target=/cache/gdpm-store` 持久化 CAS；挂载宿主机目录时应使用 `--user $(id -u):$(id -g)` 对齐运行 UID（避免默认 `UID 10001` 与宿主机目录触发 `EACCES` 或 `ERR_STORE_PERMISSION_UNSAFE`）；若 `/workspace` 与 `/cache/gdpm-store` 处于不同挂载点或 OverlayFS 跨层边界，内核自动检测并安全降级为 `copy`；私有源凭据必须通过运行时环境变量或 BuildKit `--mount=type=secret` 注入，严禁写入镜像层。

---

## 5. `EditorPlugin` 图形化 UX 交互规范 `[已确认 / RFC-06 & RFC-07]`

在 Godot 4.7.2 编辑器内部，`gdpm` 同时支持 **标准版 Godot（GDExtension 优先 + 纯 GDScript 兜底）**、**`Godot_mono`（C# `EditorPlugin` + `.csproj` 重载协同）** 与 **Web 编辑器（`gdpm.wasm` + Web Worker）**，并在内部严格通过 `Engine.is_editor_hint()` 守卫全部编辑器 API 调用（绝不依赖 `Engine.has_singleton("EditorInterface")`）。

### 5.1 面板布局与导航结构

主界面挂载在编辑器**底部面板（Bottom Panel）**，标签名 `gdpm`（与 Output / Debugger / Audio 并列），理由是依赖清单、链接状态徽标以及 `gdx` 实时终端流均需要较宽的水平空间。同时在编辑器顶部工具栏右侧提供紧凑状态指示器（显示待更新数量或锁文件漂移警示，点击展开底部面板）。

底部面板内划分为四个标签页：

```text
+------------------------------------------------------------------------------------+
| [Dependencies (12)]  [Browse & Add]  [gdx Runner]  [Store & Health]   [Install All]|
+------------------------------------------------------------------------------------+
| Filter: [________________]  Status: Synced (lock v1)   Store: APFS Reflink (Same)  |
+------------------------------------------------------------------------------------+
| Package           | Spec     | Locked | Source   | Link Mode | Plugin  | Actions   |
|-------------------|----------|--------|----------|-----------|---------|-----------|
| dialogue_manager  | ^3.4.0   | 3.4.2  | github   | Reflink   | [Off]   | Up|Ej|Rm  |
| ai_core           | ~1.2.0   | 1.2.4  | registry | Reflink   | [On ]   | Up|Ej|Rm  |
| my_local_kit      | local    | dev    | local    | Symlink   | [On ]   | Open | Rm |
+------------------------------------------------------------------------------------+
| Progress: [===================>      ] 72%  Materializing ai_core (18/25 files) [X]|
+------------------------------------------------------------------------------------+
```

各标签页职责：

1. **Dependencies（依赖总览）**：展示 `godot.json` 与 `godot-lock.json` 对齐状态；列出每个包的声明版本、锁定版本、来源、当前物化/链接类型（`Reflink` / `Hardlink` / `Copy` / `Junction` / `Symlink`）及只读保护状态；提供单包 `Update`、`Eject`（解除硬链接以本地调试）、`Remove` 以及受安全时序保护的启用开关（Enable/Disable）。
2. **Browse & Add（搜索与添加）**：支持在配置的 GitHub 静态索引与旧版 AssetLib 中按关键词/Godot 版本过滤检索，也支持直接输入 `owner/repo` 或本地路径添加依赖；点击安装前触发 SemVer 冲突预检并打开文件树审阅对话框。
3. **`gdx` Runner（临时工具运行器）**：提供命令输入框（如 `scene-migrator@1.3.0 --dry-run`）、常用项目工具快捷列表、`--no-cache` 勾选框、实时滚动的 ANSI 日志输出区（底层通过 `OS.execute_with_pipe()` 非阻塞 I/O + 独立 `Thread` 持续读取 `stdio`/`stderr`，绝不阻塞编辑器主线程）及 `Stop` 强制终止按钮。
4. **Store & Health（存储与健康检查）**：展示同卷 CAS 路径、跨项目去重节省空间、链接原语能力探测结果（如当前文件系统是否支持 Reflink / Hardlink），提供一键 `Verify`（SHA-256 完整性校验）、`Prune`（孤立对象回收预览与执行）及 `Export Prepare`（导出前链接与大小写检查）。

> **自举安全约束**：在编辑器面板中检测到目标包为 `gdpm` 自身时，禁用热升级/卸载按钮并提示改用无头 CLI 或引导脚本升级，防止覆盖正在运行的 `EditorPlugin` 内核导致崩溃。

### 5.2 安装前文件树审阅对话框（Pre-Install File-Tree Review Dialog）

为落实 [安全边界与实施路线 §2.1](./security-and-roadmap.md#21-边界-1默认不自动启用与安装前文件树审阅) 的默认不自动启用（`auto_enable: false`）与可见性审计要求，参考 Godot 4.7 Asset Store 安装前交互，所有新增或升级第三方包操作在真正物化写入 `res://addons/<pkg>/` 之前，**必须**展示审阅对话框：

- **头部元数据摘要**：显示包名、版本变更（如 `3.4.0 -> 3.4.2`）、来源仓库/索引 URL、归档 SHA-256 校验通过标识与预计链接方式（如 `APFS Reflink`）。
- **风险高亮区（自动静态扫描）**：
  - 自动检出并置顶标注包含 `@tool` 注解、继承 `EditorPlugin`、`plugin.cfg` 或 `.gdextension` 原生库的条目。
  - 若包声明了 `executable_paths` 白名单，则单独列出每个拟授予 POSIX `+x` 权限的相对路径，要求开发者逐项勾选确认。
- **可勾选文件树（与 `exclude` 声明联动）**：完整列出即将新增、覆盖或删除的文件路径与大小，支持开发者取消勾选不需要的示例目录或文档文件（例如 `examples/`、`docs/`）。**取消勾选的条目会自动规范化为 glob 规则写回 `godot.json` 对应依赖的 `"exclude"` 字段及 `godot-lock.json` 的 `extraction.exclude`**，确保团队成员与 `ci-install` 还原结果完全一致，不产生隐式 UI 状态漂移。
- **底部确认动作**：
  - 复选框：`[ ] 安装并刷新文件系统后启用插件` —— **默认不勾选**（严格遵循 `auto_enable: false`）。
  - 确认后触发四步安全流水线：Staging 预物化 -> 停用旧版 & `is_link()` 守卫 -> Swap 原子切换 -> 等待 `not fs.is_scanning()` 后调用 `EditorInterface.get_resource_filesystem().scan()` 并 `await fs.filesystem_changed` -> 仅在用户勾选启用时调用 `EditorInterface.set_plugin_enabled(pkg, true)` 并合并保存 `project.godot`。

### 5.3 `gdx` 执行确认弹窗（Execution Confirmation Modal）

在编辑器 `gdx Runner` 中触发首次未缓存的远程工具包（或任何声明 `"requires_editor": true` 的工具）时，强制弹出模态确认框：

- **基础信息**：目标包名、精确解析版本、来源 URL、归档 SHA-256 摘要、即将透传的用户参数列表、执行模式徽标（`Standalone Script` / `Dynamic Resource Pack` / `Short-Lived Headless Editor`）。
- **`requires_editor` 高危警示横幅**：当工具清单声明 `"requires_editor": true` 时，对话框顶部呈现醒目橙/红色警告框，明确告知：*“该工具请求以无头编辑器模式（`--headless --editor`）运行，将获得 `EditorInterface` 权限并可修改项目资源与配置，请仅在完全信任来源时继续。”*
- **操作按钮**：`取消（默认焦点）` / `信任并运行`（不会永久静默跳过未来不同版本或不同来源的确认）。

### 5.4 进度条、日志流与安全取消机制

- **分阶段进度反馈**：底部常驻细进度条展示当前阶段（`Resolving` -> `Downloading (x.x MB / y.y MB)` -> `Verifying SHA-256` -> `Ingesting CAS (SHA-256)` -> `Materializing` -> `Scanning EditorFileSystem`），避免长时间网络拉取或大包解压造成“编辑器假死”观感。
- **事务化安全取消（Cancel）**：
  - 在下载、校验与 CAS 入库阶段点击 `[X] Cancel`，立即中止 `HTTPRequest` 并清理 `DirAccess.create_temp("gdpm_", true)` / `.godot_pm/tmp/` 暂存目录，**不改动**现有 `res://addons/<pkg>/` 与 `godot-lock.json`。
  - 在 `EditorFileSystem.scan()` 阶段禁用取消按钮（防止中断引擎导入管线导致 `.godot/` 缓存半写），仅提示等待扫描完成。
  - 在 `gdx` 子进程运行阶段点击 `Stop`，调用 `OS.kill(pid)` 终止工具子进程，回收管道读取 `Thread` 并关闭非阻塞句柄，同时在终端日志区输出 `[gdx] Process terminated by user (exit 130)`。
