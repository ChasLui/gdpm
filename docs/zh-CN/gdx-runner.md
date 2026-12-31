# 临时工具执行器与脚手架机制（`gdx` Runner）

<!-- gdpm:i18n canonical=docs/gdx-runner.md sha256=feed2683c78a4411 -->

> 本文档定义对标 npm `npx` / pnpm `dlx` 的 Godot 4.7.2 零污染临时命令运行器 **`gdx`**（别名 `gdpm exec` / `gdpm dlx`），涵盖三层解析链、三种隔离运行模式、工具包编写契约、参数透传、编辑器管道通信与安全确认流程。 · [English](../gdx-runner.md)
>
> **文档导航**：[总览](../../README.zh-CN.md) · [文档中心](./README.md) · [总体架构](./architecture.md) · [清单与依赖解析](./manifests-and-resolution.md) · [存储与链接引擎](./storage-and-linking.md) · [多注册表适配器](./registries.md) · [CLI 与 CI/CD 规范](./cli-and-ci.md) · [高性能架构](./performance.md) · [核心模块契约](./module-contracts.md) · [AI Agent 规范](./agent-integration.md) · [安全边界与路线图](./security-and-roadmap.md)
>
> **规范基准与工程补全说明**：**基准规范（Baseline）**源自核心技术方案的既定设计（三层解析链、三种零污染模式、Godot 4.7.2 Issue 规避与安全确认）；**工程补全规范（`[已确认规范]`）**覆盖 `exec`/`dlx` 语义细化、标准退出码、缓存 TTL 淘汰以及编辑器取消/超时机制。

---

## 1. 核心定位与命令别名

在 Godot 日常研发中，团队频繁需要执行一次性开发期工具，例如：

- 新项目或模块脚手架初始化（Scaffolding）
- 批量场景 `.tscn` / 资源 `.tres` 数据迁移与修复工具（如 `scene-migrator`）
- GUT 等单元测试运行器与静态代码检查器
- 本地化 `.pot` 提取与导出前检查脚本

这类工具无需长期写入业务项目的 `godot.json` 依赖清单，更不应解压进 `res://addons/` 污染全局 `class_name` 与 `Autoload` 命名空间。为此，`gdpm` 内核之上提供临时命令运行器 **`gdx`**。

### 命令入口与别名语义

| 命令形态 | 定位与推荐语义 | 备注 |
| --- | --- | --- |
| `gdx [gdx-opts] <tool>[@ver] [--] <tool-args>` | 面向日常终端的最简独立入口（`gdx` 自身标志置于 `<tool>` 之前，`<tool>` 之后的参数自动透传并在底层补 `--`；亦兼容显式 `--`） | 基准方案核心命令形态 |
| `gdpm exec <tool> -- <tool-args>` | **本地优先执行**（优先命中当前项目 `res://addons/` 已安装包的 `bin`，与项目锁版本严格一致） | 基准别名；严格限定本地优先，本地缺失时提示或按标志回退远程 |
| `gdpm dlx <tool>[@ver] [opts] -- <tool-args>` | **临时拉取执行**（跳过本地依赖声明，直接走全局临时缓存或远程按需拉取运行，对标 `pnpm dlx`） | 基准别名；适合脚手架初始化（尚无 `godot.json`）或临时指定新版本试跑 |

> 底层无头调用等效形式（无需安装 Shell Shim 即可在任意环境或 CI 运行）：
>
> ```bash
> godot --headless --script res://addons/gdpm/cli.gd -- exec <tool> -- <tool-args>
> godot --headless --script res://addons/gdpm/cli.gd -- dlx <tool>@<ver> -- <tool-args>
> ```

---

## 2. 三层解析链与缓存 / CAS 复用

当开发者在项目目录或任意工作目录下运行 `gdx scene-migrator@1.3.0 --dry-run`（或从编辑器内“运行临时工具”面板触发）时，`gdx` 按严格的**三层优先级解析链**定位工具包及其 `godot.json` 中的 `"bin"` 入口脚本：

### 2.1 第一层：本地项目优先（Local First）

1. 检查当前工作目录（或 `--path` 指定目录）是否为 Godot 项目（存在 `project.godot`）。
2. 若未强制跳过本地（如非 `dlx` 模式且未指定与本地版本冲突的显式 `@version`），扫描 `res://addons/*/godot.json` 中的 `"bin"` 映射表。
3. 命中后直接运行项目本地已锁定的脚本版本，确保团队成员与 CI 始终使用与 `godot-lock.json` 一致的工具版本。

