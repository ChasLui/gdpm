# 系统架构与 Godot 4.7.2 多入口引擎协同设计

> 返回总览：[README.md](../README.md) · [文档中心](./README.md) | 关联文档：[清单与依赖解析](./manifests-and-resolution.md) · [存储与链接引擎](./storage-and-linking.md) · [多注册表适配器](./registries.md) · [`gdx` 运行器](./gdx-runner.md) · [CLI 与 CI/CD](./cli-and-ci.md) · [安全与路线图](./security-and-roadmap.md) · [高性能架构](./performance.md) · [核心模块接口契约](./module-contracts.md) · [测试与验收矩阵](./testing-and-verification.md)

本文定义 `gdpm` 与 `gdx` 的**多入口纯引擎内核架构（一核十一端）**、十一类运行与语言生态（无运行时 C++ 二进制、Rust、Node.js、Python、Golang、C# `Godot_mono`、Godot C++ GDExtension、`libgodot` 嵌入式引擎库、WASM、Docker OCI 容器、纯 GDScript）的协同边界、目录与产物布局、四步安装/卸载/热重载生命周期，以及针对 **Godot 4.7.2** 运行时特性的工程不变式与已知 Issue 规避矩阵。

> [!NOTE]
> **规范归属说明（已评审定稿）**：
>
> - **基线规范（Baseline Spec）**：声明式清单、单版本扁平化求解、按卷分库 CAS、四步热重载与安全红线。
> - **多入口演进定稿（RFC-07）**：由单一 GDScript 双入口升级为“同源 C++20 零运行时核心（`libgdpm_core` + 稳定 C ABI `gdpm_c_api.h`）+ 100% 协议对等纯 GDScript 兜底内核”的一核十一端架构。核心本身不依赖任何外部重型运行时，同时通过薄绑定与 OCI 镜像无缝融入 Rust / Node.js / Python / Golang / C# / `libgodot` / WASM / Docker 全栈工具链。

---

## 1. 多入口纯引擎内核架构（一核十一端）

### 1.1 十一大运行形态与入口矩阵

所有十一类入口共享同一套 `godot.json` / `godot-lock.json`（v1）/ CAS 存储 / `GdpmResult` 错误码 / `--json` 信封规范，严禁在各语言绑定或容器包装中重复实现依赖求解、哈希校验或 CAS 逻辑：

| 入口形态 | 编译与运行载体 | 核心内核路径 | 文件系统与引擎协同能力 | 典型适用场景 |
| --- | --- | --- | --- | --- |
| **1. 无运行时二进制（C++ CLI）** | 独立静态/零依赖 C++20 单文件二进制（`gdpm` / `gdx`） | 直调 `libgdpm_core`（内置 OS TLS/HTTPS、ZIP、硬件 SHA-256、求解器与 CAS） | **直调 OS 系统调用**（`clonefile()` / `FICLONE` / `CreateHardLinkW` / Junction，零子进程派生） | 极速本地终端、**无需预装 Godot 的 CI Step 1**、大型 Monorepo |
| **2. Godot (C++) 原生扩展（GDExtension）** | `godot-cpp` 封装 `libgdpm_core`（`.dylib`/`.so`/`.dll` + `gdpm.gdextension`） | 同源 `libgdpm_core` 经 GDExtension 暴露 `GdpmCore` 类 | 直调 OS 系统调用 + 独立 C++ 线程池（不争用 Godot `WorkerThreadPool`） | 标准版 Godot 4.7.2 编辑器 GUI 与无头模式最高性能运行 |
| **3. `libgodot` 嵌入式引擎宿主** | 按需动态加载 Godot 4.7.2 `libgodot` 共享库（`libgodot_create_godot_instance`） | `libgdpm_core` + 进程内嵌入式 Godot 实例 | 独立 C++/Rust/Go/Python/Node.js/C# 进程可在**进程内直接执行资源预导入或运行 `gdx` 脚本**，无需外部 `godot` 可执行文件（缺失 `libgodot` 时自动回退外部 `godot --headless`） | 单二进制一体化 CI Runner、嵌入式工具链与零子进程 `gdx` |
| **4. C# 版本（`Godot_mono` / .NET）** | C# `EditorPlugin` + `Gdpm.Bindings`（NuGet / 本地引用） | 编辑器内优先调用 GDExtension `GdpmCore`，独立进程 P/Invoke `gdpm_c_api.h` | 复用原生 C++ 系统调用；支持 `engine_flavor: "mono"` 校验、`.csproj` 协同与 `dotnet build` 触发 | Godot 4.7.2 .NET（`Godot_mono`）项目与 C# 插件生态 |
| **5. Rust 生态绑定（`gdpm-rs`）** | `gdpm-sys`（`bindgen` 自动生成）+ 安全 Rust crate `gdpm` | 静态或动态链接 `libgdpm_core` C ABI（可选启用 `libgodot` feature） | 零开销 FFI 直调原生内核，原生融入 `godot-rust`（`gdext`）与 Cargo 工作区 | Rust 游戏插件作者、Cargo 自动化构建脚本与高性能自定义 CLI |
| **6. Node.js 生态绑定（`@gdpm/core`）** | N-API 原生扩展（预编译 prebuild，冷门平台自动回退 `gdpm.wasm`） | N-API 封装 `gdpm_c_api.h`（异步 `napi_async_work` 不阻塞事件循环） | 支持 `npx gdpm` / JS/TS API 调用，复用原生 C++ 性能与 CAS 存储 | 前端/Web 游戏工具链、Electron 编辑器、GitHub Actions JS 生态 |
| **7. Python 生态绑定（`gdpm` wheel）** | `nanobind` / `cffi` 预编译二进制 wheel（零编译器安装） | 封装 `gdpm_c_api.h`（耗时操作释放 GIL 实现真多核并发） | 原生 Python API + CLI 入口，零依赖对接游戏资产管线 | Blender / Maya / Houdini 等 DCC 资产导出管线与 Python CI 自动化 |
| **8. Golang 生态绑定（`gdpm-go`）** | 标准 Go module（双模式：`cgo` 直调原生静态库，或 `CGO_ENABLED=0` 下内嵌 `wazero` 零 CGO 运行 `gdpm.wasm`） | `cgo` 封装 `gdpm_c_api.h` 或纯 Go `wazero` WASI 沙箱执行同源内核 | 支持 `context.Context` 取消传播与并发 goroutine；零 CGO 模式可编译为纯静态 Go 二进制 | 云原生构建编排器、Kubernetes Operator、自研 DevOps CLI 与游戏后端工具链 |
| **9. WebAssembly（WASM / WASI）** | `libgdpm_core` 编译为 `gdpm.wasm`（Emscripten Web 与 WASI Preview 2 双目标） | 同源 `libgdpm_core`（`wasm32` 条件编译替换网络与 FS 后端） | 网络走 Fetch / WASI HTTP；FS 走 OPFS/IndexedDB 或 WASI 虚拟目录，物化自动降级为 `copy` | Godot 4.7.2 Web 编辑器、浏览器注册表预览、WASI 沙箱化云端 CI |
| **10. Docker / OCI 容器镜像** | 官方多架构（`linux/amd64`、`linux/arm64`）双变体 OCI 镜像：`gdpm:slim`（`scratch`/`distroless`，`< 15 MB`）与 `gdpm:godot-4.7.2`（含无头 Godot / 可选 `.NET` 与 `libgodot`） | 容器内直接运行静态链接无运行时 C++ 二进制（复用 `libgdpm_core`） | 原生支持 BuildKit `--mount=type=cache` 挂载共享 CAS 卷；检测 OverlayFS 跨层边界自动切换同卷硬链接或降级 `copy`，默认非 root 只读根文件系统运行 | 标准化 CI/CD Runner（GitHub/GitLab/Buildkite）、Kubernetes 构建集群、隔离化 `gdpm mcp` 服务 |
| **11. 纯 GDScript 入口（零编译兜底）** | 纯 GDScript 内核（`addons/gdpm/core/*.gd` + `plugin.gd` + `cli.gd`） | 完整实现同一套规范的纯 GDScript 引擎原生内核 | Godot 4.7.2 原生 `HTTPRequest`（GH-121759）/`ZIPReader`/`HashingContext.HASH_SHA256` + 跨平台批处理原语 | 未预编译原生二进制的平台（如 Android 编辑器）或纯脚本零信任审计模式 |

