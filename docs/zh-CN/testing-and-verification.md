# 测试策略、跨平台验证与性能基准矩阵（Testing & Verification）

<!-- gdpm:i18n canonical=docs/testing-and-verification.md sha256=295e5223a37d71dd -->

> 本文档属于 **`gdpm` & `gdx`（Godot 4.7.2 包管理方案）** 架构设计文档集。返回总览：[README.md](../../README.zh-CN.md) · [文档中心](./README.md)。 · [English](../testing-and-verification.md)
> 相关文档：[总体架构](./architecture.md) · [清单与依赖解析](./manifests-and-resolution.md) · [CAS 存储与链接引擎](./storage-and-linking.md) · [多注册表适配器](./registries.md) · [临时工具运行器 `gdx`](./gdx-runner.md) · [CLI 与 CI/CD 规范](./cli-and-ci.md) · [安全边界与实施路线](./security-and-roadmap.md) · [高性能架构](./performance.md) · [核心模块接口契约](./module-contracts.md)

本文定义 `gdpm` 与 `gdx` 的**分层测试体系、安全边界与故障注入用例集、跨平台操作系统矩阵、以及性能回归基准**（已通过 `scripts/verify_local.py` 与 `tests/` 中的 `T1–T93` 持续验证）。测试体系覆盖 C++20 原生单测/基准、十一端一致性套件，以及 Godot 4.7.2 无头模式（`godot --headless --script ...`）端到端测试，均可在离线本地或标准 CI 中全自动执行。

---

## 1. 四层测试金字塔与运行方式

| 测试层级 | 覆盖范围 | 外部网络依赖 | 执行时机 | 目标耗时 |
| --- | --- | :---: | --- | --- |
| **L1：纯逻辑单元测试** | `manifest`、`lockfile`、`resolver`（SemVer/MRV/冲突记忆化）、路径规范化校验、`GdpmResult` 与 CLI 参数解析 | 零网络 | 每次本地保存与 PR | `< 2 s` |
| **L2：本地文件系统与 Mock HTTP 集成测试** | `cas_store`（并行入库/跨进程锁/分片索引/GC）、`linker`（Reflink/Hardlink/Junction/`is_link()` 守卫）、`installer`（Staging+Swap 故障回滚）、`registry`（本地 Mock HTTP 模拟 304/429/500/跨域名 302 重定向） | 仅 `127.0.0.1` 本地 Mock | 每次 PR（三平台矩阵） | `< 20 s` |
| **L3：Godot 4.7.2 端到端与编辑器集成测试** | 真实无头两步法 CI（`ci-install` + `--import`）、含 `class_name` 插件热重载（#83）、`gdx` 三种隔离模式与 `--` 透传（#114461）、`export-prepare` 解引用（#109075/#119526） | 可选离线 Fixture 或受控测试仓库 | 合并 `main` 与发版前 | `< 90 s` |
| **L4：百倍性能基准回归（Benchmarks）** | 热安装短路、CAS 零下载全量物化、多核并行解压入库、`store verify`、`gdx` 薄壳单进程直达 | 零网络（本地 Fixture 归档） | 每周定时与性能 PR 门禁 | `< 60 s` |

---

## 2. 必测安全校验与故障注入用例集（Verification & Chaos Matrix）

以下用例在对应阶段为**阻断发版的强制门禁（Must-Pass）**，任何一条失败即禁止合入：

