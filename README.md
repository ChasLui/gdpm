# gdpm & gdx — Godot 4.7.2 多入口原生包管理器与临时工具运行器

[![CI](https://github.com/ChasLui/gdpm/actions/workflows/ci.yml/badge.svg)](https://github.com/ChasLui/gdpm/actions/workflows/ci.yml)
[![Security](https://github.com/ChasLui/gdpm/actions/workflows/security.yml/badge.svg)](https://github.com/ChasLui/gdpm/actions/workflows/security.yml)
[![Docs](https://img.shields.io/badge/Docs-GitHub_Pages-478cbf.svg)](https://chaslui.github.io/gdpm/)
[![Playground](https://img.shields.io/badge/Playground-WASM_Live-0d7358.svg)](https://chaslui.github.io/gdpm/playground/)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](./LICENSE)

> [!NOTE]
> **当前状态：一核十一端核心实现已落地并通过自动化测试验证（Implemented & Verified）**
> 本仓库包含完整设计文档（`docs/`）、文档中心与 ADR（`docs/README.md`、`docs/adr/`）、SSOT 自动生成参考矩阵（`docs/reference-matrix.md`）、`llms.txt`、零依赖 **GitHub Pages** 双语（`en` / `zh-CN`）文档与交互参考门户及浏览器端 **VFS + OPFS + WASM Playground**（`scripts/build_pages_site.py` + `scripts/pages_i18n.py` + `scripts/build_wasm.py` + `web/playground/` + `.github/workflows/pages.yml`）、7 份 Draft 2020-12 JSON Schema（`schemas/v1/`）、零依赖 C++20 核心与原生二进制（`core_cpp/`：`libgdpm_core` + `gdpm` + `gdx`）、纯 GDScript 兜底插件（`addons/gdpm/`）、五语言绑定（`bindings/`：Python / Node.js / C# .NET / Rust / Go）、Docker OCI 定义（`docker/`）、AI Agent Skill（`skills/gdpm/`）、8 大 Agent Harness 环境配置（`.agents/`、`.claude/`、`.codex/`、`.gemini/`、`.omp/`、`.pi/`、`.dsh/`、`.devcontainer/`）及全量端到端测试套件（`tests/`，`T1–T84`）。
>
> **一键初始化本地 Git 钩子与工程配置**：
>
> ```bash
> python3 scripts/install_git_hooks.py
> ```
>
> **快速构建与全量验证（静态/文档/Agent/Pages/Git-GitHub 门禁 + Release 84 组测试 + ASan/UBSan 内存安全实测）**：
>
> ```bash
> python3 scripts/verify_local.py
> ```
>
> **检查多 Agent 开发环境就绪度（支持 `--portable --json`）**：
>
> ```bash
> python3 scripts/doctor_agents.py --portable --json
> ```

`gdpm`（Godot Package Manager）与配套工具 `gdx`（Godot Execute，别名 `gdpm exec` / `gdpm dlx`）是一套面向 **Godot 4.7.2** 的类 npm / pnpm / npx 原生包管理与一次性工具执行方案。它采用**多入口纯引擎内核架构（一核十一端）**：以零运行时依赖的同源 C++20 内核（`libgdpm_core` + 稳定 C ABI `gdpm_c_api.h`）与 100% 协议对等的纯 GDScript 兜底内核为底座，统一支持 **无运行时 C++ 二进制、Rust、Node.js、Python、Golang、C# 版 `Godot_mono`、Godot (C++) GDExtension、`libgodot` 嵌入式引擎库、WebAssembly（WASM/WASI）、Docker OCI 容器与纯 GDScript** 十一类入口与生态，在不强制引入外部重型运行时的前提下解决全形态 Godot 依赖管理、跨项目磁盘去重、DCC/云原生 CI 自动化集成与可复现构建难题。

---

## 核心能力概览

1. **多入口纯引擎内核架构（一核十一端，零重复实现）**
   - **无运行时原生 C++ 二进制（`gdpm` / `gdx` CLI）**：零外部运行时、无需预装 Godot 即可在终端与 CI Step 1 毫秒级执行依赖求解与 CAS 物化，直调 OS 系统调用（`clonefile()` / `FICLONE` / `CreateHardLinkW` / Junction）。
   - **Godot (C++) GDExtension & `libgodot` 嵌入式引擎**：通过 `godot-cpp` 零开销注入标准版 Godot 4.7.2 编辑器；同时支持在独立宿主进程中按需动态加载 **`libgodot`**（嵌入式引擎库），实现进程内直接预导入与运行 `gdx`，消除额外 Godot 子进程冷启动。
   - **C#（`Godot_mono` / .NET）**：提供 C# `EditorPlugin` 与 `Gdpm.Bindings`（优先绑定 GDExtension，独立进程走 C ABI P/Invoke），原生支持 `engine_flavor: "mono"` 过滤与 `.csproj` 协同。
   - **多语言 SDK 绑定（Rust / Node.js / Python / Golang）**：基于同一份稳定 C ABI（`gdpm_c_api.h`）衍生 **Rust crate（`gdpm-rs` / 兼容 `gdext`）**、**Node.js N-API（`@gdpm/core` + WASM 回退）**、**Python wheel（`gdpm`，赋能 Blender/Maya 等 DCC 管线）** 与 **Golang module（`gdpm-go`，支持 `cgo` 原生与 `CGO_ENABLED=0` `wazero` 纯静态双模）**，零业务逻辑重复。
   - **WebAssembly（WASM / WASI）与 Docker OCI 容器**：同源内核编译为 `gdpm.wasm`（覆盖 Godot Web 编辑器与 WASI 云端沙箱），并提供多架构官方 Docker 镜像（`< 15 MB` `scratch`/`distroless` 极简镜像与 `godot-4.7.2` 复合 CI 镜像，支持 BuildKit 共享 CAS 卷与非 root 只读运行）。
   - **纯 GDScript 零编译兜底**：保留完整纯 GDScript 内核，在无预编译二进制平台（如 Android 编辑器或纯脚本零信任审计）无缝接管，100% 协议字节级一致。
2. **声明式清单、JSON Schema 校验与单版本扁平化 SemVer 解析**
   - 项目根目录维护 `godot.json`（对标 `package.json`，支持 `$schema`/`dependencies`/`dev_dependencies`/`exclude`/`engine_flavor`/`runtime`，与插件原生 `plugin.cfg` 协同）和确定性锁文件 `godot-lock.json`（`lockfile_version: 1`，记录精确版本、归档 SHA-256 与文件级 SHA-256 索引），并内置 7 份权威 **JSON Schema（Draft 2020-12）** 供 IDE 补全、离线 `gdpm validate` 与 Agent `gdpm schema` 类型派生（详见 [JSON Schema 规范](./docs/json-schema.md)）。
   - 针对 Godot 全局 `class_name` 缓存（`.godot/global_script_class_cache.cfg`）与全局 `Autoload` 命名空间约束，强制将所有传递依赖收敛为唯一版本并扁平化安装至 `res://addons/<pkg>/`，支持来源一致性与引擎形态校验，冲突时终止安装并输出冲突链路，支持主项目通过 `overrides` 显式裁决。
3. **多注册表统一适配（`RegistryAdapter`）**
   - **GitHub 静态 JSON 索引源**（主力推荐）：单次 HTTPS GET 获取多版本元数据、SHA-256 与传递依赖，适合团队私服或社区源。
   - **GitHub 仓库直连源**（默认零配置）：直接引用 `owner/repo` 的 Releases / Tags 并预读 `godot.json`。
   - **旧版官方 Asset Library**（存量兼容）：对接 `https://godotengine.org/asset-library/api` 检索尚未迁移的 4.x 存量插件。
   - **新版官方 Asset Store**（实验预留）：对接 `https://store.godotengine.org/api/v1`；鉴于其仍处于 Beta 且缺乏公开 JSON API 规范与包间依赖声明，当前通过 GitHub 静态索引桥接，待 API 稳定后开启原生拉取。
4. **pnpm 式文件级 CAS 与百倍加速混合链接引擎**
   - 按单个文件内容 **SHA-256** 哈希（C++ 硬件加速 / Godot 原生 C++ `HashingContext.HASH_SHA256`）全局去重并按磁盘卷自动分库，配备按项目分片索引、`FileAccess.store_var(..., false)` 二进制只读加速缓存、跨进程锁与原子替换。
   - 支持 `install-state.json` 热安装 O(1) 短路、**CAS 全命中零下载**、`WorkerThreadPool` / C++ 线程池多核并行解压哈希，以及 C++ 直调 OS Syscall（`clonefile`/`FICLONE`/`CreateHardLinkW`）与纯 GDScript 批处理双路径物化，实现 **100 倍级** 性能跃升（详见 [高性能架构与百倍加速规范](./docs/performance.md)）。
   - 受管依赖在 `res://addons/<pkg>/` 下建立项目独立的真实目录树（隔离 `.import` 与 `.uid` 伴生文件），按 `import_method`（`auto` | `clone` | `hardlink` | `copy` | `virtual_link`）自动执行 **CoW Reflink → File Hardlink → Copy** 三级降级物化；本地联调（`link: true`）在 Windows 采用无需管理员/开发者模式的 **NTFS 目录联接（`mklink /J`）**，在 macOS / Linux 采用 POSIX 符号链接。
5. **零污染临时工具运行器 `gdx`**
   - 对标 `npx`，提供“本地项目优先 → 全局临时缓存与 CAS 复用 → 远程按需拉取”三层解析链。
   - 支持**项目外独立脚本模式**（默认）、**动态资源包挂载模式**（`load_resource_pack(..., false)`）、**短生命周期无头编辑器模式**（仅当 `"requires_editor": true`）以及可选 **`libgodot` 进程内托管加速**，不污染 `godot.json` 与 `res://addons/` 命名空间。
6. **纵深安全边界**
   - 默认 `auto_enable: false` 并展示安装文件清单供确认，防范恶意 `@tool` / `EditorPlugin` 自动执行；远程首次运行 `gdx` 需交互确认（CI 通过 `--yes` 显式放行）并高亮 `requires_editor` 风险。
   - 强制校验归档 SHA-256 与文件级 SHA-256、严格拦截 ZIP 路径穿越/Zip Bomb/大小写冲突、跨域名重定向剥离 `Authorization` 头、删除前强制执行 `DirAccess.is_link()` 重解析点守卫，并禁用任意 `postinstall` 脚本（仅保留受限 `executable_paths` 白名单补全可执行权限）。
7. **原生 AI Agent 友好（CLI / MCP / Skill / Code Mode）**
   - **Agent-First CLI**：非 TTY 零挂起、`--json` 单对象信封、`--fields`/`--limit` 上下文裁剪、全命令 `--dry-run` 与结构化 `remediation` 自修复建议。
   - **内建 MCP Server（`gdpm mcp`）**：无运行时 C++ 二进制直接提供 stdio/HTTP MCP 服务（`< 10 ms` 启动），采用 10 个高信号工具 + 按需 Resources + `plan_hash` 两阶段提交与 `--read-only` 沙箱。
   - **标准 Agent Skill & Code Mode**：随仓库分发渐进式 `skills/gdpm/SKILL.md`，并提供 `gdpm schema --format jsonschema|ts|pyi` 赋能 Python/TS/Rust/Go/WASM 编程式单脚本编排（详见 [AI Agent 友好架构规范](./docs/agent-integration.md)）。

---

## 社区生态方案对比

| 对比维度 | `gdpm & gdx`（本方案） | `GodotEnv` | `gd-plug` | 旧版官方 AssetLib | 新版官方 Asset Store（Beta） |
| --- | --- | --- | --- | --- | --- |
| **实现载体与运行时依赖** | 一核十一端：无运行时 C++ 二进制 + GDExtension + `libgodot` + `Godot_mono` C# + Rust/Node.js/Python/Go 绑定 + WASM + Docker OCI + 纯 GDScript 兜底（零强制外部运行时） | 外部 C# / .NET CLI 工具 | 纯 GDScript（基于 `plug.gd`） | 编辑器内置客户端 + 公开 JSON REST API | 编辑器内置商店 + Web（Keycloak OIDC / HTMX SSR） |
| **配置与锁定形态** | 声明式 `godot.json` + 确定性 `godot-lock.json`（含归档与文件级 SHA-256） | 声明式 `addons.json` / `addons.jsonc` | 命令式 `plug()` 脚本（按分支/标签/提交） | 交互式下载，无声明式清单与锁文件 | 交互式多版本安装，无声明式锁文件 |
| **存储去重与链接机制** | 按卷分库文件级 CAS + `clone`/`hardlink`/`copy` 物化 + Windows Junction / POSIX Symlink 本地联调 | 项目内 `.addons/` 缓存拷贝 + 本地源码 symlink | 直接下载或拷贝至项目目录 | 直接解压至项目目录 | 直接下载安装（单版本支持最大 1 GB） |
| **传递依赖与冲突治理** | 单版本扁平化 SemVer 求解 + 冲突链路诊断 + `overrides` | 递归读取子插件 `addons.json`（部分 symlink 场景存在嵌套遗漏） | 公开文档以单层清单与更新钩子为主 | 不支持包间依赖声明 | 官方文档尚未记载包间依赖声明机制 |
| **临时工具执行（类 npx）** | 内置 `gdx`（`gdpm exec` / `gdpm dlx`）三种零污染隔离模式 | 无内置对应机制 | 依赖手动下载或项目级配置 | 无 | 无 |
| **注册表与生态覆盖** | GitHub 静态索引 / 直连 + 旧版 AssetLib + 预留新版 Asset Store 桥接 | 本地路径、远程 Git 仓库与符号链接 | GitHub 仓库（`owner/repo`）及 Git 地址 | `godotengine.org/asset-library/api`（趋于只读，缺 4.7 新包） | `store.godotengine.org/api/v1`（Beta，缺公开 JSON API，4.7.2 曾出现 500 报错） |
| **编辑器热同步与无头 CI** | 原生调度 `EditorFileSystem.scan()` 热重载；两步无头 CI（`ci-install` + `--import`） | 外部执行，与编辑器扫描/启停解耦，CI 需另行导入 | 支持 CLI 脚本调用与更新钩子 | 仅面向编辑器交互使用 | 仅面向编辑器/Web 交互使用 |

---

## 快速上手与典型用法

### 1. 项目清单 `godot.json` 示例

<!-- gdpm:schema=godot -->

```json
{
  "$schema": "./.godot_pm/schemas/godot.schema.json",
  "name": "my-godot-game",
  "version": "1.0.0",
  "godot_version": ">=4.7.0 <5.0.0",
  "install_root": "res://addons",
  "cache_dir": ".godot_pm/cache",
  "store_dir": "",
  "import_method": "auto",
  "registries": {
    "default": "https://raw.githubusercontent.com/org/gdpm-registry/main/index.json",
    "assetlib": "https://godotengine.org/asset-library/api"
  },
  "dependencies": {
    "dialogue_manager": {
      "source": "github",
      "repo": "nathanhoad/godot_dialogue_manager",
      "version": "^3.4.0",
      "subfolder": "addons/dialogue_manager",
      "auto_enable": false
    },
    "ai_core": {
      "source": "registry",
      "version": "~1.2.0"
    },
    "my_local_kit": {
      "source": "local",
      "path": "../my_local_kit",
      "link": true
    }
  },
  "overrides": {}
}
```

### 2. 典型 `gdpm` 与 `gdx` 命令示例

```bash
# 1. 无运行时 C++ 原生 CLI（推荐首选，零 Godot 预装即可毫秒级物化）+ 引擎无头预导入
gdpm ci-install
godot --headless --import

#    （无原生二进制平台兜底等效调用：纯 GDScript / GDExtension）
godot --headless --script res://addons/gdpm/cli.gd -- ci-install

# 2. 存储状态查询、完整性巡检与孤立文件回收（对标 pnpm store）
gdpm store status --json
gdpm store verify
gdpm store prune --dry-run

# 3. 解除硬链接以本地修改调试，或在跨平台导出前校验 .gdextension 并解引用软链/联接
gdpm eject dialogue_manager
gdpm export-prepare --platform macos

# 4. JSON Schema 离线校验、Agent 类型导出与内建 MCP Server
gdpm validate godot.json godot-lock.json --json
gdpm schema --target all --format ts --out .godot_pm/types/gdpm.d.ts
gdpm mcp --project . --read-only

# 5. 类 npx 临时工具执行（薄壳自动透传 <tool> 后的参数并在底层补 --，gdx 自身标志置于 <tool> 之前；亦兼容显式 --）
gdx --yes scene-migrator@1.3.0 --dry-run

# 6. 无头底层等效调用（工具参数必须置于 -- 之后，避免被引擎标志解析吞掉 #114461）
godot --headless --path /path/to/project --script /path/to/cache/bin/migrator_cli.gd -- --dry-run
```

> 完整的 CLI 命令参考（含 `init`/`add`/`remove`/`update`/`list`/`outdated`/`override`/`validate`/`schema`/`mcp` 契约、退出码与 Docker 容器化 CI 模板）请参阅 [CLI、CI/CD 与编辑器 UX 规范](./docs/cli-and-ci.md)。

---

## 文档索引

本仓库的文档体系由 [文档中心（`docs/README.md`）](./docs/README.md) 统一导航，包含 12 份核心规范、机器生成的 [SSOT 参考矩阵](./docs/reference-matrix.md)、架构决策记录（`docs/adr/`）以及面向 LLM 的 [`llms.txt`](./llms.txt)（由 `scripts/generate_docs.py` 生成并经 `scripts/check_docs_engineering.py` 校验）：

| 文档 | 核心内容 |
| --- | --- |
| [文档中心（`docs/README.md`）](./docs/README.md) | 按角色划分的阅读路径、文档工程流水线图、实时不变式摘要与 ADR 索引 |
| [SSOT 自动生成参考矩阵](./docs/reference-matrix.md) | 由源码与 Schema 自动生成的 7 Schema / 7 C ABI / 23 错误码 / 10+5+4 MCP / CLI / 测试套件对照表 |
| [系统架构与引擎协同](./docs/architecture.md) | 多入口纯引擎内核架构（一核十一端：C++ 无运行时二进制 / Rust / Node.js / Python / Golang / `Godot_mono` C# / Godot C++ GDExtension / `libgodot` / WASM / Docker / 纯 GDScript）、目录布局、四步流水线与 Godot 4.7.2 不变式 |
| [清单规范与依赖解析](./docs/manifests-and-resolution.md) | `godot.json`（含 `$schema`/`engine_flavor`/`runtime`/`dev_dependencies`/`exclude`）与 `godot-lock.json`（v1）规范、C#/GDExtension/WASM/UID 协同、单版本扁平化 SemVer 与来源冲突求解 |
| [JSON Schema 规范与校验契约](./docs/json-schema.md) | 7 份权威 JSON Schema（Draft 2020-12）、`$schema` 与 `manifest_hash` 隔离规则、C++20/GDScript 离线双端校验、RFC 6901 诊断以及 `gdpm validate` / `gdpm schema` 集成 |
| [内容寻址存储与链接引擎](./docs/storage-and-linking.md) | 文件级 SHA-256 CAS 与按卷分库、C++ 原生 Syscall 与 GDScript 批处理双路径物化、WASM 虚拟 FS 降级、并发锁、四项安全守卫与 Reflink GC |
| [多注册表适配器设计](./docs/registries.md) | `RegistryAdapter` 统一契约、GitHub 静态 JSON 索引 Schema 与直连模式、Tag Archive 漂移验证、旧版 AssetLib 兼容、新版 Asset Store Beta 过渡桥接、鉴权/重定向剥离与限流重试策略 |
| [临时工具运行器 `gdx` 设计](./docs/gdx-runner.md) | `gdx`（`gdpm exec` / `gdpm dlx`）三层解析链、三种零污染隔离执行模式（含 `libgodot` 进程内托管扩展）、工具包编写与依赖隔离契约、参数透传与实时管道通信 |
| [CLI、CI/CD 与编辑器 UX 规范](./docs/cli-and-ci.md) | 无运行时 C++ 二进制、多语言与 Docker 容器引导接入、`gdpm`/`gdx` 命令与 `--json` 信封参考、`.gitignore`/`.gitattributes` 模板、两步无头与容器化 CI/CD 及多端 `EditorPlugin` UX |
| [安全边界与分阶段路线图](./docs/security-and-roadmap.md) | 威胁模型、四项强制安全约束（含 WASM/FFI/原生二进制/Docker 与 `libgodot` 边界）、三阶段多端实施路线与已确认 RFC-01 ~ RFC-08 |
| [高性能架构与百倍加速规范](./docs/performance.md) | 8 大热路径百倍加速预算、C++20 SIMD/`mmap`/单趟流式下载、OS Syscall/`libgodot`/WASM OPFS/Docker 卷与纯 GDScript 加速路径及正确性红线 |
| [核心模块接口契约与错误码](./docs/module-contracts.md) | 10 个核心模块契约、`GdpmResult`、全局错误码/退出码映射，以及 C ABI（`gdpm_c_api.h`）与十一端语言/容器绑定规范 |
| [测试策略与性能基准矩阵](./docs/testing-and-verification.md) | L1–L4 四层测试体系、十一端跨运行时一致性套件（Conformance）、14 项强制安全门禁与双轨性能回归基准 |
| [AI Agent 友好架构规范](./docs/agent-integration.md) | Agent-First CLI（`--dry-run`/`--fields`/`remediation`）、内建 MCP Server（`gdpm mcp` + `plan_hash`）、标准 `SKILL.md` 与 Code Mode（`gdpm schema` + WASM/Docker 沙箱） |

---

## 三阶段实施路线概览

| 阶段 | 目标定位 | 核心交付物 |
| --- | --- | --- |
| **第一阶段（协议定型、GDScript MVP 与 C++ 无运行时内核基座）** | 跑通端到端声明式安装、安全热重载与无运行时 CLI 闭环 | `godot.json` / `godot-lock.json`（v1）共享规范；纯 GDScript MVP（`HTTPRequest` + `DirAccess.create_temp("gdpm_", true)` + `ZIPReader` + Staging+Swap + `EditorFileSystem` 热重载）；`libgdpm_core`（C++20）与 `gdpm_c_api.h`、无运行时单文件 `gdpm` CLI 二进制雏形 |
| **第二阶段（GDExtension、`Godot_mono` C#、CAS、求解器与 `gdx`）** | 实现零磁盘冗余、多端原生绑定与临时执行 | 单版本扁平化 SemVer + 来源/Flavor 冲突求解器、GitHub 静态索引、文件级 SHA-256 CAS（C++ 直调 `clonefile`/`FICLONE`/`CreateHardLinkW` + GDScript 批处理回退）、`godot-cpp` GDExtension、`Godot_mono` C# 绑定、`gdx` 运行器与 `gdpm pack` |
| **第三阶段（Rust/Node.js/Python/Go、`libgodot`、WASM、Docker 与官方商店桥接）** | 补齐全语言与云原生容器生态、嵌入式引擎、Web/WASI 与企业级 CI | Rust（`gdpm-rs`）/ Node.js（`@gdpm/core` N-API）/ Python（`gdpm` wheel）/ Golang（`gdpm-go` `cgo`+`wazero`）绑定；`libgodot` 按需进程内托管；`gdpm.wasm`（Web + WASI）；多架构 Docker OCI 镜像（`slim` + `godot-4.7.2`）；十一端一致性测试矩阵与官方商店桥接 |

详细的阶段交付物、模块映射与验收标准请查阅 [安全边界与分阶段路线图](./docs/security-and-roadmap.md)。