### 1.2 为何采用“同源 C++20 核心 + 稳定 C ABI + 纯 GDScript 兜底”

1. **一处核心实现、SSOT 元数据驱动、十一端零漂移**：所有复杂算法（SemVer/MRV 求解器、跨源与 Flavor 冲突检测、SHA-256 CAS、并发锁、Staging+Swap、Zip 防穿越）仅在 `libgdpm_core`（C++20）与兜底纯 GDScript 中各实现一套，且**错误码枚举、退出码映射、Draft 2020-12 JSON Schema 静态字节与 Conformance Fixtures 全部由单一元数据真值源（SSOT Codegen）自动生成**（禁止手工双写常量与正则），再经十一端一致性套件强制校验；Rust / Node.js / Python / Golang / C# / GDExtension / WASM / Docker 均只是薄绑定或容器分发层，彻底杜绝多语言维护分裂。
2. **`libgodot` 进程内托管与容器化打通最后 1 公里**：传统外部工具完成依赖物化后仍需派生外部 `godot --headless --import` 进程；接入 `libgodot` 宿主桥接后，具备 `libgodot` 的 C++/Rust/Go/Python/Node.js/C# 宿主或 `gdpm:godot-4.7.2` 容器镜像可在同一进程或单阶段容器内完成预导入与 `gdx` 执行（不具备 `libgodot` 时透明回退至外部 `godot --headless`）。
3. **零强制外部运行时与 100% 兜底**：使用独立 C++ 二进制或 `< 15 MB` `scratch` 容器不需要装 Node.js / Python / Rust / Go / .NET；而若在纯 Godot 环境下缺少对应平台二进制，纯 GDScript 内核立即无缝接管。

### 1.3 总体系统架构图（多入口一核十一端）

```mermaid
flowchart TD
    subgraph NativeTargets["引擎与无运行时入口"]
        NativeCLI["1. 无运行时 C++ 二进制 (gdpm / gdx)"]
        GDCpp["2. Godot C++ GDExtension"]
        LibGodot["3. libgodot 嵌入式引擎宿主"]
        GDMono["4. C# Godot_mono (.NET)"]
    end

    subgraph LangTargets["多语言 SDK、Web、容器与脚本入口"]
        RustSDK["5. Rust Crate (gdpm-rs / gdext)"]
        NodeSDK["6. Node.js N-API (@gdpm/core)"]
        PySDK["7. Python Wheel (gdpm)"]
        GoSDK["8. Golang Module (gdpm-go: cgo / wazero)"]
        WasmEntry["9. WASM (Web Editor / WASI)"]
        DockerEntry["10. Docker OCI (scratch slim / godot-ci)"]
        GDScriptEntry["11. 纯 GDScript 兜底 (EditorPlugin + cli.gd)"]
    end

    subgraph ABILayer["统一适配与契约层 (Shared Protocol & C ABI)"]
        CABI["稳定 C ABI (gdpm_c_api.h) & GdpmResult"]
        FallbackRouter["运行时探测路由 (优先原生 C++，缺失回退 GDScript)"]
    end

    subgraph Core["同源双实现内核 (libgdpm_core C++20 / Pure GDScript)"]
        Manifest["manifest & lockfile (godot.json / godot-lock.json)"]
        Resolver["resolver (单版本扁平化 SemVer + 来源/Flavor 求解)"]
        Registry["registry (RegistryAdapter 多注册表路由)"]
        Installer["installer (下载 / 校验 / Staging+Swap 流水线)"]
        CAS["cas_store (SHA-256 文件级 CAS 与按卷分库)"]
        Linker["linker (OS Syscall / 批处理 / WASM Copy 引擎)"]
        Bridge["editor_bridge (热重载 / project.godot / .csproj / libgodot)"]
        GdxRunner["gdx_runner (三层解析 / 隔离执行 / 实时管道)"]
    end

    subgraph External["外部注册表与平台资源"]
        RegGH["GitHub 静态索引 / 仓库直连"]
        RegLegacy["旧版 AssetLib API"]
        RegStore["新版 Asset Store (Beta 桥接/预留)"]
        VolStore["全局/分卷 CAS 存储 (.gdpm-store)"]
        GdxCache["gdx 临时缓存 (OS.get_cache_dir)"]
        ProjAddons["项目依赖根目录 (res://addons/)"]
        ProjCfg["project.godot / .csproj / EditorFileSystem"]
    end

    NativeCLI --> CABI
    GDCpp --> CABI
    LibGodot --> CABI
    GDMono --> CABI
    RustSDK --> CABI
    NodeSDK --> CABI
    PySDK --> CABI
    GoSDK --> CABI
    WasmEntry --> CABI
    DockerEntry --> NativeCLI
    GDScriptEntry --> FallbackRouter
    CABI --> Installer
    CABI --> GdxRunner
    FallbackRouter --> Installer
    FallbackRouter --> GdxRunner

    Installer --> Manifest
    Installer --> Resolver
    Installer --> Registry
    Installer --> CAS
    Installer --> Linker
    Installer --> Bridge

    Resolver --> Manifest
    Resolver --> Registry
    GdxRunner --> Registry
    GdxRunner --> CAS
    GdxRunner --> Linker

    Registry --> RegGH
    Registry --> RegLegacy
    Registry --> RegStore
    CAS --> VolStore
    Linker --> VolStore
    Linker --> ProjAddons
    GdxRunner --> GdxCache
    Bridge --> ProjCfg
```