### 2.2 第二层：全局临时缓存与 CAS 复用（Ephemeral Cache）

1. 若本地未命中，则检索系统级临时工具缓存目录，路径通过 Godot 原生 `OS.get_cache_dir()` 跨平台定位：
   - **Linux**：`~/.cache/godot/gdpm_dlx/`
   - **macOS**：`~/Library/Caches/godot/gdpm_dlx/`
   - **Windows**：`%LOCALAPPDATA%/godot/gdpm_dlx/`
2. **编辑器隔离**：初始化 `gdpm_dlx/` 根目录时**强制写入空 `.gdignore` 文件**，防止任意编辑器或路径挂载扫描该缓存目录。
3. **同卷 CAS 复用、校验与单进程直达热路由**：缓存目录优先复用同卷全局 CAS（详见 [存储与链接引擎](./storage-and-linking.md)），通过 Reflink / Hardlink 零拷贝装配出目标版本工具目录 `<cache>/<pkg>@<ver>_<sha256_short>/`。在缓存有效期内（默认 7 天 TTL）且归档与文件级 SHA-256 校验通过时，写入轻量路由表 `gdpm_dlx/fast_index.tsv`（含 `tool_root` 与 `deps_dir`）。后续通过 `gdx` 薄壳执行且确认无本地 `addons/` 同名冲突（保留 Tier 1 优先级）、目标文件物理存在、未过期且 `requires_editor == false` 时，薄壳先导出 `GDPM_TOOL_ROOT` 与 `GDPM_TOOL_DEPS_DIR` 再单进程拉起目标工具（跳过外层 `cli.gd` 进程），消除双重 Godot 引擎冷启动开销（详见 [高性能架构](./performance.md) §2.7）。

### 2.3 第三层：远程按需拉取（On-Demand Fetch）与 `--no-cache`

1. 若本地与全局缓存均未命中（或显式指定 `--no-cache`），通过 `RegistryAdapter` 从 GitHub 静态索引或 GitHub 仓库直连拉取目标版本归档（详见 [多注册表适配器](./registries.md)），执行归档 SHA-256 校验与 ZIP 路径防穿越检查。
2. **首次远程拉取必须触发安全交互确认**（见第 6 节；CI 可通过 `--yes` 跳过）。
3. **`--no-cache` 一次性隔离目录**：
   - **桌面平台（macOS / Linux / Windows）**：调用 Godot 4.7.2 的 `DirAccess.create_temp("gdx_", true)` 创建系统临时目录（显式传 `keep = true` 防止引用计数归零提前销毁目录，由 `gdx` 退出钩子托管清理）。该能力直接受益于 Godot 4.7.2 修复的 **GH-121315**。
   - **非桌面平台回退（如 Android 编辑器）**：因 `DirAccess.create_temp()` 仅在三大桌面系统实现，自动回退至 `user://.gdpm_tmp/gdx_<nonce>/`。
   - **自动清理**：子进程退出（无论正常退出、报错或被用户取消）后，内核按 `DirAccess.is_link()` 安全删除守卫自动清理临时目录。

### 2.4 三层解析与运行模式调度流程图

