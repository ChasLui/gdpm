# 安全边界、威胁模型与分阶段实施路线

<!-- gdpm:i18n canonical=docs/security-and-roadmap.md sha256=4160dba078d8f203 -->

> 本文档属于 **`gdpm` & `gdx`（Godot 4.7.2 包管理方案）** 架构设计文档集。返回总览：[README.md](../../README.zh-CN.md) · [文档中心](./README.md)。 · [English](../security-and-roadmap.md)
> 相关文档：[总体架构](./architecture.md) · [清单与依赖解析](./manifests-and-resolution.md) · [JSON Schema 规范](./json-schema.md) · [CAS 存储与链接引擎](./storage-and-linking.md) · [多注册表适配器](./registries.md) · [临时工具运行器 `gdx`](./gdx-runner.md) · [CLI 规范与 CI/CD](./cli-and-ci.md) · [高性能架构](./performance.md) · [核心模块接口契约](./module-contracts.md) · [AI Agent 规范](./agent-integration.md) · [测试与验收矩阵](./testing-and-verification.md)
>
> **规范约定说明**：安全边界与三阶段主线规划属于 **`[基线规范]`**；文末的 RFC 决策登记表已汇总并定稿 8 项工程空白、多入口与 AI Agent 集成决策（RFC-01 ~ RFC-08），全部标记为 **`[已确认]`**，可作为编码实现的正式契约。

---

## 1. 威胁模型（Threat Model）

将类 npm 的自动化依赖拉取与临时执行能力引入 Godot 4.7.2，本质上是把外部供应链接入了一个**无内核级沙箱的本地高权限运行时**。在设计安全防线前，必须正视 Godot 生态特有的四类高危攻击面：

| 威胁类别 | 典型攻击路径或故障场景 | 潜在后果 | 对应强制防线 |
| --- | --- | --- | --- |
| **编辑器内任意代码执行** | 第三方包内藏恶意 `@tool` 脚本或 `EditorPlugin`，安装后若自动启用，即以当前 OS 用户完整权限执行 `OS.execute()` / `FileAccess` | 窃取凭据、植入后门、破坏项目与宿主文件 | 边界 1：`auto_enable: false` + 安装前文件树审阅 |
| **一次性工具越权执行** | 开发者误拼 `gdx` 包名（Typosquatting）或盲跑未审计远程脚手架，或工具滥用 `requires_editor` 篡改项目设置 | 静默修改场景/配置、外泄本地敏感文件 | 边界 2：远程 `gdx` 强制交互确认 + `requires_editor` 警示 |
| **供应链投毒、凭据泄露与文件系统逃逸** | 上游静默覆盖 GitHub Tag、恶意 ZIP 含 `../../` 路径穿越/Zip Bomb/大小写覆盖、跨域名重定向泄露 Token、共享 CAS 被不可信用户篡改、硬链接被误改波及多项目 | 跨项目横向污染、凭据外泄、OOM 崩溃、任意路径覆写 | 边界 3：归档与文件级双层 SHA-256 校验、ZIP 边界与 Bomb 防护、重定向鉴权剥离、CAS 用户独占权限 + 跨进程锁 + 只读保护 |
| **跨链接误删与安装钩子滥用** | 卸载/升级脚本递归删除 Windows Directory Junction 或 Unix Symlink（`godot-ai` Issue #185）；恶意包借助 `postinstall` 钩子在安装瞬间执行任意脚本 | **本地插件源码库或全局 CAS 被清空**；静默执行恶意命令 | 边界 3（`DirAccess.is_link()` 守卫）+ 边界 4（禁用 `postinstall`，仅白名单 `executable_paths`） |

---

## 2. 四大强制安全边界 `[基线规范]`

以下四项约束为 `gdpm` 与 `gdx` 的**不可妥协安全底线**，所有后续实现（无论是 CLI 还是 `EditorPlugin`）均须将其作为强制前置检查而非可选项。

### 2.1 边界 1：默认不自动启用与安装前文件树审阅

1. **强制默认 `auto_enable: false`**：
   - 在 `godot.json` 的依赖项配置中，`auto_enable` 默认值必须为 `false`。
   - 新增或升级任何第三方包后，内核仅负责安全物化文件与触发 `EditorFileSystem.scan()`，**绝不自动将其写入 `project.godot` 的 `[editor_plugins]` 启用列表**。
   - 仅当开发者明确在清单中将可信内部包设为 `"auto_enable": true` 或在安装后主动手动启用时，才允许激活插件脚本。
