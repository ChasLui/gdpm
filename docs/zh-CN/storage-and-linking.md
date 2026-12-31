# 存储引擎与混合链接机制（Storage & Linking）

<!-- gdpm:i18n canonical=docs/storage-and-linking.md sha256=96254b74c7a1b8c3 -->

> 本文档定义 `gdpm` 在 Godot 4.7.2 下的文件级内容寻址存储（CAS）、按磁盘卷自动分库、多平台混合链接物化引擎、四大强制安全守卫以及存储运维与垃圾回收（GC）设计。 · [English](../storage-and-linking.md)
>
> **文档导航**：[总览](../../README.zh-CN.md) · [文档中心](./README.md) · [总体架构](./architecture.md) · [清单与依赖解析](./manifests-and-resolution.md) · [JSON Schema 规范](./json-schema.md) · [多注册表适配器](./registries.md) · [临时工具执行器 `gdx`](./gdx-runner.md) · [CLI 与 CI/CD 规范](./cli-and-ci.md) · [高性能架构](./performance.md) · [核心模块契约](./module-contracts.md) · [安全边界与路线图](./security-and-roadmap.md)
>
> **规范基准与工程补全说明**：本文档区分 **基准规范（Baseline）**（源自核心技术方案的既定架构约束）与 **工程细化规范（`[已确认 / RFC-04]`）**（针对 CAS 分片、跨进程锁、能力探测、Syscall/批处理与 GC 算法的定稿规范）。

---

## 1. 为什么 Godot 不能直接将 `res://addons/<pkg>` 软链接到全局缓存

`pnpm` 在 Node.js 生态中放弃了“直接从 `node_modules` 软链接到全局存储”的朴素做法，转而采用“全局内容寻址存储（CAS）+ 硬链接/写时复制（Reflink）+ 项目内独立目录结构”的混合模型。在 **Godot 4.7.2** 中，如果简单地将项目内的 `res://addons/<pkg>/` 整个文件夹软链接（Symlink）到全局共享包目录，会触发四类致命工程问题：

| 缺陷类别 | 底层根因（Godot 4.7.2） | 实际工程后果 |
| --- | --- | --- |
| **1. 项目元数据跨库污染** | Godot 会在资源同级目录写入 `.import` 与 `.uid`（含 4.4 延续至 4.7.2 的 `.gd.uid`、`.shader.uid`）伴生文件。 | 多个项目通过目录软链共享同一物理目录时，不同项目或不同引擎小版本的重新导入、UID 生成会互相覆盖并污染其他工程。 |
| **2. Windows 权限壁垒** | Godot 原生 `DirAccess.create_link()` 在 Windows 上调用符号链接创建接口，强制要求管理员提权或开启系统“开发者模式（Developer Mode）”。 | 普通企业受限桌面机或默认权限的 Windows CI 容器无法运行安装，直接报错失败。 |
| **3. 导出打包兼容隐患** | 社区已记录 macOS `.app` 导出时 `.gdextension` 框架软链接未被正确复制的缺陷（**Godot Issue #109075**）；若符号链接名与目标目录仅存在大小写差异，跨平台导出还会触发 `Case mismatch` 警告（**Godot Issue #119526**）。 | 导出产物在 macOS 上运行时缺失原生动态库崩溃，或跨平台 CI 产生大量构建告警与资源定位异常。 |
| **4. 编辑器误写与全局缓存损坏** | Godot 的安全备份保存机制（`file_access_unix.cpp`）在写入打开的符号链接文件时，会将写操作重定向回链接目标物理文件。 | 开发者在项目 A 中临时调试或编辑器触发自动保存时，会直接改写全局缓存中的共享插件源码，静默破坏同一机器上所有其他项目。 |

因此，`gdpm` 对受管第三方包的核心设计原则是：**每个项目在 `res://addons/<pkg>/` 下拥有独立的真实目录树（隔离 `.import` 与 `.uid`），目录内的不可变包源文件则通过写时复制（Reflink）或文件硬链接（Hard Link）从全局/同卷 CAS 零开销物化**。

---

## 2. 文件级 SHA-256 内容寻址存储（CAS）与按卷分库

### 2.1 文件级去重、存储布局与跨进程并发锁

与 `pnpm` 相同，`gdpm` 的全局存储按**单个文件的内容 SHA-256 哈希**而非整个插件压缩包进行归档。之所以统一采用 SHA-256 而非 SHA-512，是因为 Godot 4.x 原生 C++ `HashingContext.HashType`（mbedTLS）仅内置 `MD5`/`SHA-1`/`SHA-256`，采用原生 SHA-256 可避免纯 GDScript 计算大资产 SHA-512 带来的百倍性能损耗，同时让锁文件哈希字段体积减半。当一个包含大量贴图、3D 模型或 GDExtension 二进制文件的插件发布小版本更新时，未发生字节变更的文件可直接跨版本复用。

**存储目录结构（冷热分离 + 按项目分片）：**