| 用例编号 | 验证场景 | 测试构造方式 | 预期行为与硬性断言 | 所属阶段 |
| --- | --- | --- | --- | :---: |
| **SEC-01** | 归档路径越界拦截 | 测试归档包含父级相对路径段、绝对路径前缀或带盘符路径 | 解压前立即拦截，返回 `ERR_ZIP_SECURITY_VIOLATION`（退出码 `5`），目标目录外零文件写入 | Phase 1 |
| **SEC-02** | 解压体积与条目上限防护 | 构造超过单文件/总解压体积上限或超限条目数的测试归档 | 触发体积与条目上限拦截（退出码 `5`），进程内存峰值受控不 OOM | Phase 1 |
| **SEC-03** | 归档内大小写冲突与保留名 | 归档同时含仅大小写不同的同名文件，或含 Windows 保留设备名 | 三平台统一在落盘前拒绝（退出码 `5`），绝不在大小写不敏感磁盘上静默覆写 | Phase 1 |
| **SEC-04** | 归档 SHA-256 失配 vs Tag 重压缩漂移 | (a) 修改 Release Asset 1 字节；(b) 保持内容不变仅重压缩 Tag Archive 且 `commit_sha` 一致 | (a) 返回 `ERR_HASH_MISMATCH`（退出码 `5`）；(b) 验证全量 `files.*.sha256` 100% 一致后输出 `WARN` 并放行 | Phase 1 |
| **SEC-05** | 跨域名 302 重定向鉴权头剥离 | 本地 Mock HTTP 模拟返回 `302` 跳转至另一本地端口（不同 Host） | 断言二次请求**不含 `Authorization` 与 `Cookie` 头** | Phase 1 |
| **SEC-06** | 重解析点删除守卫（`godot-ai` #185） | 在本地源码目录放置哨兵文件，通过 Windows `mklink /J` 或 POSIX symlink 挂载至 `res://addons/local_pkg` 后执行 `remove` / 升级 | 仅移除链接节点本身，源目录内哨兵文件 **100% 完好无损** | Phase 2 |
| **SEC-07** | 嵌套链接穿透防护 | 真实目录 `res://addons/pkg/sub/` 内放置指向外部哨兵目录的链接，执行卸载 | 递归清理在进入 `sub/` 前命中二次 `DirAccess.is_link()` 守卫，外部哨兵目录零触碰 | Phase 2 |
| **SEC-08** | 硬链接只读保护与 Windows 卸载补回 | 尝试写硬链接文件；在 Windows 上卸载项目 A 的硬链接后检查项目 B 与 CAS 实体属性 | 写入被拒；Windows 卸载项目 A 后，CAS 实体与项目 B 硬链接仍保持 `+R` 只读属性 | Phase 2 |
| **SEC-09** | `store_var` 二进制缓存安全与版本失配 | (a) 向 `.bin` 缓存写入非纯数据载荷；(b) 修改头部的 `engine_version` 或 `source_sha256` | `get_var(false)` 拒绝解析并安全回退从源 JSON 重建，无异常崩溃 | Phase 2 |
| **SEC-10** | Staging + Swap 中途失败事务回滚 | 在物化第 50% 文件时注入只读/权限失败 | 自动将 `.godot_pm/backup/<pkg>` 迁回 `res://addons/<pkg>`，旧版 100% 完整且 `godot-lock.json` 未被改写 | Phase 1 |
| **SEC-11** | 多进程并发读写 CAS 与 `prune --force` 竞态 | 并发启动 4 个无头进程同时 `ci-install` 同一同卷 CAS，第 5 个进程并发执行 `store prune --force --max-age 0` | `<store>/.lock` 与 10 分钟活跃保护窗口生效，零 JSON 损坏、零新入库对象被误删，5 个进程均以退出码 `0` 结束 | Phase 2 |
| **SEC-12** | 编辑器内禁止热升级 `gdpm` 自身 | 模拟 `Engine.is_editor_hint() == true` 环境下请求升级/卸载 `gdpm` | 返回 `ERR_SELF_UPDATE_IN_EDITOR`（退出码 `6`），不破坏正在运行的内核 | Phase 1 |
| **SEC-13** | 远程 `gdx` 非 TTY 确认拦截与 `requires_editor` | 在无 TTY 管道环境运行未缓存远程 `gdx` 且不传 `--yes` | 立即以退出码 `5` 中止，不挂起等待 `stdin`；单进程直达 `fast_index.tsv` 严禁绕过 `requires_editor: true` | Phase 2 |
| **SEC-14** | JSON Schema 离线校验与 Range Split-View 防护 | (a) 构造含未知键 `autoEnable` 的 `godot.json` 并切换 `$schema`；(b) Mock 服务器对 `Range` 预读与全量下载返回不同 `godot.json` | (a) 返回 `ERR_MANIFEST_INVALID`（退出码 `2`）与 RFC 6901 Pointer，且切换 `$schema` 不改 `manifest_hash`；(b) 二次比对拦截 Split-View 并返回 `ERR_HASH_MISMATCH`（退出码 `5`） | Phase 1 |

