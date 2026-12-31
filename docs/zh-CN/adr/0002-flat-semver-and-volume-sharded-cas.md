# ADR-0002：单版本扁平化 SemVer 与按卷分库 SHA-256 CAS

<!-- gdpm:i18n canonical=docs/adr/0002-flat-semver-and-volume-sharded-cas.md sha256=1b895b9ec336f0bd -->

> 返回 [文档中心](../README.md) · [项目总览](../../../README.zh-CN.md) · [English](../../adr/0002-flat-semver-and-volume-sharded-cas.md)

- **状态**：Accepted
- **日期**：2026-12-22
- **范围**：`core_cpp`, `addons/gdpm`, `schemas`

## 背景

与 Node.js 通过嵌套 `node_modules/` 允许同一包的多个版本并存不同，Godot 4.7.2 将全局 `class_name` 条目（`.godot/global_script_class_cache.cfg`）与 `Autoload` 单例注册在同一个项目级命名空间中。此外，将整个插件目录软链接到共享缓存会污染跨项目的 `.import` 与 `.uid` 伴生文件。

## 决策

1. **强制单版本扁平化 SemVer 解析**：将依赖安装至 `res://addons/<pkg>/`；除非在根 `godot.json` 的 `overrides` 中显式裁决，否则冲突时以完整冲突链路确定性终止（`ERR_SEMVER_CONFLICT` / `ERR_SOURCE_CONFLICT`，退出码 `3`）。
2. **使用按卷分库、文件级 SHA-256 内容寻址存储（CAS）**：配备按项目分片的引用索引（`<store>/projects/<hash>.json`）、跨进程锁（`<store>/.lock`）以及三级降级物化流水线：**CoW Reflink（`clonefile` / `FICLONE`）→ 硬链接（`CreateHardLinkW` / POSIX `link`）→ 拷贝**，保证 `.import` 与 `.uid` 文件按项目隔离。
3. **强制执行 `is_link()` 守卫**：在每次递归删除前检查重解析点（`godot-ai` #185），并禁止任意 `postinstall` 脚本（仅在确认后允许显式声明的 `executable_paths`）。

## 影响

- **正面影响**：消除 Godot 命名空间冲突，同卷多项目实现接近零磁盘冗余，支持 O(1) 热安装（`BM-01 <= 50 ms`）与高速 CAS 目录树克隆（`BM-02 <= 80 ms`），并防止误删本地联调源码树。
- **负面影响与权衡**：不兼容的传递依赖版本菱形冲突需要通过根 `overrides` 显式解决，而非自动嵌套；跨卷安装在无法使用 Reflink 或硬链接时回退为安全文件拷贝。

## 验证

- `T20` 在 Release 与 ASan/UBSan 构建中均强制校验 `BM-01 <= 50 ms` 与 `BM-02 <= 80 ms`。
- 安全测试验证 `is_link()` 删除安全性、硬链接只读保护以及 CAS 垃圾回收并发安全性。
- 详细规范：[清单规范与依赖解析](../manifests-and-resolution.md) 与 [存储引擎与混合链接](../storage-and-linking.md)。