```text
<system_or_volume_store>/              # 全局或按卷自动定位的 CAS 根目录
├── files/                             # 按文件内容 SHA-256 哈希存储的不可变文件实体
│   └── <sha256_prefix>/               # 取 SHA-256 hex 前 2 字符作二级分片目录（256 桶）
│       └── <sha256_rest>              # 剩余 62 字符文件名，只读权限（POSIX 0444 / Windows 只读属性）
├── trees/                             # [性能加速] 可选包级不可变预装配树（仅含包源文件，供 APFS/Btrfs 整树克隆）
│   └── <tree_sha256>/                 # 按过滤后文件清单树哈希索引，绝不含 .import/.uid
├── projects/                          # 按项目分片的引用登记表（每项目 1 个小 JSON，消除全局写锁争用）
│   └── <proj_root_sha256>.json        # 记录 project_root、lockfile_sha256 与 referenced_hashes
├── tmp/                               # 原子写入暂存区（写入校验后 rename 入 files/）
├── .lock                              # 跨进程并发锁文件（含 PID 与时间戳，保护 prune 与聚合操作）
├── index.json / index.bin             # 全局对象元数据（JSON 权威真值 + FileAccess.store_var(..., false) 二进制缓存镜像）
└── .gdignore                          # 防止落入项目目录或扫描路径时被 Godot 编辑器误扫描
```

> **原子入库、多核并行与跨进程并发协议（`[已确认 / RFC-04]`）**：
>
> 1. **CAS 全命中零下载 + 原子入库**：若锁文件中全量 `files.*.sha256` 均已命中同卷 `files/` 且大小一致，直接跳过下载与解压；新入库对象经流式 SHA-256（C++ `sha256.hpp` / GDScript `HashingContext`）写入 `tmp/` 并原子 `rename` 入 `files/`，收尾阶段设置只读权限。
> 2. **按项目分片写与二进制零拷贝加速**：常规安装仅原子覆写 `<store>/projects/<proj_hash>.json`（`.tmp` → `rename`），无需反序列化或重写全局大索引；高频读取的只读对象元数据同步维护二进制镜像——纯 GDScript 侧使用 `index.bin`（`store_var(..., false)`，**强制 `allow_objects = false`**），C++ 核心侧使用不可变 `index.mmap`（仅允许写临时文件后原子 `rename` 替换，**绝不原地截断已映射 inode 防 `SIGBUS`**），加载 `< 0.1 ms`，版本或校验失配时自动从权威 JSON 重建。
> 3. **跨进程锁、崩溃残留清理与后台延迟清理**：`store prune` 与全局索引重建须先获取 `<store>/.lock` 排他锁（支持陈旧锁超时/死亡 PID 回收），并同步清理 `<store>/tmp/` 下超过 10 分钟活跃保护窗口的崩溃残留临时文件；Staging 原子切换完成后，编辑器内对 `.godot_pm/backup/` 的递归清理可交由后台线程异步执行（严格遵守 `is_link()` 守卫），CLI 退出前必须回收清理线程。

### 2.2 双重 SHA-256 完整性校验

`gdpm` 在下载与存储两阶段分别强制校验摘要，与 [清单与依赖解析](./manifests-and-resolution.md) 中的 `godot-lock.json`（`lockfile_version: 1`）严格联动：

1. **归档级 SHA-256 校验**：下载远程 ZIP 归档至临时目录后，立即比对锁文件或索引记录的归档 SHA-256，防止上游 Tag 被静默替换或传输损坏。
2. **文件级 SHA-256 校验**：解压入库及从 CAS 恢复至项目时，以 `godot-lock.json` 中记录的文件级 SHA-256 映射表为真值，确保共享存储实体未被本地误改或静默位翻转。

### 2.3 按卷自动分库规则（Per-Volume Auto-Resolution）

写时复制（Reflink）与文件硬链接（Hard Link）在操作系统内核层均存在**严格同卷约束**：二者均无法跨越不同磁盘分区、不同挂载点（Mount Point）；在 Linux **Btrfs** 文件系统中，即使处于同一磁盘分区，**跨不同子卷（Subvolume）同样不允许创建硬链接**（且跨挂载边界可能使 Reflink 失效）。

当项目 `godot.json` 中的 `"store_dir"` 留空（`""`，默认推荐）时，`gdpm` 按以下规则自动解析同卷存储路径：

| 操作系统 | 默认系统主存储路径 | 异盘 / 异挂载点自动分卷路径 | 无根目录写权限时的降级回退 |
| --- | --- | --- | --- |
| **Windows** | `~/AppData/Local/gdpm/store`（与用户目录同盘，通常为 `C:`） | `<Drive>:\.gdpm-store`（例如项目在 `D:\Games\Proj` 时使用 `D:\.gdpm-store`） | `<project_root>/.godot_pm/store`（目录内自动生成 `.gdignore`） |
| **macOS** | `~/Library/gdpm/store`（系统主 APFS 卷） | `/Volumes/<VolumeName>/.gdpm-store`（外接盘或独立 APFS 卷） | `<project_root>/.godot_pm/store` |
| **Linux** | `~/.local/share/gdpm/store`（遵循 XDG 数据目录规范） | `<mount_point>/.gdpm-store`（独立分区挂载点或同 Btrfs 子卷根下） | `<project_root>/.godot_pm/store` |

