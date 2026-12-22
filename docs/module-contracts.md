# 核心模块接口契约与错误码规范（Module Contracts）

> 本文档属于 **`gdpm` & `gdx`（Godot 4.7.2 多入口包管理方案）** 架构设计文档集。返回总览：[README.md](../README.md) · [文档中心](./README.md)。
> 相关文档：[总体架构](./architecture.md) · [清单与依赖解析](./manifests-and-resolution.md) · [JSON Schema 规范](./json-schema.md) · [CAS 存储与链接引擎](./storage-and-linking.md) · [多注册表适配器](./registries.md) · [临时工具运行器 `gdx`](./gdx-runner.md) · [CLI 与 CI/CD 规范](./cli-and-ci.md) · [高性能架构](./performance.md) · [AI Agent 规范](./agent-integration.md) · [测试与验收矩阵](./testing-and-verification.md)

本文档为同源内核（`libgdpm_core` C++20 与纯 GDScript 兜底）下 10 个核心模块定义**零歧义的公开接口签名、强类型数据模型（DTO）、异步协程约定、全局稳定错误码映射表以及十一端 C ABI 绑定契约**，供 Phase 1–3 多端并行编码时严格遵循。契约已落地于 `core_cpp/` 与 `addons/gdpm/` 并由 `T1–T70` 自动化门禁持续校验。

---

## 1. 全局公共基础类型与错误码规范

### 1.1 `GdpmResult` 统一返回对象（零异常传播）