---

## 2. 推荐目录与产物布局

### 2.1 项目根目录与全局/分卷存储布局（基线规范）

在接入 `gdpm` 与 `gdx` 的研发环境中，存储与工作目录按**作用域**和**磁盘卷边界**严格分层：

```text
<system_or_volume_store>/          # 全局/分卷内容寻址存储（按卷自动定位，支持 store_dir 显式覆盖）
│                                  # 默认路径：Windows ~/AppData/Local/gdpm/store
│                                  #          macOS   ~/Library/gdpm/store
│                                  #          Linux   ~/.local/share/gdpm/store
│                                  # 同卷分库：D:\.gdpm-store 或 <mount>/.gdpm-store 或 .godot_pm/store
├── files/<sha256_prefix>/...      # 按单个文件内容 SHA-256 哈希去重存储的不可变文件实体（原生 C++ HashingContext）
├── trees/<tree_sha256>/...        # 可选包级只读预装配树（供 macOS APFS cp -c -R / Linux Reflink 毫秒级整树克隆）
├── projects/<proj_hash>.json      # 按项目分片的引用登记表（单项目小文件原子写，避免全局锁竞争）
├── .lock                          # 跨进程并发锁文件（保护 projects 聚合与 prune 一致性）
└── index.json / index.bin         # 全局对象索引（JSON 权威真值 + store_var(..., false) 二进制加速镜像）
```

```text
<gdx_ephemeral_cache>/             # gdx 临时工具缓存（由 OS.get_cache_dir() 定位，如 ~/.cache/godot/gdpm_dlx/）
├── .gdignore                      # 空文件，阻止任何意外扫描进入编辑器资源树
├── packages/<pkg>@<ver>/          # 通过 CAS Reflink/Hardlink 快速装配的可运行工具目录
└── metadata.json                  # 缓存有效期与 SHA-256 摘要校验记录
```

```text
<project_root>/
├── project.godot                  # 引擎主配置（[editor_plugins] 由 editor_bridge 安全合并保存）
├── godot.json                     # 项目依赖清单（对标 package.json，提交至 Git）
├── godot-lock.json                # 确定性依赖锁文件（lockfile_version: 1，提交至 Git）
├── .gitignore                     # 忽略 .godot/、.godot_pm/ 与受管第三方 addons/（含链接/联接）
├── .gitattributes                 # 统一 LF 换行符并配置 Git LFS 追踪大体积二进制资产
├── .godot_pm/                     # 项目本地临时工作区与按需降级存储（被 Git 忽略）
│   ├── .gdignore                  # 空文件（强制自动生成），阻止 Godot 编辑器扫描缓存触发冲突
│   ├── project.lock               # 项目级写锁（协调 CLI / MCP Server / 运行中编辑器的并发修改）
│   ├── reload_signal.json         # 外部 CLI/MCP 落盘后通知驻留 EditorPlugin 安全热重载的信号文件
│   ├── cache/                     # 默认 cache_dir，存放注册表元数据缓存（ETag/索引分片）
│   ├── store/                     # 跨卷回退或 virtual_link 局部虚拟存储层
│   └── tmp/                       # 非桌面平台回退或受控暂存目录
└── addons/                        # 受管依赖扁平化安装根目录（res://addons/）
    ├── gdpm/                      # 包管理器内核、EditorPlugin 与 cli.gd 入口
    ├── dialogue_manager/          # 第三方受管依赖（独立实体目录，内含 Reflink/Hardlink 文件）
    ├── my_local_kit/              # 本地联调包（Unix Symlink 或 Windows Directory Junction）
    └── my_internal_plugin/        # 项目自研未抽离插件（可在 .gitignore 中通过 ! 显式放行）
```

> 关键隔离规则：
>
> - 项目内 `.godot_pm/` 与全局 `gdx` 缓存目录初始化时**必须写入空 `.gdignore` 文件**，防止编辑器误扫缓存脚本引发重复导入或 `class_name` 冲突。
> - 主项目自身的 `.uid` 与 `.import` 文件保留在 Git 中，受管第三方 `addons/<pkg>/` 整体忽略（详见 [清单规范与依赖解析](./manifests-and-resolution.md) 与 [CLI 与 CI/CD 规范](./cli-and-ci.md)）。

### 2.2 一核十一端工程源码与分发目录布局（已评审定稿）

仓库按“共享 C++20 核心 → 多目标构建产物（Native CLI / GDExtension / `libgodot` 宿主 / C ABI / WASM）→ 多语言薄绑定（C# / Rust / Node.js / Python / Golang）→ Docker OCI 镜像 → 纯 GDScript 兜底插件”分层组织：