**解析与探测策略（`[已确认 / RFC-04]`）**：

1. **显式配置优先**：若 `godot.json` 中显式设置了非空 `store_dir`（或环境变量 `GDPM_STORE_DIR`），则固定使用该路径；若检测其与项目根目录跨卷，则记录告警并在 `import_method = "auto"` 下安全降级为 `copy`。
2. **同卷与能力自检**：定位候选存储路径后，`gdpm` 在 `<store>/tmp/` 与 `<project_root>/.godot_pm/tmp/` 之间执行一次性轻量化探测（依次尝试 Reflink 克隆与硬链接一个 0 字节探针文件并立即清理）：
   - 该探针可统一、准确地识别跨分区、跨挂载点、**Btrfs 跨子卷**、FAT/exFAT 以及文件系统只读/ACL 限制，无需脆弱地硬编码解析 `/proc/mounts` 或磁盘驱动器拓扑。
   - 若系统默认路径探测失败，则自动回退到同盘/同挂载点 `.gdpm-store`；若根挂载点无写权限（如 Linux `/` 或受控企业磁盘根），最终回退到项目本地 `<project_root>/.godot_pm/store` 并确保 `.godot_pm/.gdignore` 存在。

---

## 3. 混合链接与物化引擎（`import_method`）

`godot.json` 中的 `import_method` 字段控制受管依赖如何从 CAS 物化至 `res://addons/<pkg>/`，支持五个合法取值：`"auto"`（默认）、`"clone"`、`"hardlink"`、`"copy"`、`"virtual_link"`。

### 3.1 受管第三方包物化阶梯（`import_method = "auto"`）

安装受管第三方包时，`gdpm` 首先在 `res://addons/<pkg>/` 下建立**项目专属的真实子目录树**，使每个项目独立存放自己的 `.import` 与 `.uid` 伴生文件；随后对目录内的每个不可变包源文件，按以下三级降级阶梯从同卷 CAS 物化：

1. **第一优先级：`clone`（CoW Reflink，推荐首选）**
   - **C++ 原生核心路径（无运行时二进制 / GDExtension / `Godot_mono`）**：在 macOS APFS 上直接调用内核系统调用 `clonefile()`（支持单文件与 `<store>/trees/<tree_sha256>/` 目录树内核态零拷贝克隆，零子进程派生）；在 Linux Btrfs/XFS 上直接调用 `ioctl(dst_fd, FICLONE, src_fd)`。
   - **纯 GDScript 兜底路径**：macOS APFS 对大包（`>= 32` 文件）先在 `<store>/tmp/tree_<nonce>/` 装配完整后原子 `rename` 入 `<store>/trees/<tree_sha256>/`，物化时单次 `cp -c -R` 整树克隆（小包走单次 `/bin/sh` 响应文件批量 `cp -c`）；Linux Btrfs/XFS 优先整树 `cp --reflink=always -r` 或单次 `/bin/sh` 批处理。
   - **工程优势**：零额外磁盘块占用；具备内核级写时分裂（Copy-on-Write）隔离，即便项目内误改文件也**不会**污染全局 CAS 与其他项目；对 Godot 编辑器及导出器完全表现为普通实体文件。
2. **第二优先级：`hardlink`（文件硬链接）**
   - **C++ 原生核心路径**：Windows NTFS 直接调用 Win32 API `CreateHardLinkW()` + `SetFileAttributesW(FILE_ATTRIBUTE_READONLY)`，单进程微秒级完成全包物化（完全无视 8191 字符与 PowerShell 策略限制、原生 UTF-16 支持任意中文/长路径 `\\?\`、**无需管理员权限或开发者模式**）；POSIX 直接调用 `link()` + `chmod()` 系统调用。
   - **纯 GDScript 兜底路径**：Windows NTFS 严禁逐文件 `cmd /c mklink /H`——先去重预创建唯一父目录，通过单次 `powershell.exe -NoProfile -NonInteractive -EncodedCommand <base64>` 以 `[IO.File]::ReadAllLines($f, [Text.Encoding]::UTF8)` 批量执行 `New-Item -ItemType HardLink`（受策略限制时回退分片 `cmd /c`，每片 `< 6000` 字符）；POSIX 经单次 `/bin/sh` 读取响应文件批量执行 `ln`。
   - **工程优势与限制**：
     - 对 Godot 编辑器与 PCK 导出器完全透明，表现为普通实体文件，彻底规避 **#109075** 导出软链丢失问题。
     - **文件系统限制**：仅支持 NTFS 与 POSIX 原生文件系统，**不支持 FAT / exFAT**。
     - **NTFS 1024 链接数上限**：NTFS 单个文件最多允许 1024 个硬链接（1 个 CAS 实体 + 1023 个项目链接）。若创建硬链接因达到上限失败，单文件立即降级为 `copy`，不中断整体安装。
3. **第三优先级：`copy`（物理拷贝与 WASM 沙箱兜底）**
   - 当显式配置跨卷 `store_dir`、处于 FAT/exFAT 移动介质、触发 NTFS 1024 硬链接上限、显式设置 `"import_method": "copy"`，或运行于 **WASM（Web 编辑器 OPFS / WASI 虚拟目录，无宿主硬链接/符号链接能力）** 环境时，安全降级为字节拷贝。

### 3.2 本地开发联调模式（`link: true`）与虚拟层切换（`virtual_link`）

除标准文件级物化外，`gdpm` 支持两种需要目录级指向的场景：

- **本地开发联调（`source: "local", link: true`）**：开发者跨多个 Godot 工程同步修改自研插件源码，需要 `res://addons/<pkg>` 实时映射到本地源码目录（如 `../my_local_kit`）。
- **虚拟层秒级切换（`import_method = "virtual_link"`）**：先在项目 `.godot_pm/store/<pkg>@<ver>/` 中以文件级 Reflink/Hardlink 物化隔离副本，再将 `res://addons/<pkg>` 通过目录指针指向该版本目录，实现多版本秒级原子切换。