```mermaid
flowchart TD
    Invoke["调用 gdx {tool}[@ver] [opts] -- {tool-args}"] --> Parse["解析工具名、版本范围与标志（--yes / --no-cache）"]
    Parse --> Tier1{"Tier 1: 本地 res://addons/*/godot.json 存在匹配 bin?"}

    Tier1 -->|"是（且版本满足）"| LoadManifest["读取工具 godot.json（bin / requires_editor / pack）"]
    Tier1 -->|"否"| NoCacheFlag{"是否指定 --no-cache?"}

    NoCacheFlag -->|"否"| Tier2{"Tier 2: OS.get_cache_dir()/godot/gdpm_dlx 命中且校验通过?"}
    Tier2 -->|"是"| ReuseCAS["复用缓存 / 同卷 CAS Reflink 或 Hardlink 装配目录"]
    ReuseCAS --> LoadManifest

    Tier2 -->|"否"| Tier3["Tier 3: RegistryAdapter 远程拉取元数据与归档"]
    NoCacheFlag -->|"是"| Tier3

    Tier3 --> Confirm{"安全确认（交互提示或 --yes）?"}
    Confirm -->|"用户拒绝或无 TTY 缺 --yes"| Abort["中止执行并返回退出码 5（安全拦截）"]
    Confirm -->|"确认通过"| Download["下载 ZIP → 校验 SHA-256 → 防路径穿越解压"]

    Download --> DestCheck{"是否 --no-cache?"}
    DestCheck -->|"否"| ToCache["入库 CAS 并装配至 gdpm_dlx/（含 .gdignore）"]
    DestCheck -->|"是（桌面端）"| ToTempDesktop["解压至 DirAccess.create_temp(gdx_, true)（含 GH-121315 修复）"]
    DestCheck -->|"是（非桌面端）"| ToTempFallback["回退解压至 user://.gdpm_tmp/gdx_{nonce}/"]

    ToCache --> LoadManifest
    ToTempDesktop --> LoadManifest
    ToTempFallback --> LoadManifest

    LoadManifest --> ModeDispatch{"根据 godot.json 选择隔离执行模式"}
    ModeDispatch -->|"requires_editor: true"| Mode3["模式三: 短生命周期无头编辑器（--headless --editor --script）"]
    ModeDispatch -->|"含预导出资源包 .pck/.zip"| Mode2["模式二: 动态资源包挂载（load_resource_pack(..., false)）"]
    ModeDispatch -->|"默认纯脚本工具"| Mode1["模式一: 项目外独立脚本（--headless --script {abs_entry.gd}）"]

    Mode1 --> RunProc["透传 -- {tool-args} 启动 Godot 子进程并流式收集输出"]
    Mode2 --> RunProc
    Mode3 --> RunProc

    RunProc --> ExitCleanup{"是否 --no-cache 临时目录?"}
    ExitCleanup -->|"是"| CleanTemp["按 is_link() 守卫清理临时目录"]
    ExitCleanup -->|"否"| ReturnCode["透传工具退出码 quit(code)"]
    CleanTemp --> ReturnCode
```

---

## 3. 三种零污染隔离运行模式

Godot 引擎没有类似 Node.js 的多路径 `NODE_PATH` 模块沙箱：若把临时工具直接解压到 `res://addons/`，不仅会污染项目文件系统，还会立即触发全局 `.godot/global_script_class_cache.cfg` 的 `class_name` 冲突和编辑器冗余扫描。

`gdx` 基于 Godot 4.7.2 原生 CLI 与 API 特性，设计了三种渐进式零污染隔离运行模式：

| 执行模式 | 底层 Godot CLI / API 机制 | 适用工具类型 | 关键工程约束与避坑措施 |
| --- | --- | --- | --- |
| **模式一：项目外独立脚本模式（默认）** | `godot --headless --path <项目目录> --script <绝对路径/entry.gd> -- <参数>` | 脚手架、代码检查、批量文件与 `.tscn` 文本/数据转换、测试编排 | 利用 `-s`/`--script` 支持 `res://` 外部绝对路径的特性；入口必须继承 `SceneTree`，通过自身路径动态 `load()` 同包模块（**规避 #80319**），显式 `quit(code)` 退出 |
| **模式二：动态资源包挂载模式** | 引导脚本在 `_init()` 早期调用 `ProjectSettings.load_resource_pack(pck_or_zip, false)` | 包含预导出场景、UI、着色器或复杂二进制资源的辅助工具 | 必须传 `replace_files = false` 防止覆写宿主项目文件；**避开 #96298** 目录枚举限制，遍历宿主工程时使用物理路径或 `FileAccess` |
| **模式三：短生命周期无头编辑器模式** | `godot --headless --editor --path <项目目录> --script <绝对路径/entry.gd> -- <参数>` | 强依赖 `EditorInterface` 的工具（如资产重导、本地化 `.pot` 生成、编辑器配置检查） | **仅在**工具清单显式声明 `"requires_editor": true` 且经用户确认时启用；任务完成立即 `quit(code)` 退出以缓解 **#123343** 退出阶段内存泄漏风险 |

### 3.1 模式一深度约束：规避外部脚本类加载缺陷（Issue #80319）