```text
gdpm/
├── core_cpp/                      # 同源 C++20 零运行时核心（libgdpm_core）
│   ├── include/gdpm_c_api.h       # 稳定 C ABI 头文件（全部语言绑定与外部宿主的唯一原生契约）
│   ├── src/                       # manifest / lockfile / resolver / registry / cas / linker(syscall) / installer
│   ├── targets/
│   │   ├── cli_native/            # 入口 1：无运行时单文件二进制（gdpm / gdx）
│   │   ├── gdextension/           # 入口 2：godot-cpp 绑定，产出 libgdpm.{dylib,so,dll}
│   │   ├── libgodot_host/         # 入口 3：按需动态加载 libgodot 的进程内引擎宿主桥接
│   │   └── wasm/                  # 入口 9：Emscripten (Web Editor) 与 WASI Preview 2 适配层
│   └── CMakeLists.txt             # 多平台（x64/arm64）与 wasm32 交叉构建配置
├── bindings/
│   ├── csharp/                    # 入口 4：Godot_mono (.NET) C# EditorPlugin、GdpmClient 与 .csproj 协同
│   ├── rust/                      # 入口 5：gdpm-sys (bindgen) + 安全 Rust crate gdpm（兼容 gdext）
│   ├── nodejs/                    # 入口 6：@gdpm/core N-API 原生扩展（自动回退 gdpm.wasm）
│   ├── python/                    # 入口 7：gdpm Python wheel（nanobind/cffi，释放 GIL 多核并发）
│   └── go/                        # 入口 8：gdpm-go（cgo 直连 C ABI + CGO_ENABLED=0 下 wazero WASI 兜底）
├── docker/                        # 入口 10：多架构 OCI 容器构建定义（仅文档规划，暂未落盘 Dockerfile）
│   ├── slim.Dockerfile            # scratch/distroless 极简镜像（< 15 MB，静态 C++ 二进制 + CA 根证书）
│   └── godot-ci.Dockerfile        # Godot 4.7.2 无头版 + gdpm + 可选 .NET/libgodot 复合 CI 镜像
└── addons/gdpm/                   # 分发至业务项目的 Godot 插件包（自动探测原生扩展或回退纯 GDScript）
    ├── plugin.cfg                 # Godot 原生插件元数据
    ├── gdpm.gdextension           # 可选原生加速扩展清单（缺失对应平台库时静默回退纯 GDScript）
    ├── bin/                       # 预编译原生库（libgdpm.*）与 Web 端 gdpm.wasm
    ├── godot.json                 # gdpm 自身包清单
    ├── plugin.gd                  # EditorPlugin 入口（优先路由 GdpmCore，否则回退纯 GDScript 内核）
    ├── cli.gd                     # SceneTree 无头入口（纯 GDScript / GDExtension 兼容）
    ├── core/                      # 入口 11：100% 协议对等的纯 GDScript 内核
    ├── registries/                # 纯 GDScript RegistryAdapter 实现
    └── ui/                        # EditorPlugin 界面组件（面板、文件树审阅弹窗、gdx 运行对话框）
```

---

## 3. 核心子系统边界与职责（已评审定稿）

下表界定 10 个核心子系统的单一职责、关键输入输出、上下游依赖及详细设计文档索引，确保实现阶段低耦合、可单测：

| 子系统 | 核心职责 | 关键输入 / 输出 | 协作依赖与详细设计 |
| --- | --- | --- | --- |
| **`manifest`** | 解析与校验 `godot.json`（含项目清单与插件/工具扩展字段 `bin`、`requires_editor`、`executable_paths`），补齐 `install_root`、`import_method` 等默认值，并与 `plugin.cfg` 做元数据核对 | 输入：`godot.json` 路径；输出：强类型 `ManifestModel` 与校验诊断 | 无底层 I/O 副作用；详见 [清单与依赖解析](./manifests-and-resolution.md) |
| **`lockfile`** | 读写 `godot-lock.json`（`lockfile_version: 1`），提供稳定键序序列化以减少 Git Diff 噪音，校验锁定快照与 `godot.json` 范围一致性及文件级 SHA-256 索引 | 输入：求解图 / `godot-lock.json`；输出：`LockfileModel` 与校验结果 | 配合 `resolver` 与 `cas_store`；详见 [清单与依赖解析](./manifests-and-resolution.md) |
| **`resolver`** | 递归读取所有传递依赖的 `godot.json`，执行来源一致性校验与 SemVer 区间求交集并收敛至单一扁平版本；检测环形依赖、跨源同名冲突、钻石冲突与引擎版本不兼容；应用 `overrides` 裁决并输出可读冲突链路 | 输入：根 `ManifestModel` + 注册表元数据；输出：扁平 `ResolvedGraph` 或冲突报告 | 依赖 `manifest`、`registry`；详见 [清单与依赖解析](./manifests-and-resolution.md) |
| **`registry`** | 定义统一 `RegistryAdapter` 契约，按 `source` 路由至 GitHub 静态索引、GitHub 直连、旧版 AssetLib 或预留 Asset Store 适配器；处理 `GITHUB_TOKEN`/`.gdpmrc` 鉴权、跨域名重定向鉴权剥离、ETag 缓存、指数退避重试与私有 SSH 回退 | 输入：包名、版本约束、注册表配置；输出：版本列表、远端 `godot.json`、归档 URL 与校验和 | 封装 Godot `HTTPRequest` + `TLSOptions`；详见 [多注册表适配器](./registries.md) |
| **`cas_store`** | 维护按卷隔离的 SHA-256 文件级内容寻址存储（`<store>/files/<prefix>/...` + `.lock` + `index.json`/`index.db`）；执行归档解压入库、跨进程并发锁、只读权限设定、`store status`/`verify`/`prune` 垃圾回收与项目引用追踪 | 输入：解压暂存文件 / 哈希列表；输出：CAS 物理路径映射与存储健康报告 | 依赖 OS 卷探测；详见 [存储与链接引擎](./storage-and-linking.md) |
| **`linker`** | 封装跨平台文件物化与目录链接原语：执行 `import_method`（`auto` 下的 `clone` → `hardlink` → `copy` 降级与 `virtual_link`），处理本地 `link: true` 的 Windows `mklink /J` 与 POSIX Symlink，并强制执行 `DirAccess.is_link()` 安全卸载守卫 | 输入：CAS/本地源路径 + 目标 `res://addons/<pkg>` + 策略；输出：物化/链接结果与回退审计 | 被 `installer` 与 `gdx_runner` 调用；详见 [存储与链接引擎](./storage-and-linking.md) |
| **`installer`** | 顶层事务编排器：协调沙箱下载（`create_temp` / 非桌面回退）、SHA-256 校验、`ZIPReader` 解压（单层包裹目录与 `subfolder` 剥离 + 路径穿越拦截）、四步安装流水线、`eject`、`export-prepare`、`pack` 与 `executable_paths` 白名单提权 | 输入：安装/卸载/导出准备请求；输出：事务执行报告与待审阅文件清单 | 编排 `manifest`、`lockfile`、`resolver`、`registry`、`cas_store`、`linker`、`editor_bridge` |
| **`editor_bridge`** | 隔离所有与 Godot 编辑器运行时的交互：严格以 `Engine.is_editor_hint()` 门控 `EditorInterface`，在覆盖前安全禁用插件，等待 `not fs.is_scanning()` 后调用 `fs.scan()` 与 `await fs.filesystem_changed`，以及安全合并保存 `project.godot` `[editor_plugins]` | 输入：插件变更集合与启用意图；输出：热重载完成状态与 `project.godot` 持久化结果 | 仅在编辑器环境激活 GUI 钩子，无头模式仅走配置合并安全路径（受 `.godot/` 存在性守卫） |
| **`gdx_runner`** | 实现 `gdx` / `gdpm exec` / `gdpm dlx`：三层解析链（本地 → 全局临时缓存 + CAS → 远程）、交互安全确认（含 `requires_editor` 提示）、三种零污染隔离运行模式、Windows `*_console.exe` 识别以及 `OS.execute_with_pipe()` + `Thread` 实时输出流 | 输入：工具标识、版本、透传用户参数；输出：子进程退出码与实时 `stdout`/`stderr` 流 | 依赖 `registry`、`cas_store`、`linker`；详见 [`gdx` 运行器](./gdx-runner.md) |
| **`cli`** | 继承 `SceneTree` 的无头命令行入口，解析 `--` 之后的 `OS.get_cmdline_user_args()`，分发 `install`、`ci-install`、`store`、`eject`、`export-prepare`、`pack`、`exec`/`dlx` 等子命令并返回标准化退出码 | 输入：命令行用户参数；输出：终端输出与 `quit(exit_code)` | 调用 `installer`、`cas_store`、`gdx_runner`；详见 [CLI 与 CI/CD](./cli-and-ci.md) |