上述两种场景采用参考 `hi-godot/godot-ai` 与 pnpm Windows 方案的跨平台目录链接原语：

- **macOS / Linux**：调用 Godot 原生 `DirAccess.create_link(abs_source, abs_target)`（或等效 `ln -s`）创建绝对路径目录符号链接。
- **Windows**：优先调用 `cmd /c mklink /J "<link_path>" "<target_path>"` 创建 **NTFS 目录联接（Directory Junction）**。目录联接支持跨本地磁盘卷，且**无需管理员权限或 Windows 开发者模式**，同时 `DirAccess.is_link()` 可原生识别其重解析点属性。
- **Windows SMB / 网络路径回退**：由于 NTFS 目录联接不支持网络共享路径（UNC / SMB），当目标位于网络映射路径时，才尝试调用 `DirAccess.create_link()`（若权限不足则提示开启开发者模式或管理员提权），无法建立时安全降级为目录同步拷贝。

### 3.3 跨平台链接原语能力与约束矩阵

| 链接机制 | 作用对象 | 跨磁盘卷支持 | Windows 权限要求 | Godot `DirAccess` 识别与创建 | 适用场景 |
| --- | --- | --- | --- | --- | --- |
| **CoW Reflink**（`cp -c` / `cp --reflink=always`） | 单文件 | 否（同分区/卷内；Btrfs 需同挂载/兼容子卷） | 无特殊权限（不适用 NTFS） | 表现为普通文件，读写完全隔离 | macOS APFS / Linux Btrfs、XFS 受管包零开销物化 |
| **文件硬链接**（`mklink /H` / `fsutil` / `ln`） | 仅文件 | 否（同 NTFS / POSIX 卷；Btrfs 禁止跨子卷；不支持 FAT/exFAT） | **无需**管理员或开发者模式 | 表现为普通文件，导出完全兼容（规避 #109075） | Windows NTFS（单文件上限 1024 链接）/ Linux ext4 受管包去重 |
| **目录联接**（`cmd /c mklink /J`） | 仅目录 | 支持本地跨盘（**不支持 SMB 网络路径**） | **无需**管理员或开发者模式 | `is_link()` 返回 `true`；创建需调 `mklink /J`，卸载需调 `cmd /c rmdir` | Windows 本地开发 `link: true` 与 `virtual_link` 映射 |
| **符号链接**（`DirAccess.create_link` / `ln -s`） | 文件或目录 | 支持跨卷与网络路径 | **需要**管理员提权或开启开发者模式 | `create_link()`、`is_link()`、`read_link()` 全支持 | macOS / Linux 目录软链及 Windows 网络路径映射 |

### 3.4 存储定位与物化降级流程图