---

## 3. 核心功能与依赖求解边界用例（Functional Matrix）

| 类别 | 必测场景 | 预期结果 |
| --- | --- | --- |
| **依赖求解器** | 菱形收敛（`^2.0.0` ∩ `^2.3.0` → `2.5.1`）；空交集冲突回溯；循环依赖 `A -> B -> A` 兼容收敛与不兼容报错；**跨源同名包冲突**（`github:foo/x` vs `github:bar/x`）；根 `overrides` 强制裁决（子包 `overrides` 必须被忽略） | 输出清晰冲突链路与退出码 `3`；`overrides` 生效且 `lockfile.overridden == true` |
| **清单与锁文件** | 确定性序列化（含 Godot 4.x `JSON.parse_string()` 整型强转防护，反复读写 `godot-lock.json` Git Diff 为 0 且整数绝不退化为 `1.0`）；`engine_flavor`/`install_root`/`exclude` 变更均触发 `manifest_hash` 更新；`dev_dependencies` 在 `ci-install --production` 中被跳过；Monorepo 嵌套 `local` 相对路径锚定与环检测，独立 CI 缺失返回退出码 `6`；断电/`SIGKILL` 残留 `.godot_pm/backup/` 启动自愈回滚 | 100% 字节级确定性输出，漂移时 `ci-install` 返回退出码 `7`，异常残留自动回滚零损坏 |
| **Godot 4.7.2 引擎兼容** | 无 `.godot/` 全新项目执行无头安装不写 `[editor_plugins]`（防 `is_cmdline_mode` 崩溃）；含新 `class_name` 插件经合并单次 `fs.scan()` + `await filesystem_changed` 后成功启用（防 #83）；`gdx` 透传 `--verbose`/`--path` 等引擎保留标志（防 #114461）；`export-prepare` 检出 macOS `.gdextension` 软链（#109075）与大小写冲突（#119526） | 全部已知 Issue 零复现 |
| **跨平台存储与链接** | **macOS APFS**：`trees/<tree_sha256>/` 原子装配 + `cp -c -R` 整树克隆 + `store prune` 同步回收 `trees/`；**Windows NTFS**：含中文/空格路径通过 PowerShell 5.1 `-EncodedCommand` UTF-8 批量硬链接，无管理员/开发者模式通过，触发 1024 上限单文件降级 `Copy`；**Linux ext4/Btrfs**：同卷与跨挂载点自动分库/降级 | 三平台矩阵全绿，跨项目 `.import`/`.uid` 零污染 |

---

## 4. 性能回归基准规范（Performance Benchmarks）

`T20` 强制门禁校验 `BM-01 <= 50 ms` 与 `BM-02 <= 80 ms`。其余场景为典型中型项目的设计预算目标：