### 3.1 统一返回值与错误传播契约（`GdpmResult`）

由于 GDScript **没有 `try/catch` 异常机制**，为防止底层模块裸返回 `null` 或 `ERR_FAILED` 导致错误原因、冲突链路与标准退出码丢失，全内核 10 个子模块强制统一返回轻量值对象 `GdpmResult`（`RefCounted` 派生）：

```gdscript
class_name GdpmResult
extends RefCounted

var ok: bool = false
var value: Variant = null          # 成功时的强类型载荷（ManifestModel / ResolvedGraph / Dictionary 等）
var exit_code: int = 1             # 直接映射 CLI 标准退出码（0 / 1–7 / 130，见 cli-and-ci.md §2.5）
var error_code: String = ""        # 机器可读稳定错误码（如 "ERR_HASH_MISMATCH"、"ERR_SOURCE_CONFLICT"）
var message: String = ""           # 面向开发者的人类可读诊断与修复建议
var warnings: Array[String] = []   # 非致命告警（如 Tag Archive 重压缩漂移、环依赖、overrides 覆盖提示）
var context: Dictionary = {}       # 结构化诊断附加上下文（供 --json 与 EditorPlugin 面板渲染）
```

- **强制约定**：任何可能失败的异步或同步内核方法均须返回 `GdpmResult`；上层调用方统一汇总 `warnings`，遇 `not res.ok` 立即短路透传 `exit_code` 与 `context`，确保 CLI、JSON 输出与编辑器弹窗呈现 100% 一致的错误语义。

---

## 4. 四步安装、卸载与热重载生命周期

在 Godot 4.7.2 中自动化安装、升级或卸载插件，不能仅做“覆盖解压”，必须严格控制**沙箱校验、旧版停用与重解析点安全清理、链接建立、全局类缓存刷新与配置持久化**的先后时序。

### 4.1 生命周期详细步骤（基线规范）

#### 步骤 0（前置快速短路）：状态戳与 CAS 零下载检查

- **热安装 O(1) 短路**：执行 `install` 时优先核对 `.godot_pm/install-state.json`；若锁文件 `manifest_hash` 未变且 `res://addons/<pkg>/` 的文件数、`size` 与 `mtime_sec` 全部匹配，直接跳过该包（零网络、零解压、零扫描）。
- **CAS 全命中零下载**：若目标包未命中本地状态但 `godot-lock.json` 中全部 `files.*.sha256` 均已存在于同卷 CAS 且大小一致，跳过 HTTPS 下载与 ZIP 解压，直接进入 Staging 批量物化。

#### 步骤 1：沙箱下载、缓存隔离、多核并行解压与 CAS 入库

1. **隔离本地缓存目录**：若项目本地使用 `.godot_pm/`，初始化时立即自动创建空文件 `.godot_pm/.gdignore`，确保 Godot 编辑器扫描器跳过该目录。
2. **创建临时下载沙箱（生命周期托管）**：
   - macOS / Linux / Windows 桌面端：调用 `DirAccess.create_temp("gdpm_", true)`（受益于 Godot 4.7.2 对 **GH-121315** 的修复；**必须显式传 `keep = true`** 或由事务上下文持续持有 `DirAccess` 引用，防止默认 `keep = false` 在函数返回后引用计数归零导致临时目录被提前销毁），事务结束时由 `gdpm` 按 `is_link()` 守卫统一清理。
   - 非桌面平台（如 Android 编辑器，引擎未实现 `DirAccess.create_temp`）：自动回退至 `user://.gdpm_tmp/<session_id>/`。