Godot 4.7.2 的 `--script`（`-s`）参数原生允许加载位于宿主项目 `res://` 之外的绝对路径脚本（在类 Unix 环境下同样支持 `#!/usr/bin/env -S godot -s` Shebang 方式）。但社区反馈表明，在无头模式运行项目外脚本时，若入口脚本**静态引用**了同工具包内尚未注册进宿主项目 `.godot/global_script_class_cache.cfg` 的 `class_name`，或依赖隐式相对路径解析，极易触发类加载失败（**Godot Issue #80319**）。

因此，模式一强制要求：

1. 工具入口脚本**必须继承 `SceneTree`**（不得继承 `MainLoop`，因为 `MainLoop` 缺乏标准退出码控制接口）。
2. 同包内的辅助模块严禁依赖全局 `class_name` 自动发现，而是在 `_init()` 或 `_initialize()` 中通过入口脚本自身绝对目录动态 `load()`：
   - 基准路径计算：`var tool_root := (get_script() as Script).resource_path.get_base_dir()`
   - 显式加载：`var helper := load(tool_root.path_join("lib/helper.gd"))`
3. **工具自身传递依赖隔离加载**：若工具包在 `godot.json` 中声明了自身 `dependencies`（如 `scene_ast_utils`），`gdx` 绝不将其安装到宿主项目的 `res://addons/`，而是统一物化至工具缓存目录的隔离依赖区 `<tool_cache>/vendor/<dep>/`，并在启动子进程前注入环境变量 `GDPM_TOOL_ROOT` 与 `GDPM_TOOL_DEPS_DIR`。工具可通过 `OS.get_environment("GDPM_TOOL_DEPS_DIR").path_join("scene_ast_utils/...")` 动态 `load()`（Phase 2 推荐工具优先采用单包自包含或模式二 `.pck` 打包以降低编写复杂度）。
4. 任务执行完毕后**必须显式调用 `quit(exit_code)`**，确保无头进程立即终止并向 Shell / CI 返回准确的 `0` 或非零状态码。

### 3.2 模式二深度约束：安全挂载与目录枚举限制（Issue #96298）

当临时工具携带预构建 `.pck` 或 `.zip` 资源包时，引导入口脚本须在 `_init()` 最早期执行：

- `ProjectSettings.load_resource_pack(pack_abs_path, false)`
- 第二参数 `replace_files` 固定为 `false`，保证工具资源永远无法覆盖宿主工程中的同名 `res://` 文件；同时建议工具内部资源统一置于带命名空间前缀的虚拟路径（如 `res://__gdx_tools/<pkg>/...`）。
- 由于 **Godot Issue #96298** 存在动态挂载资源包后的虚拟目录枚举限制，工具若需扫描宿主项目中的源场景或脚本文件，应通过 `ProjectSettings.globalize_path("res://")` 获取宿主物理根目录，使用 `DirAccess.open(abs_host_root)` 与 `FileAccess` 操作物理文件，避免混合枚举虚拟挂载路径。

### 3.3 模式三深度约束：短生命周期与内存泄漏缓解（Issue #123343）

**Godot Issue #123343** 记录了同时传入 `--headless --editor --script` 组合标志时，引擎在退出阶段存在内存泄漏的问题。因此：

- `gdx` **绝不**默认开启 `--editor` 标志；仅当 `godot.json` 显式包含 `"requires_editor": true` 时才启用模式三。
- 禁止使用模式三承载常驻守护进程（Daemon）或文件监听（Watch）循环；工具必须在单次批处理完成后立即释放编辑器引用并调用 `quit(code)`，将影响收敛为短生命周期单次进程。

---

## 4. 工具包编写契约（Authoring Contract）

### 4.1 工具包 `godot.json` 清单规范

面向 `gdx` 分发的独立 CLI 工具包或附带命令的插件，在其根目录 `godot.json` 中声明以下字段：

<!-- gdpm:schema=godot -->

```json
{
  "name": "godot-scene-migrator",
  "version": "1.3.0",
  "godot_version": ">=4.7.0 <5.0.0",
  "bin": {
    "scene-migrator": "bin/migrator_cli.gd"
  },
  "requires_editor": false,
  "executable_paths": [
    "bin/linux/helper_tool"
  ]
}
```

