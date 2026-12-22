# 高性能架构与百倍加速工程规范（Performance Engineering）

> 本文档属于 **`gdpm` & `gdx`（Godot 4.7.2 包管理方案）** 架构设计文档集。返回总览：[README.md](../README.md) · [文档中心](./README.md)。
> 相关文档：[总体架构](./architecture.md) · [清单与依赖解析](./manifests-and-resolution.md) · [CAS 存储与链接引擎](./storage-and-linking.md) · [多注册表适配器](./registries.md) · [临时工具运行器 `gdx`](./gdx-runner.md) · [CLI 与 CI/CD 规范](./cli-and-ci.md) · [安全边界与实施路线](./security-and-roadmap.md)

本文定义 `gdpm` 与 `gdx` 在 **一核十一端（C++20 原生内核 + 纯 Godot 4.7.2 GDScript 兜底）双轨架构下** 实现端到端 **100 倍级至千倍级性能跃升** 的系统级优化规范。所有优化均以**不破坏任何一条安全红线与确定性不变式**（双层 SHA-256 校验、ZIP 防穿越、`DirAccess.is_link()` 守卫、跨进程锁、`godot-ai` #83 类缓存刷新）为绝对前提。

---

## 1. 端到端性能预算：朴素实现 vs 纯 GDScript 百倍优化 vs C++ 原生核心

以下量化基准以典型中型 Godot 4.7.2 项目（15 个第三方依赖、含 3 个大型插件共 ~2,500 个文件、总计 ~180 MB 资产）为例，对比三档架构的核心耗时：

| 典型场景 | 朴素串行 GDScript | 纯 GDScript 兜底优化 | C++20 原生核心（CLI / GDExtension / FFI / `libgodot`） | 核心加速机制 |
| --- | --- | --- | --- | --- |
| **热安装 / 二次 `install`（无变更）** | 12 – 30 s | **15 – 50 ms**（250x+） | **< 5 ms**（2000x+） | `install-state.json` 状态戳 + O(1) stat 短路，C++ 二进制零 Godot 冷启动 |
| **温缓存全量物化（CI 命中 CAS）** | 25 – 60 s | **150 – 400 ms**（100x+） | **20 – 60 ms**（500x+） | **CAS 全命中零下载** + C++ 直调 `clonefile()`/`FICLONE`/`CreateHardLinkW`（零子进程）；GDScript 走树克隆/PowerShell 批处理 |
| **冷安装（解压 + 哈希 + CAS 入库）** | 15 – 35 s | **300 – 800 ms**（40x–100x） | **80 – 200 ms**（不含带宽） | C++ 原生线程池 + SHA-NI/ARMv8 Crypto 硬件 SHA-256；GDScript 走 `WorkerThreadPool` 多实例 `ZIPReader` + 批量设只读 |
| **静态索引与 CAS 元数据加载** | 800 ms – 2.5 s | **5 – 20 ms**（100x+） | **< 2 ms** | 按项目分片 `projects/<hash>.json` + C++ 零拷贝解析 / GDScript `store_var(..., false)` 二进制镜像 |
| **多包编辑器热重载** | 15 – 45 s | **200 ms – 1.5 s**（20x–100x） | **200 ms – 1.5 s** | 多包合并为**单次 `EditorFileSystem.scan()`**；纯资源更新走定向 `update_file()` + `reimport_files()` |
| **`store verify`（20 GB / 50,000 对象）** | 40 – 120 s | **0.2 s（`--fast`） / 2 – 5 s** | **0.05 s（`--fast`） / 0.8 – 2 s** | `--fast` 元数据巡检；全量模式满核并行流式 SHA-256 |
| **`gdx` 热缓存启动** | 600 ms – 1.5 s | **150 – 300 ms** | **< 50 ms（`libgodot` 进程内） / 150 ms（直达）** | 薄壳 `fast_index.tsv` 单进程直达；启用 `libgodot` 宿主时进程内托管零额外进程派生 |

---

## 2. 八大热路径优化规范

### 2.1 状态戳短路：热安装 O(1) 跳过（`install-state.json`）

在本地研发频繁执行 `gdpm install`（如切分支、启动脚本预检）时，绝大部分依赖包并未发生变化。