```mermaid
flowchart TD
    Start["开始安装依赖包 pkg@ver"] --> CheckSource{"依赖类型与 import_method"}

    CheckSource -->|"source: local 且 link: true"| LocalLink{"运行平台判断"}
    LocalLink -->|"macOS / Linux"| PosixSym["DirAccess.create_link 建立目录软链"]
    LocalLink -->|"Windows 本地路径"| WinJunc["cmd /c mklink /J 建立 NTFS 目录联接"]
    LocalLink -->|"Windows SMB 网络路径"| WinSmb{"尝试 create_link 成功?"}
    WinSmb -->|"是"| DoneLink["完成本地联调挂载"]
    WinSmb -->|"否（无提权/开发者模式）"| SyncCopy["降级为目录同步拷贝并告警"]
    PosixSym --> DoneLink
    WinJunc --> DoneLink
    SyncCopy --> DoneLink

    CheckSource -->|"受管包 auto / clone / hardlink / copy / virtual_link"| ResolveStore{"store_dir 是否显式指定?"}
    ResolveStore -->|"是"| UseExplicit["使用显式 store_dir"]
    ResolveStore -->|"否（自动按卷分库）"| ProbeDefault{"系统默认 Store 与项目同卷且支持链接?"}
    ProbeDefault -->|"是"| UseSystem["使用系统默认 CAS（AppData / Library / .local/share）"]
    ProbeDefault -->|"否（异盘或 Btrfs 跨子卷）"| ProbeVol{"同盘/同挂载点 .gdpm-store 可写?"}
    ProbeVol -->|"是"| UseVol["使用 {Drive}/.gdpm-store 或 {mount}/.gdpm-store"]
    ProbeVol -->|"否"| UseLocalFallback["回退至项目 .godot_pm/store（写入 .gdignore）"]

    UseExplicit --> Ingest["下载 ZIP → 校验 SHA-256 → 按文件 SHA-256 写入 CAS"]
    UseSystem --> Ingest
    UseVol --> Ingest
    UseLocalFallback --> Ingest

    Ingest --> TargetDir{"是否 virtual_link 模式?"}
    TargetDir -->|"否（标准模式）"| RealDir["在 staging 预物化项目独立真实目录后原子切换至 res://addons/{pkg}/"]
    TargetDir -->|"是"| VirtualDir["在 .godot_pm/store/{pkg}@{ver}/ 创建目录，再以目录联接/软链映射至 res://addons/{pkg}"]

    RealDir --> FileLadder["批量物化（import_method 阶梯）"]
    VirtualDir --> FileLadder

    FileLadder --> TryClone{"支持 CoW Reflink?（APFS / Btrfs / XFS）"}
    TryClone -->|"是"| DoClone["批量执行 clone（cp -c / cp --reflink=always）"]
    TryClone -->|"否"| TryHard{"同卷且支持硬链接?（NTFS ≤ 1024 / POSIX）"}
    TryHard -->|"是"| DoHard["批量执行 hardlink（mklink /H / ln）并设只读保护"]
    TryHard -->|"否（跨卷 / FAT / 超上限）"| DoCopy["降级执行 copy 物理拷贝"]

    DoClone --> Verify["持锁登记项目引用并校验 SHA-256 完成"]
    DoHard --> Verify
    DoCopy --> Verify
```

---

## 4. 四大强制链接安全守卫与工程防坑规范

引入文件硬链接、目录符号链接与 NTFS 目录联接后，必须在整个安装、升级、卸载、版本控制与导出生命周期中强制执行以下四道安全防线：

### 4.1 守卫一：严防递归删除“幻影删库”（Mandatory `DirAccess.is_link()` Guard）

社区项目 `hi-godot/godot-ai`（**Issue #185**）曾多次暴露严重的 Windows 目录联接数据丢失事故：当卸载或覆盖 `res://addons/<pkg>` 的清理逻辑采用常规递归遍历删除（如调用 `DirAccess.get_directories_at()` 深入子目录逐个删文件）时，会顺着 Windows Junction 或 Unix Symlink **穿透至目标物理目录，将全局存储或本地插件源码库彻底清空**。

因此，`gdpm` 任何删除、覆盖、回滚或 `eject` 流程在触碰目标路径前，**必须强制执行以下安全卸载协议**：

```mermaid
flowchart LR
    Target["待清理路径 abs_path"] --> Exists{"路径存在?"}
    Exists -->|"否"| EndNoop["跳过"]
    Exists -->|"是"| IsLink{"DirAccess.is_link(abs_path)"}
    IsLink -->|"true（符号链接或 Windows 目录联接）"| CheckOS{"操作系统与链接类型"}
    CheckOS -->|"Windows 目录联接（Junction）"| WinRmdir["执行 cmd /c rmdir abs_path（调用 RemoveDirectoryW 仅卸载重解析点）"]
    CheckOS -->|"POSIX 或文件/目录软链"| PosixRm["调用 DirAccess.remove_absolute(abs_path) 仅移除链接本身"]
    IsLink -->|"false（真实物理目录）"| SafeRecurse["逐层遍历子项；每个子目录删除前再次检查 DirAccess.is_link()"]
    WinRmdir --> Done["安全移除完成（目标源零触碰）"]
    PosixRm --> Done
    SafeRecurse --> Done
```

- **强制约束**：`DirAccess.is_link(path)` 在 macOS、Linux 与 Windows（含 NTFS Junction 重解析点）上均能准确返回 `true`。只要返回 `true`，**严禁枚举其内部子项**。
- **递归内部二次守卫**：即使顶层目录 `res://addons/<pkg>/` 是真实目录，递归清理其内部子目录时也必须对每一层子目录重复调用 `DirAccess.is_link()`，防止插件内部存在嵌套链接被穿透删除。

### 4.2 守卫二：CAS 信任域隔离、硬链接只读保护与 `gdpm eject`