| 基准项 | 测量范围 | 纯 GDScript 目标（P95） | C++20 原生核心目标 / 门禁（P95） | 退化告警线 |
| --- | --- | :---: | :---: | :---: |
| **BM-01 热安装短路** | 已物化项目再次执行 `gdpm install` | `<= 80 ms` | **`<= 50 ms`（`T20` 强制）** | `> 150 ms`（GDScript）/ `> 50 ms`（C++） |
| **BM-02 CAS 命中温装** | 清空 `res://addons/`，CAS 100% 命中物化 | APFS `<= 300 ms`；Linux `<= 400 ms`；Win `<= 600 ms` | **`<= 80 ms`（`T20` 强制）** | `> 1,200 ms` / `> 80 ms` |
| **BM-03 冷装解压入库** | 本地 ZIP 流式解压 + SHA-256 + CAS 入库 + 批量只读 | `<= 1,000 ms`（4 核+） | 视磁盘与 CPU 吞吐（未设为 CI 阻断阈值） | 人工回归对比 |
| **BM-04 索引与二进制缓存加载** | 含 50,000 CAS 对象与 1,000 包静态索引加载 | `.bin` 命中 `<= 25 ms` | **`.mmap` 零拷贝 `<= 2 ms`** | `> 100 ms` / `> 10 ms` |
| **BM-05 并行 `store verify`** | 校验 10,000 对象（~2 GB）CAS | `--fast <= 250 ms`；全量 `<= 2,500 ms` | **`--fast <= 60 ms`；全量 `<= 1,000 ms`** | `> 5,000 ms` / `> 2,000 ms` |
| **BM-06 `gdx` 热直达开销** | 对比薄壳命中 `fast_index.tsv` / `libgodot` vs 直接 `godot --headless --script` | 额外调度开销 `<= 20 ms` | **`libgodot` 进程内托管 `<= 50 ms` 总启动** | `> 50 ms` 调度开销 |

---

## 5. CI 跨平台与十一端一致性测试矩阵（Cross-Runtime Conformance）

仓库 CI（`.github/workflows/ci.yml`）与本地门禁（`scripts/verify_local.py`）覆盖以下操作系统与十一端一致性矩阵：

- **CI 实际 OS 矩阵**：当前 `.github/workflows/ci.yml` 运行 `ubuntu-latest` 与 `macos-latest`；Windows NTFS 路径（`CreateHardLinkW` / Junction / `*_console.exe`）已在源码中以 `#if defined(_WIN32)` 守卫，但尚未纳入自动 CI 矩阵实测。
- **引擎基线**：固定 `Godot 4.7.2-stable` 标准版与 `Godot_mono`（.NET）无头二进制，以及可选 `libgodot` 共享库。
- **十一端一致性套件（Cross-Runtime Conformance Suite）**：使用同一组测试夹具（含菱形冲突、跨源冲突、`engine_flavor: "mono"` 过滤、`exclude`、安全拦截 `SEC-01`–`SEC-14`），分别通过以下 11 种入口执行并断言 **三项硬性一致**：
  1. 无运行时 C++ 二进制 CLI（`gdpm`）
  2. Godot C++ GDExtension（`GdpmCore`）
  3. `libgodot` 嵌入式宿主（进程内预导入 & `gdx`）
  4. C# `Godot_mono`（`Gdpm.Bindings` + `.csproj` 协同）
  5. Rust crate（`bindings/rust/` 手工 C ABI 封装）
  6. Node.js（`bindings/nodejs/` ESM CLI 桥接）
  7. Python 包（`bindings/python/` `ctypes` 封装）
  8. Go module（`bindings/go/`，`cgo` 原生与 `!cgo` 存根双路径）
  9. WASM（WASI Preview 2 + 浏览器 Web Worker / OPFS）
  10. Docker / OCI 容器（`gdpm:slim` 与 `gdpm:godot-4.7.2`，断言非 root、只读根文件系统与 OverlayFS 跨层降级正确）
  11. 纯 GDScript 兜底内核（`godot --headless --script res://addons/gdpm/cli.gd`）
  - **硬性断言**：① 生成的 `godot-lock.json` **逐字节 100% 一致**；② `--json` 信封结构、`exit_code` 与 `error.code` 与 `docs/module-contracts.md` §1.2 完全一致；③ 全部 14 项安全拦截用例行为一致（WASM 与 Docker 额外断言零宿主文件系统越权与零凭据泄露）。