3. **HTTPS 拉取与归档校验**：通过内置 `HTTPRequest`（配置 `accept_gzip = true`、`use_threads = true`、显式绑定 `TLSOptions`，私有源设 `max_redirects = 0` 手动剥离跨域名重定向 `Authorization` 头）流式落盘归档，在 `WorkerThreadPool` 中调用原生 C++ `FileAccess.get_sha256()` 校验归档 **SHA-256** 摘要；不匹配（排除 GitHub Tag Archive 重压缩漂移特例后）立即中止并清理暂存目录。
4. **安全解压、边界防护与目录剥离**：主线程先用 `ZIPReader` 读取条目清单并完成前置安全审计，随后经 `WorkerThreadPool` 由多工作线程各自打开独立只读 `ZIPReader` 实例并行解压：
   - **路径防穿越检查**：规范化每个条目路径，凡包含 `..`、盘符、绝对路径前缀或空字节立即拒绝。
   - **Zip Bomb 与 OOM 防护**：校验归档体积上限、单文件解压上限（防止 `ZIPReader.read_file()` 全量读入 `PackedByteArray` 触发内存耗尽）、总解压体积与最大条目数上限。
   - **跨平台文件系统安全**：检测同一归档内仅大小写不同的路径冲突（防止在 macOS/Windows 上静默覆盖）、拦截 Windows 保留设备名（`CON`/`PRN`/`AUX`/`NUL`/`COM1`–`LPT9`），并对超长路径（>240 字符）触发预警或 Windows `\\?\` 兼容处理。
   - **目录层级剥离与 `exclude` 过滤**：参考 Godot 4.7.2 源码 `editor_asset_installer.cpp` 中 `open_asset(file, true)` 的规则，自动剥离单层包裹目录（如 `{repo}-{tag}/`）及 `godot.json` 指定的 `subfolder`，并按显式 `exclude` 规则过滤排除条目。
5. **并行 SHA-256 入库、确定性 UID 合成与 Staging 批量预物化**：工作线程使用引擎原生 C++ `HashingContext.HASH_SHA256` 并行计算 SHA-256 并原子写入同卷 CAS（收尾阶段单次批量设只读权限，零逐文件进程派生）；随后在同卷暂存目录 `.godot_pm/staging/<pkg>_<nonce>/` 按 `import_method`（APFS 优先 `cp -c -R` 树克隆，Windows 优先单次 PowerShell 批量 `New-Item -ItemType HardLink`）并行完成多包预物化，并对上游缺失 `.gd.uid`/`.shader.uid` 的脚本确定性合成 `.uid` 伴生文件（详见 [清单与依赖解析](./manifests-and-resolution.md) §3.2）。

> **项目级并发锁、启动崩溃自愈与编辑器协同（`project.lock`）**：
>
> - **OS 内核句柄锁**：任何外部进程（CLI / `gdpm mcp` / CI）在修改 `res://addons/` 与 `godot-lock.json` 前必须先获取 `.godot_pm/project.lock`（底层优先采用 POSIX `flock()` / Windows `LockFileEx()`，进程异常终止由内核自动释放，彻底杜绝僵尸锁）。
> - **断电 / `SIGKILL` 启动自愈协议（Startup Crash Recovery）**：成功获取 `project.lock` 后、执行任何新写操作前，内核先巡检 `.godot_pm/backup/<pkg>_*` 与 `.godot_pm/staging/<pkg>_*`：① 若存在 `backup/<pkg>_*` 且对应 `res://addons/<pkg>` 缺失（上次 Swap 在移走旧版后、切入新版前被强杀或断电），立即将 backup 原子 `rename` 迁回 `res://addons/<pkg>` 完成确定性回滚；② 若 `res://addons/<pkg>` 已完整存在，则遵循 `DirAccess.is_link()` 守卫安全清理残留的 `staging/*` 与 `backup/*`。
> - **编辑器热重载信号**：若检测到 `.godot_pm/editor.pid` 对应存活的 Godot 编辑器进程，外部写操作完成后原子写入 `.godot_pm/reload_signal.json`，由编辑器内 `EditorPlugin` 轮询/监听并在安全时机停用旧插件、执行 `fs.scan()` 完成热同步。

#### 步骤 2：自举防自毁守卫、安全卸载旧版与 Staging + Swap 原子替换

1. **严格的编辑器环境判定**：仅在 `Engine.is_editor_hint()` 为 `true` 时访问 `EditorInterface`。**严禁使用 `Engine.has_singleton("EditorInterface")`** 作为判定依据（实测表明该方法在非编辑器导出环境中仍可能返回 `true`）。
2. **禁止编辑器内热升级 `gdpm` 自身**：若目标包为 `gdpm` 自身且 `Engine.is_editor_hint() == true`，拒绝热覆盖正在运行的内核脚本，提示用户退出编辑器或使用无头 CLI / 引导脚本完成升级。
3. **先停用旧插件**：若目标插件已安装且 `EditorInterface.is_plugin_enabled(plugin_name)` 为 `true`，先记录原启用状态并调用 `EditorInterface.set_plugin_enabled(plugin_name, false)`，完整卸载其场景节点、工具栏与 `Autoload` 单例。
4. **强制 `DirAccess.is_link()` 守卫与原子切换（防半残状态）**：
   - 操作旧版 `res://addons/<pkg>` 前，**必须先调用 `DirAccess.is_link(abs_path)`**：
     - 若返回 `true`（符号链接或 Windows 目录联接）：**严禁递归遍历子目录**（规避 `godot-ai` **#185** 穿透删库事故），仅移除重解析点本身——POSIX 调用 `DirAccess.remove_absolute(abs_path)`，Windows 目录联接调用 `cmd /c rmdir "<abs_path>"`。
     - 若返回 `false`（真实物理目录）：不直接原地删除，而是先将其同卷原子 `rename` 移至 `.godot_pm/backup/<pkg>_<nonce>/` 暂存。
   - 随后将步骤 1 准备好的 `.godot_pm/staging/<pkg>_<nonce>/` 原子 `rename` 切入 `res://addons/<pkg>`。
   - 切换成功后安全清理 `.godot_pm/backup/<pkg>_<nonce>/`（内部逐层仍检 `is_link()`）；若中途发生任何磁盘/权限异常，立即将 backup 原子迁回 `res://addons/<pkg>` 完成事务回滚。

#### 步骤 3：本地联调链接与虚拟层建立

- 对于 `source: "local"` 且 `link: true` 的依赖，或采用 `import_method: "virtual_link"`（先在 `.godot_pm/store/<pkg>@<ver>/` 物化硬链接副本，再向 `res://addons/<pkg>` 映射目录指针）的场景：
  - **Windows**：优先执行 `cmd /c mklink /J "<link_path>" "<target_path>"` 创建 NTFS 目录联接（支持本地跨盘、**无需管理员权限或开发者模式**，`DirAccess.is_link()` 原生可识别）。若目标位于 SMB 网络共享路径，则尝试 `DirAccess.create_link()`（提示需开发者模式/提权）或降级为目录同步拷贝。
  - **macOS / Linux**：调用 `DirAccess.create_link(abs_source, abs_target)`（或 `ln -s`）创建绝对路径目录符号链接。
- 若清单声明了 `executable_paths` 白名单，经用户确认后仅对白名单内的 GDExtension 辅助二进制补全 POSIX 可执行权限（不执行任何任意 `postinstall` 脚本）。

#### 步骤 4：文件系统重扫、`class_name` 缓存同步与 `project.godot` 持久化

