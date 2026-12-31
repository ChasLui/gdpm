# 安全策略

<!-- gdpm:i18n canonical=SECURITY.md sha256=4c1622de555add41 -->

> [English](../../SECURITY.md) · **简体中文**

## 支持的版本

| 版本 | 是否支持 |
| --- | --- |
| `0.1.x` / `main` | 是 |

## 报告漏洞

请**不要**通过公开的 GitHub Issue 或 Pull Request 报告安全漏洞。

请使用 GitHub 私密漏洞报告通道：

- **地址**：<https://github.com/ChasLui/gdpm/security/advisories/new>

请尽量提供完整信息：受影响的组件与版本、复现步骤或最小 PoC、影响评估以及建议的修复方案。

### 响应时间表

- **确认收到**：3 个工作日内
- **初步分类与严重度评估**：7 个工作日内
- **修复与协同披露目标**：视严重度而定（高危漏洞立即优先处理）

## 覆盖范围

涵盖以下任意组件的安全报告均在受理范围内：

- 零额外依赖的 C++20 核心（`core_cpp/`），包括 ZIP 解压防护（`zip_guard.hpp`）、CAS 链接器（`cas_linker.hpp`）、软链接与目录联接删除守卫（`is_link()`）、HTTP 重定向鉴权头剥离以及密钥脱敏（`agent_support.hpp`）
- 内建 MCP Server（`gdpm mcp`），包括 `plan_hash` 一次性 TOCTOU 防护与 `--read-only` 沙箱边界
- 纯 GDScript 兜底插件（`addons/gdpm/`）
- 多语言绑定（`bindings/python`、`bindings/nodejs`、`bindings/csharp`、`bindings/rust`、`bindings/go`）
- 容器镜像（`docker/slim.Dockerfile`、`docker/godot-ci.Dockerfile`）与 GitHub Actions 供应链工作流

## 安全架构要点

- 对下载的归档包与每个 CAS 条目执行严格 SHA-256 校验
- 在 `core_cpp/src/zip_guard.hpp` 中防御 ZIP 路径穿越、Zip Bomb 与大小写冲突
- 新安装插件默认 `auto_enable: false`，远程 `gdx` 工具执行前设置确认门禁
- 官方 OCI 镜像默认使用非 root 运行用户（`UID 10001:10001`）
- 集成自动化 CodeQL（C/C++ 与 Python）、Dependency Review、ASan+UBSan 验证与 SHA 固定的 Node-24 CI 工作流