- **状态记录**：每次成功物化并在 `EditorFileSystem` 同步完成后，内核写入项目本地状态文件 `.godot_pm/install-state.json`（被 Git 忽略），记录：
  - `lockfile_manifest_hash` 与 `lockfile_sha256`；
  - 每个已物化包的 `version`、`import_method`、`extraction_digest`、`file_count`、`total_bytes`，以及包内文件的轻量 `(size, mtime_ns, file_id)` 摘要表（C++ 核心记录纳秒级 `mtime_ns` 与 POSIX `st_ino`/Windows FileIndex，GDScript 兜底记录微秒/秒级 `mtime`，彻底避免粗粒度时间戳同秒修改撞车）。
- **短路判定**：再次执行 `install` 时，先核对以下四项前提：① 目标包不在 `.godot_pm/ejected.json` 中（若已弹出则显式输出 `SKIP (ejected)`，绝不静默覆盖开发者修改）；② **实际生效的 `import_method`**（含 CLI `--import-method` 覆盖值）与状态戳一致；③ 非 `source: "local"` 依赖（本地依赖需额外校验其目录内 `godot.json` 的 `mtime`/`sha256` 以感知新增传递依赖）；④ `res://addons/<pkg>/` 存在且全部受管文件的 `size` 与 `mtime_sec` 与 `install-state.json` 一致。四项全满足则**直接跳过网络、解压、CAS 入库、物化与扫描**，耗时压缩至毫秒级。
- **正确性护栏**：
  - 任一文件缺失、`size`/`mtime_sec` 变更、生效 `import_method` 改变、锁文件变化，或传入 `--force` / `--verify`，立即对该包回退至完整 SHA-256 校验与 Staging+Swap 重建。
  - 在 `ci-install` 模式下，仅当工作区已存在完整 `addons/`（如复用缓存的 Self-Hosted Runner）且通过状态核验时启用跳过；全新 CI 工作区进入 §2.2 的零下载快速路径。

### 2.2 CAS 全命中零下载与多核并行入库（`WorkerThreadPool`）

1. **CAS 全命中零下载短路（Zero-Download Fast Path）**：
   - 当 `godot-lock.json` 已锁定目标包及其完整的 `files.*.sha256` 映射表时，安装器在发起任何归档 HTTPS 下载前，先并发核验该包全部文件的 `sha256` 是否均已存在于同卷 `<store>/files/<h[0:2]>/<h[2:]>` 且文件大小一致。
   - **若 100% 命中，完全跳过 HTTPS 下载与 ZIP 解压**，直接进入批量物化阶段。在 CI 命中 CAS 缓存或开发者切换已有历史分支时，可将数十秒下载解压降至 0 ms。
2. **多实例 `ZIPReader` 并行解压与原生 C++ 哈希**：
   - `ZIPReader` 单个实例非线程安全，但**多个工作线程各自独立 `open()` 同一只读 ZIP 归档完全安全**。
   - 对未命中 CAS 的新下载归档，主线程先快速读取文件清单并完成路径防穿越、Zip Bomb、大小写冲突与 `exclude` 过滤；随后按文件体积均衡切分为 **`min(OS.get_processor_count(), 8)` 个粗粒度工作分片**（避免每文件提交一个任务饥饿编辑器主线程或引发上下文切换风暴），通过 `WorkerThreadPool.add_group_task()` 派发并在阶段结束或退出前强制 `wait_for_group_task_completion()` 回收：
     - 各线程独立打开只读 `ZIPReader` 解压分配到的分片、调用引擎原生 C++ `HashingContext.HASH_SHA256`（mbedTLS）、写入 `<store>/tmp/<nonce>` 并原子 `rename` 入 `files/`；
     - 超过 `16 MiB` 的大文件采用分块 `HashingContext.update()` 流式处理，控制峰值内存。
3. **批量权限合并（消除 N 次 `chmod`/`attrib` 派生）**：
   - 严禁对每个新入库的 CAS 文件单独调用 `OS.execute("chmod", ...)` 或 `OS.execute("attrib", ...)`。
   - 收集本批次所有新入库文件路径，在入库收尾阶段合并为**单次批量系统调用**（POSIX 单次 `chmod 0444` 经参数分片或 `xargs`；Windows 合并入下方 PowerShell 批处理），将 500 次进程派生降为 **1 次**。

### 2.3 零进程爆炸的跨平台批量物化引擎

在 2,000 个文件的中型项目上，逐文件派生子进程是 Windows/macOS 安装最严重的性能黑洞。物化引擎强制采用以下跨平台批处理协议，并结合 `WorkerThreadPool` 对多个独立包的 Staging 目录并行执行：