1. **编辑器热重载时序（规避 `godot-ai` #83）**：
   - 文件落盘或链接建立后，**严禁立即调用 `set_plugin_enabled(..., true)`**，否则新引入的 `class_name` 尚未写入 `.godot/global_script_class_cache.cfg`，插件将静默加载失败（无弹窗无崩溃，但 `_enable_plugin()` 不执行）。
   - 同时，若前一次扫描未完成时再次调用 `EditorFileSystem.scan()`，引擎会静默忽略本次调用。
   - **合并单次扫描与定向增量协议（规避 #83 且避免 N 次全树扫描）**：
     1. 批量安装/更新多个包时，**绝不逐包扫描**，全部包完成 Swap 后统一合并为单次刷新；
     2. 若仅修改已有非脚本资源（无目录结构与 `class_name` 变更），直接调用 `fs.update_file(path)` 与 `fs.reimport_files(paths)` 增量刷新；
     3. 若涉及新增包、目录变更或新脚本/插件，先等待 `not fs.is_scanning()`，执行一次 `fs.scan()` 并 `await fs.filesystem_changed`；
     4. 扫描完成后，仅在“升级前原本已启用”或“用户经文件树审阅确认启用（默认 `auto_enable: false`）”时，才调用 `EditorInterface.set_plugin_enabled(plugin_name, true)`，并更新 `.godot_pm/install-state.json`。
2. **无头环境 `project.godot` 安全合并与边界约束**：
   - 修改 `[editor_plugins]` 下的 `enabled` 列表时，必须先读取现有的 `PackedStringArray`，执行去重合并而非整体覆写，随后显式调用 `ProjectSettings.save()` 落盘。
   - **严禁向从未被编辑器打开过（根目录不存在 `.godot/`）的全新项目写入 `[editor_plugins]`**：否则 Godot 在无头/命令行启动时的 `is_cmdline_mode` 阶段会触发空指针中止错误。
   - **严禁尝试用 `override.cfg` 覆盖个人开发插件列表**：`override.cfg` 仅在导出后的运行包生效，Godot 编辑器在启动与运行期会直接忽略该文件。

### 4.2 四步安装与热重载时序图

```mermaid
sequenceDiagram
    autonumber
    participant Caller as EditorPlugin / Headless CLI
    participant Inst as installer
    participant Reg as registry + cas_store
    participant Bridge as editor_bridge
    participant Linker as linker
    participant FS as EditorFileSystem / ProjectSettings

    Caller->>Inst: 请求安装或升级包 (pkg, version)
    Note over Inst,Reg: 步骤 1: 沙箱下载、校验与 CAS 入库
    Inst->>Inst: 确保 .godot_pm/.gdignore 存在并创建临时目录
    Inst->>Reg: HTTPRequest(TLSOptions) 拉取归档并校验 SHA-256
    Reg->>Reg: ZIPReader 防路径穿越 + 剥离外层目录与 subfolder
    Reg->>Reg: 原生 SHA-256 入库同卷 CAS 并在 staging 预物化
    Reg-->>Inst: 返回文件哈希清单与审阅列表

    Note over Inst,Bridge: 步骤 2: 安全停用、is_link() 守卫与 Staging+Swap 原子切换
    Inst->>Bridge: 检查 Engine.is_editor_hint() 并禁止热升级 gdpm 自身
    alt 处于编辑器模式且旧插件已启用
        Bridge->>FS: set_plugin_enabled(pkg, false)
    end
    Inst->>Linker: 检查 DirAccess.is_link(res://addons/pkg)
    alt 旧目录为符号链接或 Windows 目录联接
        Linker->>Linker: 仅卸载重解析点 (remove_absolute / cmd rmdir)
    else 旧目录为实体目录
        Linker->>Linker: 原子 rename 至 .godot_pm/backup 备用回滚
    end

    Note over Inst,Linker: 步骤 3: 原子切入新版或建立本地联调链接
    alt 受管第三方包 (import_method = auto)
        Inst->>Linker: 将 staging 原子 rename 至 res://addons/pkg（失败则回滚 backup）
    else 本地联调 (link: true) 或 virtual_link
        Inst->>Linker: Windows mklink /J 或 POSIX DirAccess.create_link()
    end

    Note over Inst,FS: 步骤 4: 重扫缓存与 project.godot 安全持久化
    alt 处于编辑器模式 (Engine.is_editor_hint() == true)
        Inst->>Bridge: 触发热重载同步
        loop 直到 not fs.is_scanning()
            Bridge->>FS: await fs.filesystem_changed
        end
        Bridge->>FS: fs.scan() → await fs.filesystem_changed
        opt 原有已启用或用户确认启用
            Bridge->>FS: set_plugin_enabled(pkg, true)
        end
    else 无头 CLI 模式
        Inst->>Bridge: 检查项目根目录是否存在 .godot/
        alt 存在 .godot/ 且允许启用
            Bridge->>FS: 读取并合并 [editor_plugins] enabled 后 ProjectSettings.save()
        else 全新项目无 .godot/
            Bridge-->>Inst: 跳过写入 [editor_plugins] 避免 is_cmdline_mode 崩溃
        end
    end
    Inst-->>Caller: 返回安装结果与待确认清单
```

---

## 5. Godot 4.7.2 运行时不变式与已知 Issue 规避矩阵

### 5.1 核心运行时不变式（Engine Invariants）

所有模块设计与代码实现必须遵守以下 6 条 Godot 4.7.2 底层不变式：

