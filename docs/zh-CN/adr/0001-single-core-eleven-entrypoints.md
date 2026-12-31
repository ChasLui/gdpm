# ADR-0001：单一 C++20 核心、7 函数 C ABI 与十一类入口

<!-- gdpm:i18n canonical=docs/adr/0001-single-core-eleven-entrypoints.md sha256=a50ca32529ad4deb -->

> 返回 [文档中心](../README.md) · [项目总览](../../../README.zh-CN.md) · [English](../../adr/0001-single-core-eleven-entrypoints.md)

- **状态**：Accepted
- **日期**：2026-12-22
- **范围**：`core_cpp`, `addons/gdpm`, `bindings`, `docker`

## 背景

Godot 4.7.2 团队运行在多种异构环境中：未预装 Godot 的无头 CI 运行器、标准 C++ 编辑器、`Godot_mono`（.NET）编辑器、DCC Python 流水线（Blender/Maya）、Node.js/Rust/Go 自动化工具、Web/WASI 沙箱、OCI 容器，以及需要纯 GDScript 的无二进制平台。如果在每个生态中分别重实现依赖解析、锁文件序列化、CAS 去重与安全守卫，会造成行为漂移与高昂维护债务。

## 决策

采用**单一零额外第三方依赖的 C++20 核心（`libgdpm_core`）**，配套**7 函数版本化 C ABI（`core_cpp/include/gdpm_c_api.h`）**，使用不透明句柄（`gdpm_ctx_t`）与 JSON 信封交换（`gdpm_exec_command`），并辅以协议等价的**纯 GDScript 兜底插件（`addons/gdpm/`）**：

- 原生 CLI（`gdpm`、`gdx`）、GDExtension、`libgodot` 宿主、C#（`Godot_mono`）、Rust（`bindings/rust/`）、Node.js（`bindings/nodejs/`）、Python（`bindings/python/`）、Go（`bindings/go/` 的 `cgo` 或 `!cgo` 存根）、WASM 与 OCI Docker 镜像全部委托给同一套核心逻辑或 CLI 契约。
- 纯 GDScript 为无预编译原生二进制的平台实现完全一致的清单、锁文件、Schema 与错误契约。

## 影响

- **正面影响**：十一类入口之间零业务逻辑重复，`godot-lock.json` 输出字节级一致，零额外运行时依赖，启用严格 `-Wall -Wextra -Werror` 编译，跨语言 ABI 稳定对齐。
- **负面影响与权衡**：核心命令契约的任何变更都必须保持 C ABI v1 兼容，并与纯 GDScript 兜底实现同步。

## 验证

- `scripts/verify_local.py` 强制校验 `core_cpp/include/gdpm_c_api.h` 中的 7 个 C ABI 导出函数、C#/Rust/Go/Python/Node.js 绑定符号一致性、Release 与 ASan/UBSan 构建以及跨运行时测试（`T1–T93`）。
- 详细规范：[系统架构](../architecture.md) 与 [模块接口契约](../module-contracts.md)。