| 平台与文件系统 | 批量物化协议（零逐文件进程派生） | 安全与边界保证 |
| --- | --- | --- |
| **macOS APFS** | **首选目录级树克隆**：对含 `>= 32` 文件的包，先在 `<store>/tmp/tree_<nonce>/` 原子装配再 `rename` 为 `<store>/trees/<tree_sha256>/`（绝不暴露半装配目录给并发进程），物化时**单次 `cp -c -R`** 在内核态毫秒级克隆整棵目录树；其余场景通过单次 `/bin/sh` 读取临时响应文件批量执行 `cp -c` | `trees/<tree_sha256>/` 仅含不可变包源文件，绝不含 `.import`/`.uid`；`projects/<hash>.json` 同步登记 `referenced_trees` 供 `store prune` 回收，杜绝孤儿树泄漏 |
| **Linux Btrfs / XFS** | 优先同卷原子树克隆 `cp --reflink=always -r`，其余场景单次 `/bin/sh` 读取响应文件批量 `cp --reflink=always` | 同上；跨子卷探针失败时自动切至批量 `ln` 或 `copy` |
| **Linux ext4 / POSIX 硬链接** | 先在 GDScript 中对唯一父目录去重并预创建，再由单次 `/bin/sh` 读取响应文件批量执行 `ln` | 响应文件使用 NUL 或严格单引号转义，杜绝文件名空格/Shell 注入 |
| **Windows NTFS 硬链接** | **严禁逐文件调用 `cmd /c mklink /H`**。先在 GDScript 去重预创建唯一父目录，将 `(src, dst)` 映射写入 UTF-8 响应文件，通过单次 `powershell.exe -NoProfile -NonInteractive -EncodedCommand <base64>` 内联脚本调用 `[IO.File]::ReadAllLines($f, [Text.Encoding]::UTF8)`（规避 PowerShell 5.1 默认 ANSI/GBK 乱码与 `.ps1` 执行策略限制），循环执行 `New-Item -ItemType HardLink` 并同步对新 CAS 实体设 `ReadOnly`；若企业策略禁用 PowerShell 则回退分片 `cmd /c`（每片 `< 6000` 字符） | 无需管理员权限或开发者模式；完整支持 UTF-8 中文与空格路径；突破 `cmd.exe` 8191 字符限制；单文件触发 NTFS 1024 链接上限时在同进程内 `catch` 并降级为 `[IO.File]::Copy()`，不中断整批物化 |

### 2.4 CAS 索引冷热分离与 `store_var(..., false)` 二进制缓存

当全局 CAS 积累数万个对象与数十个项目时，每次安装都全量解析并重写单个庞大的 `index.json` 会成为 I/O 与 JSON 解析瓶颈。

1. **项目引用按项目分片（Eliminate Global Write Contention）**：
   - 将原全局 `index.json` 中的 `projects` 拆分为独立目录 `<store>/projects/<project_root_sha256>.json`（每项目仅数 KB）。
   - 常规 `install` / `ci-install` / `add` 只需原子写入当前项目自己的 1 个小文件（`<hash>.json.<pid>.tmp` → `rename`），**不再全量反序列化或重写全局对象表**，大幅缩短 `<store>/.lock` 持有时间至毫秒级。
   - `store prune` 与 `store status` 在持锁后聚合 `<store>/projects/*.json` 计算全局可达集合。
2. **Godot 原生 C++ 二进制只读缓存镜像（`FileAccess.store_var`）**：
   - 对高频读取的静态注册表索引缓存（`.godot_pm/cache/registry/*.json`）与 CAS 对象元数据摘要，保留 JSON 作为人类可读、可审计的权威真值，同时在同级维护二进制加速镜像（`*.bin`）。
   - 写入调用 `file.store_var(payload, false)`，读取调用 `file.get_var(false)`——**强制 `allow_objects = false`**，仅允许纯数据基础类型（`Dictionary`/`Array`/`String`/`int`/`float`/`bool`/`PackedByteArray`），彻底杜绝对象反序列化安全风险，同时获得比 `JSON.parse_string()` 快 **10x–30x** 的原生 C++ 加载速度。
   - 每个 `.bin` 镜像头部嵌入 `cache_schema_version`、`godot_engine_version` 与源 JSON 的 `source_sha256`；任一字段不匹配或校验失败时静默丢弃并从源 JSON 自动重建，保证 100% 向前/向后兼容。