| 字段 | 类型 | 必填 | 语义说明 |
| --- | --- | --- | --- |
| `bin` | `Object<string, string>` | 是（工具包） | 命令名到包内入口 `.gd` 脚本相对路径的映射；路径禁止包含 `..` 或绝对路径。 |
| `requires_editor` | `boolean` | 否（默认 `false`） | 是否需要 `EditorInterface` 并触发模式三（`--headless --editor`）；为 `true` 时在安全确认阶段强制高亮风险警示。 |
| `executable_paths` | `string[]` | 否（默认 `[]`） | 仅针对包含平台原生辅助二进制（如 Linux/macOS Helper）的工具包，经用户确认后补齐 POSIX `+x` 权限（严禁任意 `postinstall` 脚本）。 |
| `resource_pack` | `string` | 否（`[已确认规范]`） | 可选声明附带的 `.pck`/`.zip` 路径，供 `gdx` 校验并在启动前预检模式二挂载需求。 |

### 4.2 入口脚本契约模板（说明性规范）

所有通过 `"bin"` 暴露的入口脚本须满足以下结构契约（以下为规范示例，实际运行时由 Godot 无头引擎加载）：

```gdscript
extends SceneTree

# 1. 继承 SceneTree（非 MainLoop），确保支持 quit(exit_code)
func _initialize() -> void:
    # 2. 基于入口脚本自身物理目录动态 load() 同包模块（规避 Issue #80319）
    var tool_dir: String = (get_script() as Script).resource_path.get_base_dir()
    var core_script: Script = load(tool_dir.path_join("lib/migrator_core.gd"))
    if core_script == null:
        printerr("[scene-migrator] Failed to load internal module.")
        quit(1)
        return

    # 3. 仅读取 `--` 之后的用户参数（规避 Issue #114461）
    var args: PackedStringArray = OS.get_cmdline_user_args()
    var dry_run: bool = "--dry-run" in args

    # 4. 业务输出走 stdout (print)，日志/错误走 stderr (printerr)
    var code: int = _run(core_script, dry_run)
    quit(code)
```

### 4.3 退出码与标准流纪律（`[已确认规范]`）

| 维度 | 推荐规范 |
| --- | --- |
| **退出码约定（启动前 vs 透传）** | 严格区分两阶段：① **Runner 启动前退出码**统一对齐 [CLI 与 CI/CD 规范](./cli-and-ci.md) §2.5（`0`–`7` / `130`）：`2` 参数/清单错误（含未匹配本地命令）、`4` 网络/注册表查询或拉取失败、`5` 安全与完整性拦截（用户拒绝确认、非 TTY 缺 `--yes`、SHA-256 失配、路径穿越拦截）、`6` 文件系统/链接错误、`130` 用户主动中断取消（Ctrl+C 或编辑器点击停止）；② **目标工具透传退出码**：前置校验通过并拉起子进程后，主进程原样透传目标工具 `SceneTree.quit(code)` 返回的退出码（推荐工具自身遵循 `0` 成功、`1` 运行期错误、`2` 工具参数无效）。 |
| **`stdout` / `stderr` 分离** | 机器可消费的结构化输出（如 JSON 报告、生成的文件路径）输出至 `stdout`（`print()`）；进度提示、告警与错误堆栈统一输出至 `stderr`（`printerr()`），便于在 CI 中通过管道重定向与解析。 |
| **无头非交互原则** | 工具脚本在检测到非交互环境（如 CI 传入 `--yes`）时，不得阻塞等待 `stdin` 输入。 |

---

## 5. CLI 参数透传与编辑器实时管道集成

### 5.1 参数隔离透传（`--` 分隔符与 Issue #114461）

Godot 引擎自身会解析命令行中的内置保留标志（例如 `--headless`、`--fullscreen`、`--verbose`、`--path`、`--quit` 等），且 **Godot Issue #114461** 指出 `OS.get_cmdline_args()` 会吞掉这些引擎保留参数，导致与引擎同名的工具参数无法送达脚本。

因此，`gdx` 严格执行**双段参数隔离协议**：