在硬链接模式下，修改项目内某个文件会直接改写共享 inode 的物理内容，导致同一卷上所有引用该文件的 Godot 项目同时被篡改；此外，如果全局 `store_dir` 对不可信系统用户可写，攻击者篡改缓存实体或哈希索引即可污染所有工程。

- **CAS 信任域权限**：初始化 `<store>/` 时，强制将目录权限限定为仅当前操作系统用户可读写（POSIX `0700`，Windows 仅当前用户与 SYSTEM 的 ACL）；不可变文件实体在写入 `files/` 时设为只读（POSIX `0444` 或 `0400`，Windows `attrib +R`）。
- **硬链接只读落盘与 Windows 卸载特殊处理**：在 POSIX 上由于权限归属 inode，将 CAS 实体置为只读即可自动让所有硬链接只读，且 POSIX 删除文件仅依赖父目录写权限，无需改动只读位；在 Windows NTFS 上硬链接共享文件属性，同样继承 `+R`，但 **`DirAccess.remove_absolute()` 无法直接删除只读文件**。因此 Windows 卸载/覆盖只读硬链接时，必须先清除只读位 → 删除项目侧硬链接 → **立即对 CAS 侧对应实体补回 `+R`**，防止共享同一 NTFS inode 的其他项目意外失去只读保护。
- **合法本地魔改入口 `gdpm eject <pkg>`**：
  - 当开发者确需对某个第三方受管包进行本地源码调试或打临时补丁时，执行：

    ```bash
    godot --headless --script res://addons/gdpm/cli.gd -- eject <pkg>
    ```

  - **执行流程（`[已确认 / RFC-04]`）**：
    1. 将 `res://addons/<pkg>/` 完整物理复制至临时目录并移除只读属性（若包本身为 `virtual_link` 或目录联接，先读取实体内容再复制）。
    2. 遵循 4.1 节的 `DirAccess.is_link()` 守卫安全移除原链接/硬链接目录。
    3. 将独立可写副本原子移回 `res://addons/<pkg>/`，并在 `.godot_pm/ejected.json` 中记录已弹出状态（防止后续普通 `install` 无提示覆盖开发者修改，除非显式 `--force` 或 `uneject`）。

### 4.3 守卫三：`.gitignore` 防护与 Windows 符号链接文本化规避

如 `hi-godot/godot-ai` 的工程实践所证实：如果将符号链接直接提交进 Git 仓库，未开启 Windows 开发者模式的成员在 `git checkout` 时，Git 会把符号链接检出为**仅包含目标路径字符串的纯文本文件**。这不仅会立即引发 Godot GDScript 语法解析报错，而且自动修复脚本修改工作区后还会与暂存区冲突，频繁阻塞 `git rebase`。

- **强制版本控制边界**：
  - 所有由 `gdpm` 托管的第三方 `res://addons/<pkg>/`（无论底层是 Reflink、硬链接、目录联接还是符号链接）以及 `.godot_pm/` 缓存目录，**一律写入项目 `.gitignore`**，由各开发机与 CI 执行 `gdpm install` / `ci-install` 按当前平台自适应重建。
  - 项目内自研且尚未抽离为独立包的插件可通过 `!addons/my_internal_plugin/` 在 `.gitignore` 中显式放行。
  - 完整 `.gitignore` 与 `.gitattributes`（Git LFS）模板见 [CLI 与 CI/CD 规范](./cli-and-ci.md)。

### 4.4 守卫四：导出前解引用与大小写审计（`gdpm export-prepare`）

当项目启用了 `import_method = "virtual_link"` 或 `source: "local", link: true` 本地目录联接时，在正式执行跨平台导出构建（尤其是 macOS `.app` 导出）之前，必须运行：

```bash
godot --headless --script res://addons/gdpm/cli.gd -- export-prepare
```

该命令（亦可接入编辑器导出前钩子）执行两项核心保障：

1. **动态库软链/联接解引用与缺失库阻断（规避 Godot Issue #109075）**：扫描 `res://addons/` 下所有 `DirAccess.is_link() == true` 的目录及其内部文件，重点检测是否包含 `.gdextension`、`.framework`、`.dylib`、`.so`、`.dll` 等原生二进制与框架路径；若命中，则在导出准备阶段将其解引用物化为真实目录 + Reflink/物理文件。同时解析 `.gdextension` 的 `[libraries]` 段，按 `--platform <target>` 核验目标平台动态库是否真实存在，缺失时提前中止导出。
2. **大小写一致性审计（规避 Godot Issue #119526）**：核对每个链接名称、目标真实路径以及 `res://addons/<pkg>` 内部引用路径是否存在仅大小写不同的冲突（Case mismatch），若发现则在导出前报错或告警，避免在 macOS/Windows 大小写不敏感文件系统上隐藏并在 Linux 导出/运行时暴露故障。