### 2.5 网络层并发解耦、Singleflight 去重与惰性求解

1. **双队列 `HTTPRequest` 并发池（默认 8 连接）**：
   - 元数据小请求（JSON 索引、GitHub API、Raw `godot.json`）与大体积 ZIP 归档下载分池调度（例如元数据 6 路 + 下载 4 路，受 `.gdpmrc` `max_concurrency` 约束），避免一个 200 MB 美术包阻塞整个依赖图的元数据探测。
2. **请求合并（In-Flight Singleflight）**：
   - 单次求解会话内，对同一规范化 URL 的并发元数据请求自动挂载到同一个在途 Promise/Signal，零重复网络往返。
3. **惰性清单拉取 + 高效求解器（受 PubGrub / uv 启发）**：
   - **整数化 SemVer**：版本字符串仅在入队时解析一次，区间求交退化为 O(1) 整数比较。
   - **Top-1 惰性预读**：求解器先依据 `list_versions` 与宿主 `godot_version` 筛出满足约束的最高候选版本，**仅拉取该 Top-1 版本的 `godot.json`**，绝不预读历史版本；仅当发生冲突回溯时才按需拉取次优候选。
   - **MRV 启发式与冲突记忆化**：优先展开候选空间最小的包（Minimum Remaining Values），并缓存已证实不可行的 `(pkg_a@v1, pkg_b@v2)` 冲突对，杜绝菱形依赖下的指数级重复回溯。

### 2.6 编辑器热重载合并与增量定向刷新

大型 Godot 项目中全量 `EditorFileSystem.scan()` 动辄耗时 10–30 秒。

- **全批次合并单次扫描（Coalesced Scan）**：无论是 `install` 20 个包还是批量 `update`，所有包均在完成 Staging + Swap 原子切换之后，**统一仅触发一次** `not fs.is_scanning()` → `fs.scan()` → `await fs.filesystem_changed`（保持严格规避 `godot-ai` #83 的类缓存刷新时序）。
- **纯资产微更新定向刷新**：当检测到本次变更仅修改已有非脚本资源（未增删目录、未引入或改动 `.gd` 中的 `class_name` 与 `plugin.cfg`）时，仅对受影响路径调用 `fs.update_file(path)` 与 `fs.reimport_files(paths)`，跳过全树扫描。

### 2.7 `gdx` 热缓存单进程直达（消除双重引擎冷启动）

当通过 `gdx` 薄壳执行工具时，若每次都先起一个 Godot 进程运行 `cli.gd`、再由 `cli.gd` 派生第二个 Godot 进程运行目标工具，会付出双倍引擎冷启动开销。

- **快速路由表（`gdpm_dlx/fast_index.tsv`）**：`gdx` 成功装配并校验远程工具后，在缓存根目录通过 `.tmp.<pid>` 原子 `rename` 更新轻量制表符索引（记录 `<tool>@<ver> \t <abs_entry.gd> \t <tool_root> \t <deps_dir> \t <mode> \t <expires_epoch> \t <requires_editor>`）。
- **薄壳单进程直达（严格保留 Tier 1 本地优先与环境变量契约）**：再次运行 `gdx <tool>@<ver> <args>` 时，仅在同时满足以下条件时走直达路径：① 未传 `--no-cache`；② 若未显式指定 `@ver`（或非 `dlx`），确认当前项目 `addons/` 下无本地同名 `bin`（不破坏 Tier 1 本地优先）；③ 命中 `fast_index.tsv` 中未过期、`requires_editor == false`、`<abs_entry.gd>` 物理存在且（若声明了 `deps_dir`）`<deps_dir>` 目录物理存在的条目。满足后薄壳先导出 `GDPM_TOOL_ROOT` 与 `GDPM_TOOL_DEPS_DIR`，直接执行：

  ```bash
  GDPM_TOOL_ROOT=<tool_root> GDPM_TOOL_DEPS_DIR=<deps_dir> godot --headless --path <cwd> --script <abs_entry.gd> -- <args>
  ```

  直接省去外层 `cli.gd` 进程启动；其余任意情况无缝回退至 `cli.gd` 完整三层解析流程。

### 2.8 多核并行 `store verify` 与 `--fast` 巡检