2. **安装前文件树审阅与静态风险提示**：
   - 在编辑器端（详见 [CLI 与编辑器 UX §5.2](./cli-and-ci.md#52-安装前文件树审阅对话框pre-install-file-tree-review-dialog)），参考 Godot 4.7 Asset Store 的交互设计，安装或升级前强制展示即将写入/覆盖的文件树并支持取消勾选条目。
   - 审阅视图须自动高亮包含 `@tool`、`EditorPlugin`、`plugin.cfg` 与 `.gdextension` 的文件，确保开发者在代码获得编辑器执行权限之前具备完整的审阅知情权。
   - 在终端交互模式下，`gdpm add` / `gdpm update` 同样打印变更摘要与风险文件清单；在 CI 无头模式下，安全审查前置到提交 `godot-lock.json` 的 Code Review 环节，`ci-install` 严格按锁文件校验执行。

### 2.2 边界 2：远程 `gdx` 交互式确认与 `requires_editor` 高危警示

1. **未缓存远程包强制交互确认**：
   - 当开发者执行 `gdx <pkg>[@ver]`（或 `gdpm exec` / `gdpm dlx`）且本地项目与全局临时缓存均未命中、需要从远端注册表拉取执行时，必须暂停并弹出确认提示（对标 `npx` 的 `Ok to proceed? (y)` 机制）。
   - 仅当用户显式传入 `--yes` / `-y` 标志（专供受控 CI/CD 流水线使用）时，才允许跳过交互确认。
2. **`requires_editor` 权限显式暴露**：
   - 确认信息必须清晰展示：包名与精确版本、来源仓库或索引 URL、归档 SHA-256 校验结果、目标入口脚本路径以及 `"requires_editor"` 布尔状态。
   - 若工具清单声明 `"requires_editor": true`，CLI 与编辑器弹窗均须以高危警告样式标出——该工具将以短生命周期 `--headless --editor` 模式启动并拥有完整的 `EditorInterface` 能力，提示开发者仅在完全信任来源时放行。

### 2.3 边界 3：供应链完整性、路径防穿越、CAS 信任域隔离与 `is_link()` 删除守卫

1. **双层 SHA-256 加密哈希校验（防 Tag 篡改、归档漂移与缓存投毒）**：
   - **归档级 SHA-256**：下载任何 ZIP 归档后，在解压之前必须比对 `godot-lock.json` 中记录的 `archive_sha256`；对 Release Asset 等不可变归档，不匹配立即删除暂存文件并以退出码 `5` 中止；对 GitHub Tag Archive，若归档哈希因上游重压缩漂移，须结合 `commit_sha` 与全量文件级 SHA-256 校验区分“重压缩漂移（WARN）”与“内容篡改（退出码 `5`）”。
   - **文件级 SHA-256（CAS 完整性）**：直接复用 Godot 4.7.2 原生 C++ `HashingContext.HASH_SHA256`（mbedTLS），所有写入和读取自全局/分卷内容寻址存储（CAS）的文件均以其内容 SHA-256 哈希索引；`ci-install` 与 `store verify` 对关键路径执行摘要核验，防止共享存储被本地外部程序静默损坏。
2. **ZIP 解压路径规范化、防穿越与资源耗尽防护（Zip Slip & Zip Bomb）**：
   - 使用 `ZIPReader` 读取条目时，落盘前必须对每个条目执行严格边界检查：
     - 严禁包含 `..` 路径段（包括 Windows 反斜杠 `..\` 或混合分隔符）、绝对路径前缀（`/`、`\`、盘符如 `C:`）以及空字节/控制字符；
     - 拦截归档内仅大小写不同的重复路径（防 macOS/Windows 静默覆盖）及 Windows 保留设备名（`CON`/`PRN`/`AUX`/`NUL` 等），校验路径长度防 Windows `MAX_PATH` 溢出；
     - 强制执行单文件解压上限、总解压体积上限与最大条目数上限，防止 `ZIPReader.read_file()` 全量读入内存触发 Zip Bomb OOM；
     - 拼接 `subfolder` 剥离规则后的最终目标绝对路径，必须通过前缀边界断言严格落在 `res://addons/<pkg>/` 或沙箱暂存目录之内。
3. **凭据重定向保护、CAS 信任域隔离与硬链接只读保护**：
   - 私有源下载必须设置 `HTTPRequest.max_redirects = 0` 手动跟随重定向，跨 Host 跳转（如 GitHub 重定向至对象存储 CDN/S3）时强制剥离 `Authorization` 与 `Cookie` 头，防止 Token 泄露。
   - 全局与按卷分立的 `store_dir` 必须限定为**当前操作系统用户独占读写**（POSIX 目录 `0700`、文件只读 `0444`/`0400`；Windows ACL 仅允许当前用户访问），并配备 `<store>/.lock` 跨进程锁，严禁配置在多用户共享可写目录。
   - 通过硬链接（`hardlink`）物化至 `res://addons/<pkg>/` 的第三方源文件落盘后保持只读保护，防止开发者误编辑反向污染全局 CAS；Windows 卸载只读硬链接后须立即对 CAS 实体补回只读属性；确需本地调试修改时，强制先通过 `gdpm eject <pkg>` 解除硬链接转为独立可写副本。
4. **强制 `DirAccess.is_link()` 删除守卫（防 `godot-ai` #185 删库事故）**：
   - 任何卸载、覆盖升级、回滚或清理流程在触碰目标目录前，**必须先调用 `DirAccess.is_link(path)`**。
   - 一旦返回 `true`（覆盖 Unix Symlink 与 Windows NTFS Directory Junction），**严禁递归遍历其子目录或删除内部文件**；必须直接移除重解析点本身——POSIX 调用 `DirAccess.remove_absolute(path)`，Windows 目录联接调用 `cmd /c rmdir "<path>"`（底层 `RemoveDirectoryW` 仅卸载联接点），绝不穿透源目录。

### 2.4 边界 4：禁止任意 `postinstall` 钩子，仅允许白名单 `executable_paths`

1. **永久禁用任意安装后执行钩子**：
   - 与 npm/pnpm 不同，`gdpm` **不提供也不执行**包清单中的 `preinstall`、`install`、`postinstall` 任意脚本钩子，从根源切断“执行 `install` 即自动中招”的供应链攻击路径。
2. **受限的 `executable_paths` 权限白名单**：
   - Godot `ZIPReader` 解压归档不会保留 POSIX 可执行权限位（`+x`），而包含 C++ GDExtension 原生辅助工具或平台 CLI 的插件在 macOS/Linux 上需要可执行位才能正常运行。
   - 为此，`godot.json` 仅开放受限声明字段 `"executable_paths"`（例如 `["bin/linux/helper_tool"]`）：
     - 数组中的每一项均须通过与 ZIP 解压同等严格的相对路径防穿越校验，严禁指向包根目录之外；
     - 安装时须向用户明示白名单条目并经确认（编辑器内勾选、CLI 确认或锁定审计）；
     - `gdpm` 内核仅对通过校验的白名单文件补全 POSIX `+x` 权限位，**绝不在安装阶段自动执行任何二进制文件**。

---

## 3. 分阶段实施路线图（3-Phase Roadmap） `[基线规范]`

为降低工程复杂度、尽快交付可用闭环并有序叠加高级能力，`gdpm` 与 `gdx` 按三个阶段渐进实施。

### 3.1 阶段演进与模块依赖图

```mermaid
flowchart LR
    subgraph P1["Phase 1: Shared Spec, GDScript MVP & C++ CLI Core"]
        M1["manifest & lockfile (v1) + GdpmResult"]
        M2["registry: GitHub Direct + Redirect Guard"]
        M3["installer: ZIP Guard + Staging+Swap"]
        M4["editor_bridge: Coalesced Reload (#83)"]
        M5["GDScript MVP & libgdpm_core C++ CLI"]
        M1 --> M2 --> M3 --> M4 --> M5
    end

    subgraph P2["Phase 2: CAS, Solver, GDExtension, Godot_mono & gdx"]
        M6["resolver: SemVer + Source/Flavor Conflict"]
        M7["registry: GitHub Static JSON Index"]
        M8["cas_store: SHA-256 CAS + Lock + Sharded Index"]
        M9["linker: OS Syscall & Batch + is_link Guard"]
        M10["GDExtension (godot-cpp) & Godot_mono C#"]
        M11["gdx_runner, pack, eject & Lifecycle CLI"]
        M6 --> M8 --> M9
        M7 --> M6
        M9 --> M10
        M9 --> M11
    end

    subgraph P3["Phase 3: Rust/Node/Python/Go, libgodot, WASM, Docker & Store Bridge"]
        M12["Rust / Node.js / Python / Go (cgo+wazero) SDKs"]
        M13["libgodot Host, gdpm.wasm & Docker OCI Images"]
        M14["store ops, export-prepare & 11-Target Conformance CI"]
        M15["Legacy AssetLib & Asset Store Beta Bridge"]
        M12 ~~~ M13 ~~~ M14 ~~~ M15
    end

    M5 --> M6
    M5 --> M7
    M10 --> M12
    M10 --> M13
    M11 --> M14
    M7 --> M15
```

### 3.2 Phase 1：MVP 核心与 GitHub 仓库直连

**阶段目标**：在 Godot 4.7.2 上打通“声明清单 -> 锁定版本 -> 安全下载解压 -> 编辑器安全热重载”的最小可用闭环。

| 核心交付物 | 对应模块（见 [总体架构](./architecture.md)） | 关键技术要点 |
| --- | --- | --- |
| `godot.json` 与 `godot-lock.json`（v1）及 Draft 2020-12 Schema 校验 | `manifest`, `lockfile` | 确定性键排序输出、内置离线 JSON Schema 校验与 RFC 6901 诊断、归档 SHA-256 记录 |
| GitHub 仓库直连适配器 | `registry` | `owner/repo` Releases/Tags 解析、Raw `godot.json` 预读、Release 附件/Tag Archive ZIP 选择 |
| 安全下载与解压流水线 | `installer` | `HTTPRequest`（`accept_gzip`, `use_threads`, `TLSOptions`, 鉴权 `max_redirects = 0`）、桌面端 `DirAccess.create_temp("gdpm_", true)` / 非桌面回退 `user://.gdpm_tmp/`、ZIP 路径防穿越/Zip Bomb/大小写校验、单层包裹目录与 `subfolder` 剥离、自动写入 `.godot_pm/.gdignore` |
| 编辑器热重载与配置持久化控制器 | `editor_bridge` | 仅在 `Engine.is_editor_hint()` 为真时调用 `EditorInterface`；遵循 `not fs.is_scanning()` -> `fs.scan()` -> `await fs.filesystem_changed` 时序（避开 `godot-ai` #83）；安全合并 `project.godot` `[editor_plugins]` 且绝不写无 `.godot/` 项目或 `override.cfg` |
| 纯 GDScript MVP 与 `libgdpm_core` C++ 无运行时 CLI 基座 | `cli`, `core_cpp` | `init`、`install`、`ci-install`、`validate`、`schema`；底部面板与安装前审阅弹窗；`gdpm_c_api.h` C ABI 与无运行时单文件二进制雏形 |

**Phase 1 验收标准（Acceptance Criteria）**：

1. 在 macOS、Windows、Linux 桌面端（Godot 4.7.2）通过 GitHub 直连成功安装并锁定包含 `subfolder` 的第三方插件，且 `.godot_pm/.gdignore` 自动生成。
2. 构造篡改后的归档 SHA-256 与含 `../escape.gd` 的恶意 ZIP，安装流水线均能在落盘前拦截并返回退出码 `5`。
3. 安装携带新 `class_name` 的插件后，在编辑器内启用不出现“静默加载失败”（#83）；在全新未打开过的项目（无 `.godot/`）执行无头安装不会触发 `is_cmdline_mode` 崩溃。
4. 新增第三方插件默认保持未启用状态，必须经安装前文件树审阅后才落盘。

---

### 3.3 Phase 2：CAS 存储引擎、扁平化 SemVer 求解、`gdx` 与 `gdpm pack`

**阶段目标**：上线 pnpm 式零磁盘冗余存储引擎、传递性依赖单版本冲突治理以及类 `npx` 零污染临时工具生态。

| 核心交付物 | 对应模块 | 关键技术要点 |
| --- | --- | --- |
| 扁平化单版本 SemVer + 来源冲突求解器 | `resolver` | 递归读取传递依赖、来源一致性校验、版本区间求交、空交集与跨源冲突链路诊断、`overrides` 显式裁决，杜绝 `Class "..." hides a global script class` |
| GitHub 静态 JSON 索引适配器与认证重试 | `registry` | 单次 HTTPS GET 内联/分片索引解析、`GITHUB_TOKEN` / `.gdpmrc` 鉴权、手动重定向剥离鉴权头、ETag 缓存与指数退避重试 |
| 文件级 SHA-256 CAS 与按卷自动分库 | `cas_store` | `<store>/files/<sha256_prefix>/...` + `.lock` + `index.json`、跨平台默认路径与按挂载点/盘符同卷自动分库、跨进程并发锁、用户独占目录权限 |
| 混合链接与批量物化引擎 | `linker` | `import_method = "auto"` 批量降级链：`clone`（APFS `cp -c` / Btrfs `cp --reflink=always`）-> `hardlink`（Windows 批量 `mklink /H` / POSIX 批量 `ln`，规避 1024 上限与 FAT/exFAT）-> `copy`；`virtual_link` 与 `link: true`（Windows `mklink /J` 目录联接 + POSIX `DirAccess.create_link()`）；强制 `DirAccess.is_link()` 防误删守卫；只读保护与 `gdpm eject <pkg>` |
| 类 `npx` 临时工具运行器 `gdx` | `gdx_runner` | 三层解析（本地 -> 全局缓存 + CAS -> 远程按需）；三种零污染模式（外部 `SceneTree` 脚本动态 `load()` 规避 #80319、`load_resource_pack(..., false)` 规避 #96298、`requires_editor` 短生命周期无头编辑器）；`--` 参数透传（规避 #114461）；`OS.execute_with_pipe()` + `Thread` 与 Windows `*_console.exe` 适配；远程确认与 `--yes` |
| GDExtension、`Godot_mono` C# 与 Agent MCP 接入 | `targets/gdextension`, `bindings/csharp`, `cli` | `godot-cpp` 原生扩展（缺失自动回退 GDScript）、C# `EditorPlugin` + `.csproj` 协同；内建 `gdpm mcp`（10 工具 + `plan_hash`）与 `--dry-run`/`--fields`/`remediation` |
| 插件打包器与完整生命周期 CLI | `cli`, `installer` | `gdpm pack`（检查 `plugin.cfg`、`.uid`/`.import`、`executable_paths` 与路径安全）、`eject`、`add`/`remove`/`update`/`list`/`outdated` 与可选薄壳脚本 |

**Phase 2 验收标准（Acceptance Criteria）**：

1. 在同一磁盘卷的两个 Godot 项目中安装同一大体积包：APFS/Btrfs 命中 `clone`（无额外物理块占用且写时隔离），NTFS/ext4 命中 `hardlink`（Windows 无需管理员权限或开发者模式），且两项目各自的 `.import`/`.uid` 互不污染。
2. 卸载或升级指向本地插件源码的 Windows Directory Junction（`mklink /J`）或 macOS/Linux Symlink 时，仅移除链接节点，目标源目录内所有文件 100% 完好无损（彻底防 #185）。
3. 构造菱形传递依赖冲突（A 依赖 C `^1.0.0`，B 依赖 C `^2.0.0`），求解器在落盘前中止并清晰打印冲突链；配置 `overrides` 后能按指定版本成功收敛。
4. `gdx` 运行外部脚手架时不污染 `res://addons/` 与全局类缓存，完整透传 `--` 后参数与非零退出码；编辑器内运行可实时流式打印日志并支持中途取消。

---

### 3.4 Phase 3：CI/CD 深化、存储运维、导出解引用与官方商店桥接

**阶段目标**：完善企业级 CI/CD 协作规范、长期 CAS 存储治理工具、跨平台导出兜底保障以及 Godot 官方商店生态衔接。

| 核心交付物 | 对应模块 | 关键技术要点 |
| --- | --- | --- |
| 多语言 SDK、嵌入式 `libgodot`、WASM 与 Docker 容器 | `bindings/*`, `targets/*`, `docker/` | 交付 Rust（手工 C ABI `bindings/rust/`）、Node.js（CLI 桥接 `bindings/nodejs/`）、Python（`ctypes` `bindings/python/`）、Golang（`cgo` + `!cgo` 存根 `bindings/go/`）、C#（P/Invoke `bindings/csharp/`）；`libgodot` 符号探测；`gdpm.wasm`（Web OPFS 演练场）；非 root 多阶段 Docker 镜像（`debian:bookworm-slim` 与 Godot 4.7.2 无头 CI 镜像） |
| 标准化两步法 CI/CD 与十一端一致性矩阵 | `cli`, CI 矩阵 | 固化 `ci-install` -> `godot --headless --import` -> test -> `export-prepare` -> `--export-release` 与容器化 CI 模板（规避 #123343），通过 11 端 Cross-Runtime Conformance 套件校验字节级一致 |
| CAS 存储运维三件套与导出解引用 | `cas_store`, `linker`, `cli` | `store status`/`verify`/`prune`（Reflink+Hardlink 可达性 GC + 10 分钟保护窗口）；`gdpm export-prepare`（防 macOS #109075 与大小写 #119526） |
| 官方生态兼容与桥接适配器 | `registry` | 上线旧版官方 Asset Library（`https://godotengine.org/asset-library/api`）存量兼容适配器；支持在 GitHub 静态索引中桥接新版 Asset Store URL 并补全依赖与哈希；持续追踪 `store.godotengine.org/api/v1` Beta 接口修复与公开 JSON API 文档进展，就绪后平滑切换原生适配器 |

**Phase 3 验收标准（Acceptance Criteria）**：

1. GitHub Actions（Linux + Windows + macOS 矩阵）在无预先 `.godot/` 缓存状态下，全自动执行两步法流水线并完成测试与 Release 导出，无 #123343 退出异常。
2. 在 macOS 导出含 `.gdextension` 且启用 `virtual_link` / `link: true` 的项目时，经 `export-prepare --dereference` 处理后 `.app` 包动态库完整可用（规避 #109075），且能提前检出大小写差异（#119526）。
3. 人工篡改 CAS 内单个文件后，`store verify` 能准确报错并定位哈希；在 APFS Reflink 与 NTFS Hardlink 环境下执行 `store prune`，能准确清理已删除项目的孤立对象且不误删活跃项目引用的文件。
4. 可通过旧版 AssetLib 适配器检索并安装存量 Godot 4.x 插件，同时可通过 GitHub 静态索引桥接条目引用新版 Asset Store 资产并校验 SHA-256。

---

## 4. RFC 设计决策登记表（已评审定稿）

> 本节汇总针对 8 项工程空白、架构审查修订、多入口与 AI Agent 集成（RFC-01 ~ RFC-08）的最终拍板结论，全部状态已更新为 **`已确认`**。

| RFC 编号 | 议题与对应空白 | 详细设计文档 | 核心权衡 | 最终确认方案 | 状态 |
| --- | --- | --- | --- | --- | --- |
| **RFC-01** | `godot-lock.json`（v1）与 GitHub 静态索引 `index.json` 精确 Schema | [清单与依赖解析](./manifests-and-resolution.md)、[多注册表适配器](./registries.md) | 锁文件体积与哈希性能 vs 离线逐文件 CAS 校验确定性；单索引 vs 分片索引 | 锁文件固定 `lockfile_version: 1`，**文件级哈希统一采用原生 C++ SHA-256**（替代 SHA-512），补充 `extraction.exclude` 与来源一致性元数据；静态索引同时支持 `inline` 与 `sharded` 布局 | 已确认 |
| **RFC-02** | 完整 CLI 生命周期子命令、退出码体系与可选 Thin Shell Shims | [CLI 规范与 CI/CD](./cli-and-ci.md) | 最小指令集 vs 完整类 npm 体验；`--json` 与 `gdx` 参数边界 | Phase 1 落地 `init`/`install`/`ci-install`，Phase 2 补齐全部生命周期命令；提供可选 `gdpm`/`gdx` 薄壳并统一 `gdx` 参数透传规则；`--json` 固定输出单 JSON 结果对象（日志走 `stderr`） | 已确认 |
| **RFC-03** | 私有仓库鉴权、重定向安全、API 限流缓存与私有 SSH Git 回退 | [多注册表适配器](./registries.md) | 纯引擎零外部依赖 vs 企业私有 SSH 仓库；重定向 Token 泄露与 Tag Archive 漂移 | 优先 HTTPS + `GITHUB_TOKEN`/`.gdpmrc`（INI）+ ETag 缓存与指数退避；强制 `max_redirects = 0` 手动剥离跨域名 `Authorization` 头；Tag Archive 失配时结合 `commit_sha` 与文件级 SHA-256 区分重压缩漂移；私有 SSH 按需调用 `git` | 已确认 |
| **RFC-04** | APFS / Btrfs CoW Reflink 下的 `store prune` 垃圾回收与并发安全 | [CAS 存储与链接引擎](./storage-and-linking.md) | Reflink 不增加 `st_nlink`；多进程并发读写 `index.json` 与 `prune` 竞态 | 在 CAS `index.json` 维护项目引用表 + `st_nlink > 1` 双重护栏 + 14 天 TTL；补齐 `<store>/.lock` 跨进程锁、`index.json` 原子写替换及 10 分钟活跃写入保护窗口 | 已确认 |
| **RFC-05** | 全新 Godot 4.7.2 项目的 `addons/gdpm/` 引导安装与自举安全 | [CLI 规范与 CI/CD](./cli-and-ci.md) | 仓库洁净度 vs CI 零外部引导确定性；编辑器内自更新风险 | 提供一次性引导下载（方式 A）与 Vendored 提交（方式 B，企业/CI 推荐），`.gitignore` 模板清晰区分两者；禁止在编辑器内热升级 `gdpm` 自身 | 已确认 |
| **RFC-06** | `EditorPlugin` GUI 布局与安装前审阅交互细节 | [CLI 规范与 CI/CD](./cli-and-ci.md) | 底部面板 vs 侧边栏；可勾选文件树与确定性锁文件一致性 | 主界面采用底部 4-Tab 面板；新增/升级第三方包强制弹出文件树审阅框且默认关闭启用，取消勾选的排除项同步写入 `godot.json` 的 `exclude` 与 `godot-lock.json` 的 `extraction.exclude` | 已确认 |
| **RFC-07** | 一核十一端多入口架构（C++ 无运行时二进制 / Rust / Node.js / Python / Golang / C# `Godot_mono` / Godot C++ GDExtension / `libgodot` / WASM / Docker / 纯 GDScript） | [总体架构](./architecture.md)、[核心模块接口契约](./module-contracts.md) | 多语言与容器生态覆盖 vs 避免重复实现与协议漂移；原生/容器/WASM 供应链与沙箱边界 | 以同源 C++20 `libgdpm_core` + 稳定 C ABI（`gdpm_c_api.h`）统一支撑前 10 端（含 Go `cgo`/`wazero` 双模、`libgodot` 进程内托管与非 root 只读 Docker OCI 镜像），以 100% 协议对等纯 GDScript 兜底第 11 端；原生二进制与镜像强制附带 SHA-256/SBOM/签名，容器遵循非 root + `--cap-drop=ALL` + 零凭据落层，并通过十一端一致性套件保证字节级一致 | 已确认 |
| **RFC-08** | AI Agent 友好接入体系（Agent-First CLI / 内建 MCP Server / `SKILL.md` / Code Mode） | [AI Agent 友好架构规范](./agent-integration.md)、[CLI 规范](./cli-and-ci.md) | Agent 自治编排效率 vs 上下文膨胀与越权执行风险 | CLI 强制非 TTY 零挂起 + `--fields`/`--limit`/`--dry-run` + `remediation`；C++ 二进制内建 `gdpm mcp`（10 工具 + 按需 Resources + `plan_hash` 两阶段提交 + `--read-only`）；分发渐进式 `skills/gdpm/SKILL.md`；通过 `gdpm schema` 导出 `.d.ts`/`.pyi`/JSON Schema 支持 Code Mode（严禁绕过 `auto_enable: false` 与凭据脱敏） | 已确认 |

### 工程实现与验收状态

上述 8 项 RFC 已合入代码库与文档，并通过 `python3 scripts/verify_local.py`（静态审计、Release `T1–T93` 与 ASan/UBSan `T1–T93`）校验。