> **`export-prepare` 的状态恢复策略（`[已确认 / RFC-04]`）**：在 CI 一次性工作区中可直接就地解引用后导出；在本地研发机上，默认提供 `--restore`（或在导出钩子结束后自动恢复为原始联接/软链），并将原始链接清单暂存至 `.godot_pm/export_backup.json`，避免污染开发者本地的 `link: true` 联调环境。

---

## 5. 存储运维与垃圾回收设计（`store status` / `verify` / `prune`）

> [!IMPORTANT]
> 本节针对 `gdpm store status / verify / prune` 提供完整的 **`[已确认 / RFC-04]`** 存储维护与垃圾回收规范。

### 5.1 核心技术陷阱：为什么不能用 `st_nlink == 1` 做通用 GC

在仅依赖传统文件硬链接（Hard Link）的存储系统中，常见的朴素 GC 思路是遍历 CAS 目录并删除操作系统硬链接计数 `st_nlink == 1`（Windows `nNumberOfLinks == 1`）的孤立文件——因为每个引用该文件的项目都会使 `st_nlink` 加 1，项目删除后 `st_nlink` 归 1。

然而，**在 `gdpm` 首选的 CoW Reflink（macOS APFS `clonefile` / `cp -c`、Linux Btrfs/XFS `FICLONE` / `cp --reflink=always`）模式下，该假设完全失效**：

- **Reflink 创建的是独立 inode**，仅在文件系统底层共享数据块（Extents），**完全不会递增源 CAS 文件的 `st_nlink`**。
- 无论机器上有 0 个还是 50 个活跃 Godot 项目通过 Reflink 克隆了某个 CAS 实体，该 CAS 文件的 `st_nlink` **永远等于 `1`**。
- 如果在 APFS 或 Btrfs 上套用 `st_nlink == 1` 判定直接删文件，`gdpm store prune` 会把所有活跃项目正在使用的缓存实体全部清空（尽管已有项目因 CoW 不会立刻丢数据，但后续所有安装、重装与 `gdx` 缓存复用都将彻底失效并重新全量下载）。

### 5.2 `[已确认 / RFC-04]` 项目引用登记表 + 可达性标记清除 + TTL 宽限期 GC 算法

为同时正确支持 **Reflink**、**Hardlink** 与 **`gdx` 临时缓存复用**，每个卷的 CAS 根目录将“全局只读对象表”与“按项目分片的引用登记表”物理分离（与 [JSON Schema 规范](./json-schema.md) 的 `cas-project-refs.schema.json` 严格对齐）：

- **全局对象索引 `<store>/index.json`**（辅以 `index.bin` / `index.mmap` 二进制加速镜像）：

<!-- gdpm:schema=none -->

```json
{
  "schema_version": 1,
  "store_id": "vol-apfs-disk3s1",
  "objects": {
    "<sha256_hex>": {
      "size": 1048576,
      "ingested_at": "2026-10-01T08:00:00Z",
      "last_used_at": "2026-10-15T12:30:00Z"
    }
  }
}
```

- **单项目分片引用登记表 `<store>/projects/<proj_root_sha256>.json`**（常规安装仅原子覆写此小文件）：

<!-- gdpm:schema=cas-project-refs -->

```json
{
  "schema_version": 1,
  "project_root": "/Users/dev/games/my-godot-game",
  "lockfile": "/Users/dev/games/my-godot-game/godot-lock.json",
  "lockfile_sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "last_seen_at": "2026-10-15T12:30:00Z",
  "referenced_hashes": [
    "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
    "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"
  ],
  "referenced_trees": [
    "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd"
  ]
}
```

**引用登记与 `trees/` 同步回收**：每次执行 `gdpm install`、`gdpm ci-install`、`gdpm add` 或 `gdx`（复用同卷 CAS 时），内核仅需原子写入当前项目独立的 `<store>/projects/<proj_hash>.json`（含 `referenced_hashes` 与 `referenced_trees`），无需重写全局大索引；`gdpm store prune` 持 `<store>/.lock` 聚合全部 `projects/*.json`，在清理孤立 `files/` 对象的同时，将不在任何活跃 `referenced_trees` 中且超过宽限期/活跃写入保护窗口的 `trees/<tree_sha256>/` 一并回收，杜绝派生目录树无限增长。

**`gdpm store prune` 垃圾回收算法（Mark-and-Sweep + 二重安全锁）**：