- **`store verify --fast`**：仅验证 CAS 文件存在性、`size` 一致性及目录/文件权限位，50,000 对象可在数十至数百毫秒内完成日常健康检查。
- **`store verify`（全量并行）**：C++ 核心采用独立线程池 + 硬件加速 SHA-256（SHA-NI / ARMv8 Crypto）；GDScript 兜底通过 `WorkerThreadPool` 满核并行调用原生 C++ `FileAccess.get_sha256(path)`（内部流式读取，零内存拷贝），跑满 NVMe/SSD 顺序与并发读吞吐。

### 2.9 C++20 原生核心（`libgdpm_core`）极限优化规范

在无运行时 C++ 二进制、GDExtension 及 C ABI 绑定（Rust / Node.js / Python / C#）路径下，进一步压榨硬件与内核极限，将核心延迟压至亚十毫秒级：

1. **SIMD JSON 解析 + 不可变只读 `mmap` 二进制索引**：
   - 使用 `simdjson` On-Demand API（AVX2 / NEON）以 2–4 GB/s 零 DOM 分配流式解析 `godot.json`、`godot-lock.json` 与静态索引，较传统 DOM 解析快 10x–25x。
   - 高频读取的静态注册表与 CAS 索引额外编译为对齐的不可变二进制文件（`*.mmap`，头部含魔数、Schema 版本、字节序与源 JSON `source_sha256`），通过 `mmap` / `MapViewOfFile` 零拷贝二分查找，加载耗时 `< 0.1 ms`。
2. **单趟流式下载-哈希（Single-Pass）+ HTTP/2 多路复用 + ZIP Range 局部预读**：
   - 网络接收回调落盘的同时实时喂入硬件加速 `SHA256_Update()`（x86_64 SHA-NI / ARMv8 Crypto），下载完成即同步产出 `archive_sha256`，彻底消除全盘二次重读。
   - 同 Host 复用 HTTP/2 长连接与 TLS Session Resumption，并发多路复用 16+ 元数据流。
   - 对支持 `Accept-Ranges: bytes` 的远程归档，仅需预读 `godot.json`/`plugin.cfg` 时先用 `Range: bytes=-65536` 拉取 ZIP 尾部中央目录（64 KB）再精确拉取单条目（`< 4 KB`），无需下载整包即可完成求解（上游返回 `200 OK` 时无缝复用响应流作为完整下载）。