1. **宿主调用侧与薄壳语法约定**：
   - 在 `gdx` 薄壳命令中，**位于 `<tool>[@ver]` 之前的标志归 `gdx` 自身解析**（如 `--yes`、`--no-cache`），**位于 `<tool>[@ver]` 之后的参数默认全部透传给目标工具**，薄壳与内核在构造底层 Godot 命令时自动补齐 `--` 分隔符（同时也兼容显式写 `--`）：

     ```bash
     # 薄壳标准写法（推荐）
     gdx --yes scene-migrator@1.3.0 --dry-run
     # 显式 -- 写法（等效兼容）
     gdx --yes scene-migrator@1.3.0 -- --dry-run
     ```

   - `gdx` 生成的底层无头调用命令：

     ```bash
     godot --headless --path /path/to/project --script /path/to/cache/bin/migrator_cli.gd -- --dry-run
     ```

2. **工具消费侧**：工具入口脚本**一律调用 `OS.get_cmdline_user_args()`** 获取 `--` 之后的完整参数数组，确保包括 `--verbose`、`--path` 在内的任意标志无损透传。

### 5.2 EditorPlugin 集成与非阻塞实时管道通信

当开发者在 Godot 编辑器内通过 `gdpm` 面板（“运行临时工具”）触发 `gdx` 工具时，为防止耗时任务阻塞主线程界面渲染，执行器遵循以下跨平台进程通信规范：

1. **定位当前引擎可执行文件（分运行形态优先级链）**：
   - **Godot 编辑器 / 无头引擎内运行**：直接调用 `OS.get_executable_path()` 获取正在运行的 Godot 4.7.2 二进制路径，保证子进程与当前编辑器版本 100% 一致。
   - **无运行时 C++ 二进制 / 多语言 SDK 外部宿主运行**：按严格优先级解析：`--godot-bin <path>` 命令行参数 > `GDPM_GODOT_BIN` 环境变量 > `GDPM_LIBGODOT_PATH`（仅模式一单次进程内托管）> 系统 `PATH` 中的 `godot` / `godot4`；若全部缺失则以退出码 `6`（`ERR_FS_IO_FAILED`）快速失败并提示安装 Godot 4.7.2 或指定 `--godot-bin`。
2. **Windows `*_console.exe` 自动优先**：
   - 在 Windows 上，GUI 子系统版可执行文件（如 `Godot_v4.7.2-stable_win64.exe`）无法正确附着并回传标准输出/错误管道。
   - `gdx` 在 Windows 平台下自动检查同目录是否存在控制台版本（匹配 `*_console.exe`，例如将 `Godot_v4.7.2-stable_win64.exe` 映射为 `Godot_v4.7.2-stable_win64_console.exe`）；存在时优先调用控制台版本，不存在时发出清晰告警并回退常规执行。
3. **非阻塞管道与独立读取线程**：
   - 使用 Godot 4.4+ 提供的非阻塞 `OS.execute_with_pipe(exec_path, args, false)` 启动子进程，获取 `stdio`、`stderr` `FileAccess` 管道句柄与子进程 `pid`。
   - 启动独立工作 `Thread` 持续轮询读取 `stdio` 与 `stderr` 流，并通过 `call_deferred()` 将实时日志逐行推送至编辑器底部 `gdpm` 控制台面板。
4. **取消与清理（`[已确认规范]`）**：
   - 编辑器面板提供“停止运行”按钮，点击后调用 `OS.kill(pid)` 终止子进程，等待工作线程安全回收（`thread.wait_to_finish()`），并在需要时清理 `--no-cache` 临时目录。
   - 在 `EditorPlugin._exit_tree()` 时自动检查并终止残留子进程与线程，防止关闭编辑器时产生孤儿进程或线程泄漏。

### 5.3 编辑器内 `gdx` 流式执行与取消时序图

```mermaid
sequenceDiagram
    participant User as 开发者（Godot 编辑器）
    participant Panel as gdpm EditorPlugin 面板
    participant Runner as gdx 调度内核
    participant Thread as 日志读取 Thread
    participant Child as Godot 无头子进程（Windows 优先 *_console.exe）

    User->>Panel: 输入工具命令并确认执行（含安全弹窗确认）
    Panel->>Runner: resolve_and_prepare(tool, args)
    Runner->>Runner: 三层解析链（Local → gdpm_dlx/CAS → Remote）
    Runner->>Runner: 定位 OS.get_executable_path()（Windows 切换 *_console.exe）
    Runner->>Child: OS.execute_with_pipe(exec, [--headless, --path, proj, --script, abs_entry, --, args], false)
    Runner->>Thread: 启动独立 Thread 读取 stdio / stderr 管道

    loop 实时流式日志（不阻塞编辑器主线程）
        Child-->>Thread: 写入 stdout / stderr 字节流
        Thread-->>Panel: call_deferred() 追加日志至底部控制台
    end

    alt 正常执行结束
        Child-->>Runner: quit(exit_code)
        Runner->>Thread: wait_to_finish() 排空剩余缓冲
        Runner-->>Panel: 显示完成状态与退出码（按需清理 --no-cache 目录）
    else 用户点击停止按钮
        User->>Panel: 点击取消
        Panel->>Runner: cancel_current_run()
        Runner->>Child: OS.kill(pid)
        Runner->>Thread: wait_to_finish()
        Runner-->>Panel: 清理临时目录并显示已取消（exit 130）
    end
```