所有可能失败的内核同步/异步函数一律返回 `GdpmResult`（详见 [总体架构 §3.1](./architecture.md#31-统一返回值与错误传播契约gdpmresult)），禁止裸返回 `null` 或裸 `Error` 枚举：

| 工厂方法 / 字段 | 类型签名 | 说明 |
| --- | --- | --- |
| `GdpmResult.success(val: Variant, warns: Array[String] = [])` | `static -> GdpmResult` | 构造成功结果（`ok = true`, `exit_code = 0`） |
| `GdpmResult.fail(code: String, exit: int, msg: String, ctx: Dictionary = {})` | `static -> GdpmResult` | 构造失败结果（`ok = false`），附带机器可读错误码与诊断上下文 |
| `merge_warnings(other: GdpmResult)` | `-> void` | 透传合并下游调用产生的非致命告警 |

### 1.2 全局稳定错误码与 CLI 退出码映射表

| `error_code`（机器可读） | 归属模块 | CLI 退出码 | 典型触发场景 |
| --- | --- | :---: | --- |
| `ERR_INVALID_ARGS` | `cli` | `2` | 未知子命令、非法标志或缺少必填参数 |
| `ERR_MANIFEST_INVALID` | `manifest` | `2` | `godot.json` 语法错误、包名非法、路径越界或大小写重复 |
| `ERR_LOCKFILE_UNSUPPORTED` | `lockfile` | `2` | `lockfile_version` 高于当前内核支持版本或结构损坏 |
| `ERR_SEMVER_CONFLICT` | `resolver` | `3` | 同名包 SemVer 区间交集为空且无根 `overrides` 裁决 |
| `ERR_SOURCE_CONFLICT` | `resolver` | `3` | 同名包被不同上游仓库或不同注册表引用（跨源冲突） |
| `ERR_GODOT_VERSION_INCOMPATIBLE` | `resolver` | `3` | 所有候选包版本均不满足当前宿主 Godot 4.7.2 版本 |
| `ERR_ENGINE_FLAVOR_MISMATCH` | `resolver` | `3` | 包要求 `engine_flavor: "mono"`（或 `"standard"`）但与当前宿主引擎形态不匹配 |
| `ERR_REGISTRY_NOT_FOUND` | `registry` | `4` | 包名、仓库或指定 Tag/Release 返回 HTTP 404 |
| `ERR_AUTH_REQUIRED` | `registry` | `4` | 私有源返回 401/403（非限流）且未配置有效 Token |
| `ERR_RATE_LIMITED` | `registry` | `4` | 触发 GitHub/上游 403/429 速率限制且重试耗尽 |
| `ERR_UPSTREAM_5XX` | `registry` | `4` | 上游服务异常（含新版 Asset Store Beta 500） |
| `ERR_NETWORK_TIMEOUT` | `registry` | `4` | 连接/读取超时或 TLS 证书校验失败 |
| `ERR_SCHEMA_INVALID` | `registry` | `4` | 响应非合法 JSON（如 HTML/HTMX 页面）或缺少必要字段 |
| `ERR_UNSUPPORTED_OPERATION` | `registry` | `4` | 适配器不支持目标能力（如旧版 AssetLib 传递依赖或未开启实验性 Asset Store） |
| `ERR_HASH_MISMATCH` | `installer`, `cas_store` | `5` | 归档 SHA-256 或文件级 SHA-256 校验失败（排除 Tag 重压缩漂移） |
| `ERR_ZIP_SECURITY_VIOLATION` | `installer` | `5` | 检测到 `..` 路径穿越、Zip Bomb、归档内大小写冲突或 Windows 保留名 |
| `ERR_USER_REJECTED` | `installer`, `gdx_runner` | `5` | 用户拒绝审阅确认、非 TTY 缺 `--yes`、或拒绝 `executable_paths` |
| `ERR_STORE_PERMISSION_UNSAFE` | `cas_store` | `5` | CAS 目录非当前用户独占权限（如多用户可写） |
| `ERR_FS_IO_FAILED` | `cas_store`, `linker` | `6` | 磁盘满、权限不足、或跨卷硬链接被显式禁用降级 |
| `ERR_LOCAL_DEP_MISSING` | `installer` | `6` | `ci-install` 模式下 `source: "local"` 相对路径不存在 |
| `ERR_SELF_UPDATE_IN_EDITOR` | `installer`, `editor_bridge` | `6` | 试图在运行中的编辑器内热升级/卸载 `gdpm` 自身 |
| `ERR_LOCKFILE_DRIFT` | `lockfile`, `installer` | `7` | `ci-install` / `--frozen-lockfile` 缺失锁文件或 `manifest_hash` 失配 |
| `ERR_CANCELLED` | `installer`, `gdx_runner` | `130` | 收到 SIGINT 或编辑器进度条点击取消/停止 |

---

## 2. 核心数据模型（DTO）契约

所有 DTO 均继承 `RefCounted`，支持确定性 `to_dict() -> Dictionary` 与 `from_dict(d: Dictionary) -> GdpmResult`，严禁在 DTO 内部持有 `Node` 或 `EditorInterface` 引用（确保可安全跨线程或离线单测）：

| 模型类名 | 核心字段 | 归属模块 |
| --- | --- | --- |
| `ManifestModel` | `schema_uri: String`, `name: String`, `version: String`, `godot_version: String`, `engine_flavor: String`, `runtime: String`, `install_root: String`, `cache_dir: String`, `store_dir: String`, `import_method: String`, `registries: Dictionary`, `dependencies: Dictionary[String, DepSpec]`, `dev_dependencies: Dictionary[String, DepSpec]`, `overrides: Dictionary`, `bin: Dictionary`, `requires_editor: bool`, `executable_paths: PackedStringArray`, `resource_pack: String` | `manifest` |
| `DepSpec` | `pkg_id: String`, `source: String`, `version_range: String`, `repo: String`, `registry: String`, `asset_id: String`, `store_url: String`, `subfolder: String`, `exclude: PackedStringArray`, `auto_enable: bool`, `local_path: String`, `link: bool`, `is_dev: bool` | `manifest` |
| `LockfileModel` | `lockfile_version: int`, `gdpm_version: String`, `godot_version_constraint: String`, `manifest_hash: String`, `root_dependencies: Dictionary`, `packages: Dictionary[String, LockedPackage]` | `lockfile` |
| `LockedPackage` | `pkg_id: String`, `version: String`, `dev: bool`, `source: String`, `resolved_from: Dictionary`, `download_url: String`, `archive_sha256: String`, `strip_single_root: bool`, `subfolder: String`, `exclude: PackedStringArray`, `executable_paths: PackedStringArray`, `dependencies: Dictionary`, `overridden: bool`, `auto_enable: bool`, `bin: Dictionary`, `requires_editor: bool`, `files: Dictionary[String, LockedFileMeta]` | `lockfile` |
| `LockedFileMeta` | `sha256: String`, `size: int`, `executable: bool` | `lockfile` |
| `ResolvedGraph` | `packages: Dictionary[String, ResolvedNode]`, `install_order: PackedStringArray`, `warnings: Array[String]` | `resolver` |
| `ReviewPlan` | `pkg_id: String`, `old_version: String`, `new_version: String`, `source_url: String`, `archive_sha256: String`, `link_mode: String`, `entries: Array[ReviewFileEntry]`, `risk_files: PackedStringArray`, `executable_paths: PackedStringArray`, `default_enable: bool` | `installer` |

---

## 3. 十大子系统公开方法签名契约

> 约定：下列 10 个子系统同时对应 **`libgdpm_core`（C++20 `gdpm::*Service`）** 与 **纯 GDScript 兜底（`addons/gdpm/core/*.gd`）** 的同源行为契约；错误码枚举、退出码映射与 Draft 2020-12 Schema 均由 SSOT 元数据自动生成。标注 `[async]` 的方法使用 Godot 4 协程（`await`），调用方必须 `await`；标注 `[thread-safe]` 的方法可安全在 `WorkerThreadPool` / C++ 线程池中调用，严禁触碰 SceneTree。

### 3.1 `manifest.gd`（清单解析与校验）

- `load_from_file(abs_path: String) -> GdpmResult` — 解析并校验 `godot.json`，返回 `ManifestModel`。
- `validate_manifest(model: ManifestModel, plugin_cfg_path: String = "") -> GdpmResult` — 执行包 ID 规范、路径沙箱、大小写重名及可选 `plugin.cfg` 版本一致性校验。
- `compute_manifest_hash(model: ManifestModel) -> String` — 对影响求解与物化的字段子集按递归键序规范化后计算 `sha256:...`。
- `save_to_file(abs_path: String, model: ManifestModel) -> GdpmResult` — 确定性 2 空格 LF 序列化，先写 `.tmp` 再原子 `rename`。

### 3.2 `lockfile.gd`（确定性锁文件管理）

- `load_from_file(abs_path: String) -> GdpmResult` — 校验 `lockfile_version == 1` 并返回 `LockfileModel`。
- `verify_against_manifest(lock: LockfileModel, manifest: ManifestModel) -> GdpmResult` — 核对 `manifest_hash`，失配返回 `ERR_LOCKFILE_DRIFT`（退出码 `7`）。
- `save_to_file(abs_path: String, lock: LockfileModel) -> GdpmResult` — 使用 `JSON.stringify(d, "  ", true)` 递归键序排序、末尾单 LF，原子替换落盘。

### 3.3 `resolver.gd`（扁平化 SemVer 与来源冲突求解器）

- `parse_semver(ver_str: String) -> GdpmResult` `[thread-safe]` — 解析为整数化 `(major, minor, patch, prerelease)` 结构。
- `parse_range(range_str: String) -> GdpmResult` `[thread-safe]` — 解析 `^`/`~`/`>=`/`||` 为区间并集。
- `intersect_ranges(a: Variant, b: Variant) -> Variant` `[thread-safe]` — O(1) 整数边界求交集。
- `resolve(manifest: ManifestModel, existing_lock: LockfileModel, registry_router: Object, opts: Dictionary) -> GdpmResult` `[async]` — 执行来源一致性校验、Top-1 惰性预读、MRV 启发式与冲突记忆化回溯，输出扁平 `ResolvedGraph`。

### 3.4 `registry_adapter.gd` 与多注册表路由（`registry`）

- 统一基类契约见 [多注册表适配器 §2.1](./registries.md#21-核心方法接口契约-已确认规范)：`list_versions`、`fetch_version_manifest`、`resolve_download`、`search` 均返回 `GdpmResult` `[async]`。
- `HttpPoolClient.request_json(url: String, headers: PackedStringArray, cache_opts: Dictionary) -> GdpmResult` `[async]` — 内置 Singleflight 去重、ETag/304、二进制 `.bin` 镜像（`allow_objects = false`）与指数退避重试。
- `HttpPoolClient.download_file(url: String, dest_abs_path: String, headers: PackedStringArray) -> GdpmResult` `[async]` — 流式落盘，鉴权请求强制 `max_redirects = 0`，手动跟随重定向并在跨 Host 时剥离 `Authorization`/`Cookie`。

### 3.5 `cas_store.gd`（按卷分库 SHA-256 CAS）

- `resolve_store_root(project_root: String, explicit_store_dir: String) -> GdpmResult` — 执行显式覆盖 → 系统默认卷探针 → 同卷 `.gdpm-store` → `.godot_pm/store` 回退决策。
- `acquire_lock(store_root: String, timeout_ms: int = 10000) -> GdpmResult` / `release_lock(lock_handle: Variant) -> void` — 管理 `<store>/.lock` 跨进程排他锁与陈旧锁回收。
- `check_blobs_present(store_root: String, files_map: Dictionary) -> Dictionary` — 批量检查 `files/<h[0:2]>/<h[2:]>` 存在性与大小，供**CAS 全命中零下载短路**判定。
- `ingest_archive_parallel(store_root: String, zip_path: String, extraction_cfg: Dictionary) -> GdpmResult` — 主线程完成 ZIP 安全审计，经 `WorkerThreadPool.add_group_task()`（上限 `min(CPU, 8)`）并行解压 + 原生 `HASH_SHA256` 原子入库 + 单次批量设只读。
- `register_project_refs(store_root: String, project_root: String, lockfile_sha256: String, hashes: PackedStringArray, trees: PackedStringArray) -> GdpmResult` — 原子写入 `<store>/projects/<proj_hash>.json`。
- `status(store_root: String) -> GdpmResult` / `verify(store_root: String, opts: Dictionary) -> GdpmResult` / `prune(store_root: String, opts: Dictionary) -> GdpmResult` — 运维三件套（`verify` 支持 `--fast` 与多核并行；`prune` 持锁聚合 `projects/*.json` 并含 10 分钟活跃保护窗口与 `trees/` 同步回收）。

### 3.6 `linker.gd`（跨平台批量物化与 `is_link()` 守卫）

- `probe_capabilities(store_root: String, project_root: String) -> Dictionary` — 0 字节探针实测 `{ can_reflink, can_hardlink, can_symlink, can_junction }`。
- `materialize_batch(store_root: String, target_staging_dir: String, files_map: Dictionary, method: String, tree_sha256: String = "") -> GdpmResult` — APFS 优先原子 `trees/<tree_sha256>/` + `cp -c -R`；Windows 优先 `-EncodedCommand` 单次 PowerShell UTF-8 批量 `New-Item -ItemType HardLink`（受限时回退分片 `cmd /c`）；POSIX 单次 `/bin/sh` 响应文件批处理。
- `create_dir_link(link_path: String, target_path: String) -> GdpmResult` — Windows 优先 `cmd /c mklink /J`，POSIX 使用 `DirAccess.create_link()`。
- `safe_remove_path(abs_path: String, allowed_root: String, cas_store_root: String = "") -> GdpmResult` — 强制先检 `DirAccess.is_link()`（防 #185）；Windows 清理只读硬链接后对 CAS 侧补回 `+R`。

### 3.7 `installer.gd`（事务编排器）

- `plan_install(project_root: String, opts: Dictionary) -> GdpmResult` `[async]` — 执行状态戳短路检查、依赖求解与审阅计划生成（返回 `Array[ReviewPlan]`，尚未修改 `res://addons/`）。
- `execute_install(project_root: String, plans: Array[ReviewPlan], opts: Dictionary) -> GdpmResult` `[async]` — 执行下载/CAS 零下载 → 并行 Staging 预物化 → 停用旧插件 → Swap 原子切换（失败回滚 backup）→ 合并单次热重载 → 更新 `install-state.json` 与 `godot-lock.json`。
- `eject_package(project_root: String, pkg_id: String, force: bool) -> GdpmResult` — 解绑硬链接/软链为独立可写副本并登记 `.godot_pm/ejected.json`。
- `export_prepare(project_root: String, opts: Dictionary) -> GdpmResult` — 审计 `.gdextension` 软链（#109075）与大小写一致（#119526），支持 `--dereference` 与 `--restore`。
- `pack_addon(addon_root: String, opts: Dictionary) -> GdpmResult` — 校验 `plugin.cfg`/`.uid`/`.import`/`executable_paths`，输出 ZIP 与双层 SHA-256 清单。

### 3.8 `editor_bridge.gd`（编辑器安全桥接）

- `is_editor_runtime() -> bool` — **唯一判定入口**：严格返回 `Engine.is_editor_hint()`（严禁 `Engine.has_singleton("EditorInterface")`）。
- `disable_plugins_before_swap(pkg_ids: PackedStringArray) -> Dictionary` — 记录原启用状态并安全停用目标插件。
- `sync_filesystem_coalesced(changed_paths: PackedStringArray, requires_full_scan: bool) -> GdpmResult` `[async]` — 纯资产更新走 `update_file()`/`reimport_files()`；新增包/脚本走 `while fs.is_scanning()` → `fs.scan()` → `await fs.filesystem_changed`（规避 #83）。
- `apply_plugin_enable_state(project_root: String, enable_map: Dictionary) -> GdpmResult` — 编辑器内调用 `set_plugin_enabled()`；无头模式仅在 `.godot/` 存在时合并保存 `project.godot` `[editor_plugins]`（严禁写无 `.godot/` 项目或 `override.cfg`）。

### 3.9 `gdx_runner.gd`（临时工具执行器）

- `resolve_tool(tool_spec: String, project_root: String, opts: Dictionary) -> GdpmResult` `[async]` — 执行 Tier 1 → Tier 2 → Tier 3 解析链，返回待确认/待执行描述符。
- `run_tool(prepared: Dictionary, tool_args: PackedStringArray, callbacks: Dictionary) -> GdpmResult` `[async]` — 自动识别 Windows `*_console.exe`，通过 `OS.execute_with_pipe()` + 日志读取 `Thread` 非阻塞运行，注入 `GDPM_TOOL_ROOT`/`GDPM_TOOL_DEPS_DIR`，支持 `cancel(run_id)` 触发 `OS.kill(pid)` 与临时目录清理。

### 3.10 `cli.gd`（无头 `SceneTree` 入口）

- `_initialize() -> void` — 解析 `OS.get_cmdline_user_args()`（绝不读 `OS.get_cmdline_args()`），路由至对应内核命令（含 `validate`、`schema`、`mcp`、`--dry-run`/`--fields`/`--limit`），按 `--json` 输出单对象信封或人类可读终端日志，最后强制调用 `quit(res.exit_code)`。

---

## 4. 多运行时 C ABI 与十一端语言绑定契约

为保证十一类入口行为 **100% 字节级一致** 且零业务逻辑重复，所有原生、容器及多语言绑定均通过稳定版本化 C ABI（`core_cpp/include/gdpm_c_api.h`）或静态无运行时二进制调用 `libgdpm_core`：

### 4.1 稳定 C ABI 核心契约（`gdpm_c_api.h`）

- **ABI 版本协商**：暴露 `uint32_t gdpm_abi_version(void)`（v1 固定返回 `1`），语言绑定加载时先校验主版本号。
- **不透明句柄与线程安全**：通过 `gdpm_ctx_t* gdpm_ctx_create(const char* config_json)` 与 `void gdpm_ctx_destroy(gdpm_ctx_t*)` 管理上下文生命周期；每个上下文内部持有独立 HTTP 连接池与线程池，可安全跨线程释放/回调。
- **统一 JSON 信封交换与批量防抖**：核心命令统一通过 `gdpm_result_t gdpm_exec_command(gdpm_ctx_t* ctx, const char* req_json, gdpm_progress_cb progress_cb, void* user_data)` 执行，返回包含 `exit_code`（`0`–`7` / `130`）与标准 `--json` 信封字符串的 `gdpm_result_t`，并通过 `void gdpm_result_free(gdpm_result_t*)` 释放内存——彻底规避跨语言复杂结构体 ABI 对齐与所有权泄漏问题；对高频只读检索（如搜索分页、状态汇总）通过单次批量请求返回结果切片，严禁在 FFI 边界循环发起 N 次细粒度调用。

### 4.2 十一端绑定与运行时职责表

| 入口 / 绑定 | 底层对接方式 | 并发与生命周期规范 | 降级与特有能力 |
| --- | --- | --- | --- |
| **1. 无运行时 C++ CLI** | 静态链接 `libgdpm_core` | 原生 C++20 线程池 + OS Syscall（`openat`/`clonefile`/`CreateHardLinkW`/`DeviceIoControl`） | 零外部运行时；支持环境变量 `GDPM_LIBGODOT_PATH` 按需启用 `libgodot` |
| **2. Godot C++ GDExtension** | `godot-cpp` 暴露 `GdpmCore` (`RefCounted`) | 后台 C++ 线程执行 I/O，经 `call_deferred` 发出 `progress` / `completed` 信号 | 缺失平台二进制时由 `plugin.gd` 自动回退纯 GDScript 内核 |
| **3. `libgodot` 嵌入式宿主** | `dlopen` / `LoadLibraryW` 按需加载 `libgodot` | **严格单次生命周期**：同一 OS 进程内仅允许 1 次创建-执行-销毁闭环（避免引擎 C++ 静态状态跨轮残留）；多项目或 `requires_editor: true` 仍走外部子进程隔离 | 未配置 `libgodot` 时透明回退外部 `godot --headless` 子进程 |
| **4. C#（`Godot_mono`）** | 编辑器内调 GDExtension `GdpmCore`；独立 .NET 进程 P/Invoke `gdpm_c_api.h` | 封装为标准 `Task<GdpmResult>`（支持 `CancellationToken`） | 联动 `MonoCsprojSync` 校验 `engine_flavor: "mono"` 并触发 `.csproj` 重载 |
| **5. Rust（`gdpm-rs`）** | `gdpm-sys`（`bindgen`）+ 安全封装 `gdpm` crate | 零拷贝 RAII 自动 `Drop` 释放 `gdpm_result_t`，可选 `tokio` 异步适配与 `libgodot` feature | 与 `godot-rust`（`gdext`）工作区无缝集成 |
| **6. Node.js（`@gdpm/core`）** | N-API 异步工作项（`napi_create_async_work`） | 返回标准 `Promise<GdpmResult>`，绝不阻塞 Node 事件循环 | 缺失预编译 N-API 二进制时自动降级加载内嵌 `gdpm.wasm` |
| **7. Python（`gdpm`）** | `nanobind` / `cffi` 封装 `gdpm_c_api.h` | 调用 `gdpm_exec_command` 时**必须释放 GIL**，支持多线程与 `asyncio` 封装 | 预编译 manylinux / macOS / Windows wheels，直接用于 Blender/DCC 与 CI |
| **8. Golang（`gdpm-go`）** | 构建标签双路径：`cgo` 直调 `gdpm_c_api.h`（享 OS Syscall 硬链接/Reflink）；`CGO_ENABLED=0` 切换纯 Go `wazero` 运行 `gdpm.wasm` | 支持 `context.Context` 取消信号映射至 `gdpm_cancel()`；`Client.Close()` 显式释放上下文并配 `runtime.SetFinalizer` 兜底 | 零 CGO 模式物化自动降级为安全 `copy`（或经 Go `os.Link` 宿主桥接），支持纯静态交叉编译与 `scratch` 容器 |
| **9. WASM（Web / WASI）** | Emscripten 导出 JS Promise / WASI Preview 2 WIT 接口 | Web 端强制运行于 Dedicated Web Worker，优先使用 **OPFS `createSyncAccessHandle`**（降级 IndexedDB 批量事务），启用 SIMD128 | 自动降级 `import_method = "copy"`，禁用宿主链接原语 |
| **10. Docker / OCI 容器** | 多架构镜像封装静态无运行时 `gdpm` 二进制（`slim` 变体 `< 15 MB`）与无头 Godot 4.7.2（`godot-ci` 变体） | 非 root 用户（`UID/GID 10001`）+ 只读根文件系统 + BuildKit 共享 CAS 卷挂载 | 自动探测 OverlayFS 跨层边界（同卷挂载命中硬链接/Reflink，跨层自动安全降级 `copy`）；支持容器化 `gdpm mcp --read-only` |
| **11. 纯 GDScript 兜底** | 直接实现 §3 全部 10 个模块契约 | `WorkerThreadPool.add_group_task()` + `HTTPRequest` 双队列池 | 零原生二进制依赖，与 C ABI 产出字节级一致的锁文件与 `--json` 信封 |