3. **`libdeflate` 高速解压 + 零 Shell OS Syscall + 后台延迟清理**：
   - 采用 `libdeflate`（完全兼容 RFC 1951 标准 ZIP）替代传统 `zlib`，解压吞吐提升 2x–4x。
   - POSIX 使用 `openat()`/`linkat()`/`clonefile()`/`ioctl(FICLONE)` 绕过深层路径重复解析；Windows 直接调用 `CreateHardLinkW`、`DeviceIoControl(FSCTL_SET_REPARSE_POINT)` 与 `RemoveDirectoryW` 并统一加 `\\?\` 长路径前缀（支持 32,767 字符，零 `cmd.exe`/PowerShell 派生）。
   - Staging 原子 `rename` 切换并更新 `install-state.json` 后，编辑器内对 `.godot_pm/backup/<pkg>_<nonce>/` 的递归清理交由后台线程异步执行（严格遵守 `is_link()` 守卫），不阻塞 UI 与热重载触发。

### 2.10 `libgodot` 进程内托管、WASM（OPFS）、Golang 与 Docker 容器专属加速

- **`libgodot` 进程内托管**：独立 C++/Rust/Go/Python/Node.js/C# 宿主按需动态加载 `libgodot` 执行资源预导入与模式一 `gdx` 脚本，消除外部进程派生。**严格单次生命周期约束**：同一 OS 进程生命周期内仅允许 1 次 `libgodot` 创建-执行-销毁闭环（避免引擎 C++ 全局静态状态跨轮残留）；多项目或 `requires_editor: true` 模式三仍强制走外部短生命周期子进程隔离。
- **WASM（Web 编辑器 / WASI）与 Golang（`cgo`/`wazero`）优化**：浏览器端强制运行于 Dedicated Web Worker，启用 WASM SIMD128 与 `WebAssembly.instantiateStreaming` 流式编译；文件落盘优先使用 **OPFS 同步访问句柄（`FileSystemSyncAccessHandle`）**（比 IndexedDB 异步逐文件事务快 50x–100x），不支持 OPFS 的环境自动回退 IndexedDB 单事务批量写入。Golang `cgo` 路径与 C++ 同速，零 CGO 模式通过 `wazero` 编译缓存复用 `gdpm.wasm` 实例以消除重复 JIT 开销（物化走安全 `copy`）。
- **Docker / OCI 容器卷优化**：在 BuildKit / Kubernetes CI 中将 CAS 缓存卷与工作区挂载在同一底层文件系统时直接命中硬链接/Reflink；跨挂载点或触发 OverlayFS copy-up 边界时自动降级为原生多线程 `copy`，避免容器内隐式跨层写放大。

---

## 3. 性能与正确性红线对照表（Zero-Compromise Checklist）

以下红线确保任何性能优化**绝不引入竞态、安全降级或跨平台缺陷**：

| 优化手段 | 潜在风险 | 强制正确性护栏 |
| --- | --- | --- |
| `install-state.json` 热短路 | 本地篡改、`eject` 被覆写、`--import-method` 切换被忽略、`local` 新增传递依赖 | 先查 `ejected.json`、比对生效 `import_method`、校验 `local` 包 `godot.json` 摘要及全量文件 `size`+`mtime_sec`；提供 `--verify` / `--force` 强制全量校验 |
| CAS 全命中零下载 | 共享存储中某文件被外部程序损坏 | 核对 CAS 实体存在与 `size`；CAS 目录严格 `0700` + 文件 `0444`/只读；不可信共享 Runner 可传 `ci-install --verify-store` 强制全量重算 SHA-256 |
| `WorkerThreadPool` 并行解压 | `ZIPReader` 非线程安全、饥饿编辑器线程或退出泄漏 | 按 `min(CPU, 8)` 粗粒度分片 + 每线程独立只读 `ZIPReader` + 强制 `wait_for_group_task_completion()`；禁止工作线程访问 `EditorInterface` |
| `store_var` / `mmap` 二进制缓存 | 反序列化对象漏洞、`mmap` 文件被原地截断触发 `SIGBUS` 或跨版本不兼容 | `store_var` 强制 `allow_objects = false`；`*.mmap` 仅允许写临时文件后原子 `rename` 替换（绝不原地截断已映射 inode）；头部校验版本与 `source_sha256`，异常自动回退 JSON 重建 |
| HTTP Range ZIP 局部预读 | 上游不支持 Range、仅预读跳过校验或 Split-View 投毒 | 仅在 `206 Partial Content` 时走局部预读（`200 OK` 直接复用完整流）；正式下载解压后必须二次比对实际 `godot.json` 与预读摘要一致，且不跳过完整归档与文件级 SHA-256 校验 |
| APFS `clonefile` / `cp -c -R` 树克隆 | 并发读到半装配树、`.import`/`.uid` 污染或 `trees/` 孤儿泄漏 | `tmp/tree_<nonce>` 装配完原子 `rename` 入 `trees/`；绝不含 `.import`/`.uid`；`projects/<hash>.json` 登记 `referenced_trees` 供 `store prune` 回收 |
| Windows 批量硬链接 & 延迟清理 | PowerShell 5.1 乱码、NTFS 1024 上限、CLI 退出残留后台线程 | C++ 路径直调 `CreateHardLinkW`；GDScript 路径走 `-EncodedCommand` + UTF-8 读清单（超 1024 降级 `Copy`）；CLI 退出前必须回收清理线程，仅编辑器长驻进程异步后台清理 |
| `libgodot` 进程内托管 & WASM OPFS | 引擎 C++ 全局静态状态跨轮残留或主线程不可用 `createSyncAccessHandle` | `libgodot` 严格单进程单次创建-执行-销毁闭环，多轮/`requires_editor: true` 走外部进程；WASM 强制运行于 Dedicated Web Worker，不支持 OPFS 时回退 IndexedDB 批量事务 |
| `gdx` 薄壳单进程直达 | 并发写损坏 `fast_index.tsv`、绕过安全确认或缺失 `deps_dir` | `fast_index.tsv` 须 `.tmp.<pid>` 原子 `rename` 写入；核对无本地冲突、入口与 `deps_dir` 物理存在、未过期且 `requires_editor == false`；直达前导出 `GDPM_TOOL_ROOT` 与 `GDPM_TOOL_DEPS_DIR` |