---

## 6. 远程执行安全确认流程

通过 `gdx` 运行的外部脚本同样以当前操作系统用户权限访问 `DirAccess` 与 `FileAccess`；若工具声明 `"requires_editor": true`，还将获得完整的 `EditorInterface` 权限，能够读写项目设置、修改场景或触发插件状态变更。

因此，`gdx` 强制实施与 `npx` 对齐的安全确认闸口：

1. **触发条件**：凡是通过 Tier 3 首次从远程拉取未缓存的工具包，或目标版本/归档校验和与本地已批准记录不一致时，**必须暂停并要求显式确认**，不得静默下载后直接执行。
2. **确认面板/终端必须展示的信息**：
   - **来源信息**：包名、解析后的精确 SemVer 版本、注册表来源（GitHub 仓库 / 静态索引）与下载 URL。
   - **完整性摘要**：归档 SHA-256 摘要，以及是否包含 `executable_paths` 原生可执行权限请求。
   - **执行模式与高危标注**：目标宿主项目路径与隔离模式；若 `"requires_editor": true`，必须以醒目告警提示：*“该工具请求启动无头编辑器（`EditorInterface` 权限），可读写项目设置与场景资产”*。
3. **CI / 非交互环境规则**：
   - 自动化流水线须显式传入 `--yes`（或 `-y`）批准执行（如 `gdx --yes scene-migrator@1.3.0 --check`）。
   - 在非 TTY 环境下若未传入 `--yes`，`gdx` **不得挂起等待输入**，而是立即打印清晰提示并以退出码 `5`（对齐 [CLI 与 CI/CD 规范](./cli-and-ci.md) §2.5 安全与完整性拦截契约）失败退出。

---

## 7. 关联文档与已确认工程决策

- **CAS 共享存储与 `is_link()` 删除守卫**：见 [存储与链接引擎](./storage-and-linking.md)。
- **远程元数据拉取与多注册表适配**：见 [多注册表适配器](./registries.md)。
- **完整 CLI 语法、Shell Shim 与编辑器面板 UX 设计**：见 [CLI 与 CI/CD 规范](./cli-and-ci.md)。
- **整体威胁模型与四项安全红线**：见 [安全边界与路线图](./security-and-roadmap.md)。

### 本模块已确认设计项（Approved Summary）

| 编号 | 议题 | 最终确认方案 |
| --- | --- | --- |
| **GX-1** | `exec` vs `dlx` 与薄壳参数语法 | `gdpm exec` 严格本地优先；`gdpm dlx` 直接走全局临时缓存/远程；`gdx` 薄壳中 `<tool>` 前归 `gdx`，`<tool>` 后自动透传（兼容显式 `--`） |
| **GX-2** | 全局临时缓存 `gdpm_dlx/` 与依赖隔离 | 默认 7 天 TTL，与 `store prune` 协同清理；工具自身传递依赖隔离物化至 `vendor/<dep>/` 并通过 `GDPM_TOOL_DEPS_DIR` 注入 |
| **GX-3** | 模式二 `.pck`/`.zip` 声明字段 | 在 `godot.json` 中提供可选 `"resource_pack"` 字段以便运行前校验挂载包完整性 |
| **GX-4** | 标准退出码与超时/取消语义 | 启动前错误统一遵循 [CLI 与 CI/CD 规范](./cli-and-ci.md) §2.5（`0`–`7` / `130`，安全确认拒绝返回 `5`），子进程启动后原样透传工具 `SceneTree.quit(code)`；编辑器支持一键 `OS.kill(pid)` 与 `_exit_tree()` 兜底回收 |