```mermaid
flowchart TD
    Start["执行 gdpm store prune（默认 TTL = 14 天）"] --> ScanProj["遍历 index 中所有已登记项目与 gdx 缓存清单"]
    ScanProj --> CheckExist{"项目根目录与 godot-lock.json 仍存在?"}
    CheckExist -->|"否（项目已删除或移走）"| DropProj["从 projects 登记表移除失效记录"]
    CheckExist -->|"是"| HashChanged{"lockfile_sha256 是否变化?"}
    HashChanged -->|"是"| Reparse["重新解析 godot-lock.json 更新 referenced_hashes"]
    HashChanged -->|"否"| KeepRefs["复用已登记的 referenced_hashes"]
    Reparse --> UnionLive["合并入活跃集合 live_set"]
    KeepRefs --> UnionLive
    DropProj --> NextObj["扫描 files/ 下全部 CAS 实体"]
    UnionLive --> NextObj

    NextObj --> InLive{"哈希是否在 live_set 中?"}
    InLive -->|"是"| Retain["保留对象"]
    InLive -->|"否"| CheckNlink{"OS 硬链接数 link_count 大于 1?"}
    CheckNlink -->|"是（存在未登记项目的活跃硬链接）"| RetainWarn["保留对象并提示存在未登记硬链接"]
    CheckNlink -->|"否（Reflink 孤立或硬链接数为 1）"| CheckTTL{"超过 10 分钟保护窗口且超 TTL 或 --force?"}
    CheckTTL -->|"否（宽限期内，防切分支误清）"| RetainGrace["宽限期保留"]
    CheckTTL -->|"是"| Sweep["删除 CAS 实体及 objects 索引项并统计释放空间"]
```

- **二重安全锁**：即使某个项目从未在 `index.json` 登记（例如用户手工拷贝了项目目录），只要文件系统返回 `link_count > 1`，GC 绝不会删除该硬链接实体。
- **活跃写入保护窗口（10 分钟硬底线）**：`store prune` 须先获取 `<store>/.lock`；即便传入 `--force` 或 `--max-age 0`，凡文件系统 `mtime` 距当前不足 **10 分钟** 的新建对象均强制跳过，彻底避免与并发 `install` 写入尚未登记的对象发生竞态误删。
- **TTL 宽限期（默认 14 天）**：保护开发者在 Git 分支间来回切换、或外接磁盘暂时卸载时不会立刻丢失刚切走的依赖缓存；CI 或磁盘告急时可通过 `--max-age 0` / `--force` 立即回收超过活跃保护窗口的对象，并支持 `--dry-run` 预览清理清单。

### 5.3 `store status` 与 `store verify` 运维契约

| 命令 | 职责 | 核心输出 / 行为（`[已确认 / RFC-04]`） |
| --- | --- | --- |
| `gdpm store status` | 查看当前卷与全局存储健康概览 | 输出各卷 CAS 路径、文件系统类型与生效模式（`clone`/`hardlink`/`copy`）、对象总数、逻辑总大小 vs 实际磁盘占用（去重率）、已登记活跃项目数、可回收孤立对象估算大小。支持 `--json` 输出。 |
| `gdpm store verify` | 完整性与安全权限巡检 | 全量模式逐文件重算 SHA-256 并核对目录权限；支持 `--fast`（仅校验存在性与 `size`）、`--quarantine` 隔离损坏对象及 `--repair` 重新拉取修复。 |
| `gdpm store prune` | 按可达性与 TTL 清理孤立缓存 | 持锁执行 5.2 节标记清除算法，默认保留 14 天宽限期及 10 分钟活跃写入保护窗口；支持 `--dry-run`、`--max-age <days>`、`--force` 与 `--all-volumes`。 |

---

## 6. 关联文档与已确认工程决策

- **安装流水线与编辑器热重载时序**：见 [总体架构](./architecture.md)（包含 `DirAccess.create_temp("gdpm_", true)`、`EditorFileSystem.scan()` 与 `is_scanning()` 守卫）。
- **`godot.json` 与 `godot-lock.json` 完整 Schema**：见 [清单与依赖解析](./manifests-and-resolution.md)。
- **`gdx` 如何复用同卷 CAS 与全局缓存**：见 [临时工具执行器 `gdx`](./gdx-runner.md)。
- **完整 CLI 参数与 `.gitignore` / `.gitattributes` 模板**：见 [CLI 与 CI/CD 规范](./cli-and-ci.md)。

### 本模块已确认设计项（Approved Summary）

| 编号 | 议题 | 最终确认方案 |
| --- | --- | --- |
| **ST-1** | CAS 哈希分片、并发锁与原子写入 | 统一原生 **SHA-256**，`files/<sha256[0:2]>/<sha256[2:]>` 256 桶分片 + `tmp/` 校验后原子 `rename` + `<store>/.lock` 跨进程锁 |
| **ST-2** | 跨卷 / Btrfs 子卷探测与批量物化 | 零字节探针文件实测 Reflink/Hardlink 能力；单次批处理脚本批量创建链接；Windows 卸载只读硬链接后补回 CAS `+R` |
| **ST-3** | Reflink 场景 GC 策略（RFC-04） | 项目引用登记表 `index.json`（原子替换）+ 可达性标记清除 + `link_count > 1` 安全锁 + 14 天 TTL + 10 分钟活跃写入保护窗口 |
| **ST-4** | `eject` 与 `export-prepare` 状态跟踪 | 使用 `.godot_pm/ejected.json` 与 `.godot_pm/export_backup.json` 记录本地弹出与导出解引用前状态，支持 `--restore` |