1. **全局单命名空间不变式**：`class_name` 统一写入 `.godot/global_script_class_cache.cfg`，`Autoload` 共享全局根节点；同包多版本嵌套必然触发 `Class "..." hides a global script class`，因此依赖树必须单版本扁平化收敛至 `res://addons/<pkg>/`。
2. **编辑器判定不变式**：永远以 `Engine.is_editor_hint()` 判定是否处于编辑器进程，不得以 `Engine.has_singleton("EditorInterface")` 作为判据。
3. **项目伴生文件隔离不变式**：每个项目必须在 `res://addons/<pkg>/` 拥有独立的实体目录树以隔离 `.import` 与 `.uid` 伴生文件；不可将 `res://addons/<pkg>` 直接软链到全局共享包目录，同时避免 `file_access_unix.cpp` 安全备份保存穿透符号链接污染全局缓存。
4. **配置持久化不变式**：对 `ProjectSettings` 的修改必须显式调用 `ProjectSettings.save()`；不得通过 `override.cfg` 覆盖编辑器插件配置（编辑器会忽略 `override.cfg`）；不得向不存在 `.godot/` 的未打开项目写入 `[editor_plugins]`。
5. **跨机器资源引用不变式**：`ResourceLoader.get_resource_uid()` 在导出包运行时可能返回 `-1`，且未随包分发 `.uid` 的历史仓库在各机器会生成不同随机 UID；因此 `gdpm pack` 建议随包附带 `.uid`/`.import`（消费侧对缺失脚本执行确定性 `.uid` 合成），业务代码优先以稳定 `res://` 路径引用第三方脚本。
6. **官方商店 Beta 状态不变式**：Godot 4.7.2 虽将默认商店端点切至 `https://store.godotengine.org/api/v1` 并清除了旧版 `asset_library/available_urls`，但新商店仍处于 Beta（Keycloak OIDC + HTMX SSR、无公开 JSON API 文档与包间依赖声明、4.7.2 存在返回 `500` 的确认案例），架构上不得强依赖新商店作为唯一后端。
7. **Godot 4.x JSON 数值类型强转不变式**：`JSON.parse_string()` 会将所有 JSON 数值解析为 `float`（导致整数 `1` 重序列化为 `1.0`）；纯 GDScript 兜底内核在写出 `godot-lock.json`、`--json` 信封及 CAS 索引前，必须依据 Schema 对所有整型字段执行显式 `int()` 强转，确保与 C++20 原生核心 100% 逐字节一致。

### 5.2 已知 Issue 规避矩阵

| Issue 编号 / 来源 | 问题现象与根因 | 受影响子系统 | `gdpm & gdx` 强制规避措施 |
| --- | --- | --- | --- |
| **GH-121759** | Godot 4.7.2 已修复的 `mbedTLS` 熵源获取问题（旧版本内置 HTTPS TLS 握手存在异常风险） | `registry`、`installer` | 将最低基线锁定在 **Godot 4.7.2**，直接使用内置 `HTTPRequest` + `TLSOptions` 完成 HTTPS 索引与归档拉取，免除外部下载器依赖 |
| **GH-121315** | Godot 4.7.2 已修复 `DirAccess::create_temp` 空前缀参数失败缺陷；但该方法仍仅在三大桌面平台实现 | `installer`、`gdx_runner` | 桌面端统一调用带显式前缀且 `keep = true` 的 `DirAccess.create_temp("gdpm_", true)` / `DirAccess.create_temp("gdx_", true)`；Android 编辑器等非桌面平台自动回退至 `user://.gdpm_tmp/` |
| **godot-ai #83** | 新增含 `class_name` 的插件文件后直接调用 `set_plugin_enabled(..., true)`，因 `.godot/global_script_class_cache.cfg` 未刷新导致静默加载失败（`_enable_plugin()` 不执行） | `editor_bridge`、`installer` | 先等待 `not fs.is_scanning()`，执行 `fs.scan()` 并 `await fs.filesystem_changed`（按需 `update_file()`/`reimport_files()`），确认扫描结束后再启用插件 |
| **godot-ai #185** | 常规递归删除逻辑会穿透 Windows NTFS 目录联接或 Unix 符号链接，将全局存储或本地源插件仓库清空 | `linker`、`installer` | 删除或覆盖任何目录/文件前**强制调用 `DirAccess.is_link(path)`**；返回 `true` 时严禁遍历，POSIX 用 `DirAccess.remove_absolute()`、Windows Junction 用 `cmd /c rmdir` 仅卸除重解析点 |
| **Godot #109075** | macOS 导出 `.app` 应用包时，`.gdextension` 框架符号链接未能被正确复制，导致导出产物缺失动态库 | `linker`、`installer` | 受管第三方包通过文件级 Reflink/Hardlink 物化（对导出器表现为普通实体文件）；若项目使用 `virtual_link` 或 `local` 联接，导出前提供 `gdpm export-prepare` 检查并临时解引用 |
| **Godot #119526** | 符号链接路径与目标目录仅存在大小写差异时，跨平台导出会触发 `Case mismatch` 警告 | `linker`、`installer` | 受管依赖默认采用实体目录树物化规避目录软链；`gdpm export-prepare` 在导出前审计所有软链/联接路径大小写一致性并按需解引用 |
| **Godot #123343** | 同时传入 `--headless --editor --script` 时，引擎在退出阶段存在内存泄漏 | `cli`、`gdx_runner` | CI/CD 强制拆分为两步独立命令（先 `--headless --script ... -- ci-install`，再 `godot --headless --import`）；`gdx` 仅在工具显式声明 `"requires_editor": true` 时启用短生命周期无头编辑器模式并用毕即退 |
| **Godot #80319** | 无头 `--script` 运行项目外绝对路径脚本时，静态引用同包内未注册进项目缓存的 `class_name` 或相对脚本容易加载失败 | `gdx_runner` | 强制 `gdx` 的 `"bin"` 入口继承 `SceneTree`，在其 `_init()`/`_initialize()` 中基于入口脚本物理路径动态调用 `load()` 挂载同包模块，结束时调用 `quit(exit_code)` |
| **Godot #96298** | 使用 `ProjectSettings.load_resource_pack()` 挂载动态资源包后，枚举宿主目录存在引擎边界限制 | `gdx_runner` | 动态资源包挂载模式须在 `_init()` 早期以 `replace_files = false` 调用 `load_resource_pack(pck_or_zip, false)` 防止覆写宿主文件，枚举宿主目录改用 `FileAccess` 或物理路径遍历 |
| **Godot #114461** | `OS.get_cmdline_args()` 会吞掉 `--headless`、`--fullscreen` 等引擎保留标志，导致工具参数丢失 | `cli`、`gdx_runner` | 所有 `gdpm` CLI 与 `gdx` 工具参数一律置于 `--` 分隔符之后，入口脚本统一通过 `OS.get_cmdline_user_args()` 解析用户参数 |

---

## 下一步阅读

- 了解 `godot.json` 与 `godot-lock.json` 字段定义及扁平化 SemVer 冲突求解算法：前往 [清单规范与依赖解析](./manifests-and-resolution.md)
- 深入了解文件级 SHA-256 CAS、跨进程锁、跨平台链接原语及 Reflink GC 设计：前往 [内容寻址存储与链接引擎](./storage-and-linking.md)
- 了解 `gdx` 的三种隔离执行模式与管道通信规范：前往 [临时工具运行器 `gdx` 设计](./gdx-runner.md)
