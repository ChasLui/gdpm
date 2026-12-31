# 变更日志

<!-- gdpm:i18n canonical=CHANGELOG.md sha256=3fbe6a7798966e04 -->

> [English](../../CHANGELOG.md) · **简体中文**

本项目的全部重要变更均记录于此文件。

格式遵循 [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)，版本号遵循 [Semantic Versioning](https://semver.org/spec/v2.0.0.html)。

## [Unreleased]

## [0.2.0] - 2026-12-31

### 新增

- 社区注册表集成（PR #18）：在 C++ 核心（`init`/`search`/`add`/`outdated`）、纯 GDScript 兜底插件（`addons/gdpm/cli.gd`）、MCP `gdpm_search` 与 TS/PYI 代码生成中默认接入 `ChasLui/gdpm-registry` 索引（支持 `GDPM_DEFAULT_REGISTRY` 与 `.gdpmrc` `[registry "default"] url` 覆盖）。
- 检索发现、桥接与线上冒烟检查（PR #18）：新增 `--tag`、`--source`/`bridge_source` 与 `--compatible` 检索过滤及确定性排序、`gdpm add` 自动版本解析、`asset_store:` 桥接支持（含 `outdated`）、`--no-default-registry`、空 ZIP `subfolder` 解压守卫（`ERR_SCHEMA_INVALID`）、libcurl 连接与低速超时保护、实时 CORS `community-registry` Playground 场景、`scripts/check_live_registry.py`、SHA 固定的 `.github/workflows/registry-smoke.yml` 以及离线测试套件 `T93`。
- 双语 EN/`zh-CN` 文档 SSOT（PR #21）：新增 `README.zh-CN.md`、`llms-zh.txt`、30 对英文权威源与简体中文镜像文档（5 份 ADR，含 `ADR-0004`）、防脑裂哈希与结构等价校验器 `scripts/sync_i18n_docs.py`、双语生成脚本 `scripts/generate_docs.py`，以及输出 70 个原生双语 HTML 页面（零回退横幅，`api/ssot.json` 暴露 `bilingual_pair_count: 30`）的 GitHub Pages 门户。

### 变更

- 确定性验证与文档 SSOT 加固（PR #19、PR #20、PR #22）：新增 `T1–T93` 范围漂移门禁、变量名无关 WASM `outPtr` 所有权与虚拟注册表校验、JS `node --check`、四端注册表 URL 与 12 项共享 CLI 参数一致性校验、`paseo.json` 与 `scripts/paseo_run.py` 审计、覆盖 5 个脚本与 `.githooks/pre-commit` 的 `configure_utf8_stdio()`、`ADR_INDEX` `Unknown` 与 `DOC_CATALOG`/`llms-zh.txt` 治理文档误入守卫、`.github/labeler.yml` YAML 与 `llms-zh.txt` 一致性校验、`scripts/verify_local.py` 跨端版本 SSOT 一致性门禁，以及 `T61`/`T69`/`T75`/`T80`/`T92` 负向回归用例。

### 修复

- WASM Playground 与 Pages 门户（PR #18）：修复 `web/playground/worker.js` `execCore()` 对静态 `last_res` 缓冲区的双重释放；将 `scene-router@1.3.0` 虚拟注册表依赖修正为 SemVer 字符串 `"^2.1.0"`；在 `web/playground/playground.js` 中保留场景提示横幅并在冷启动时拉取社区注册表；修正 `scripts/pages/templates.py` 中的首页 CLI/`gdx` 示例；在 `T83` 与 `tests/test_wasm_runtime.mjs` 中补充回归门禁。

## [0.1.1] - 2026-12-31

### 修复

- 发布打包与 OCI 规范（PR #16）：在 `.github/workflows/release.yml` 中新增 `windows-x86_64` 自包含 `.zip` 发布构建，采用经 SHA-256 校验的静态 `zlib-1.3.1` 与 `curl-8.12.1`（Schannel）、固定 MSVC `cl.exe`、增量导出 `GITHUB_PATH` 并在隔离 `dist\stage\` 目录执行冒烟测试；为 `meta-godot-ci` 设置 `flavor: latest=false`，确保 `ghcr.io/chaslui/gdpm:latest` 始终指向 `:slim`；为 `download-artifact` 增加 `pattern: gdpm-dist-*` 防止 `.dockerbuild` 记录泄漏到 GitHub Releases；将 `*.zip` 纳入 `SHA256SUMS.txt` 与构建来源证明。
- Windows 工具链兼容性（PR #16）：在 `core_cpp/CMakeLists.txt` 中为非 MSVC Win32 构建补充 `_CRT_SECURE_NO_WARNINGS`、`NOMINMAX` 与 `WIN32_LEAN_AND_MEAN` 定义；在 `tests/test_roadmap_fullstack.py`（`T48`）与 `tests/test_hardening.py`（`T89`）中为 Windows Go cgo 测试显式选择 `gcc`/`clang` 并清空 `CXX`；在 `scripts/verify_local.py` 中锁定全部四项发布不变式（`windows-x86_64`、`latest=false`、`pattern: gdpm-dist-*`、`*.zip`）。

## [0.1.0] - 2026-12-31

### 新增

- 版本化 Git 工程配置：`.editorconfig`、`.gitattributes`（diff 驱动、生成文件/二进制/`export-ignore` 规则）、`.gitignore` 加固、`.gitmessage`、`.git-blame-ignore-revs`、`.githooks/{pre-commit,commit-msg,pre-push}` 以及 `scripts/install_git_hooks.py`。
- GitHub 治理与社区文件：`LICENSE`（MIT）、`SECURITY.md`、`CONTRIBUTING.md`、`CODE_OF_CONDUCT.md`、`.github/CODEOWNERS`、`.github/PULL_REQUEST_TEMPLATE.md`、结构化 YAML Issue 表单、`.github/dependabot.yml`、`.github/labeler.yml`、`.github/release.yml` 与 `.github/repo-settings.json`。
- 加固的 Node-24 SHA 固定 GitHub Actions 工作流：`ci.yml`（静态审计、Ubuntu/macOS 矩阵、Docker 冒烟测试）、`pr-governance.yml`（Conventional Commits 标题校验、路径与规模标签）、`security.yml`（工作流供应链审计、CodeQL C++/Python、Dependency Review）与 `release.yml`（跨平台产物、固定 `GODOT_SHA256` 的 GHCR `slim` 与 `godot-ci` OCI 镜像、构建来源证明、SHA256 校验和）。
- `scripts/check_github_hygiene.py`、`scripts/sync_github_settings.py` 以及自动化 Git/GitHub 工程测试套件（`T61–T65`）。
- Markdown 文档工程升级：`.markdownlint-cli2.jsonc`、文档中心（`docs/README.md`）、ADR（`docs/adr/0000–0003`）、自动生成 SSOT 矩阵（`docs/reference-matrix.md`）、`llms.txt`、`scripts/generate_docs.py`、`scripts/check_docs_engineering.py`、文档内 7/7 JSON Schema 实时校验以及测试套件 `T66–T70`。
- 多 Agent 环境工程升级：统一 Antigravity（`.agents/`）、Claude Code（`.claude/` + `.mcp.json`）、OpenAI Codex（`.codex/config.toml`）、Gemini CLI（`.gemini/` + `GEMINI.md`）、Oh My Pi（`.omp/`）、Pi（`.pi/`）、DeepSeek Harness（`.dsh/`）与 Dev Container（`.devcontainer/devcontainer.json`）配置，共享 `scripts/gdpm_mcp_launcher.py`（7/8 配置 `--read-only` MCP）、`scripts/agent_guard_hook.py`、`scripts/doctor_agents.py`、`scripts/check_agent_environment.py` 以及测试套件 `T71–T78`。
- GitHub Pages 门户与 WASM/OPFS Playground：由 `scripts/build_pages_site.py` 与 `scripts/pages/` 构建的双语（`en` + `zh-CN`）静态文档站、`web/site/` 静态资源、`web/playground/` 浏览器沙箱（`worker.js`、`opfs-vfs.js`、`playground.js`）、`pages.yml` 工作流以及测试套件 `T79–T84`。
- 硬化、模块化与边界修复（`T85–T92`，PR #12 与 PR #13）：将 `core_cpp/src/engine.cpp` 拆分为 7 个职责单一的编译单元并启用单次隐藏可见性 OBJECT 构建；为全部 7 份 JSON Schema 收紧 `additionalProperties: false` 并新增 `scripts/sync_embedded_schemas.py`；加固全部 5 语言绑定与 16 个纯 GDScript 兜底模块；修复 Pages 占位符 NUL 泄漏、XSS URI 白名单及 OPFS/worker 竞态；统一 `scripts/_audit_common.py`；加固守卫钩子、pre-commit、Dockerfile 与 CI 工作流；清理过时文档表述。
- Windows 运行时一致性与确定性静态门禁（PR #14）：在 `core_cpp/src/cmd_exec.cpp` 中实现原生 Win32 `CreateProcessW` 启动；为 `T90` 增加 `T90_UNIT_OK` 哨兵与真实 CLI 断言以消除 Godot `-s` 解析错误静默通过；修复 Windows `file:///` URI 处理、`gdx.exe` 后缀、Rust/Go cgo `PATH`/`LDFLAGS` 及 C# `DefaultItemExcludes`（`CS0579`）；在 `scripts/verify_local.py` 中固化无 `PyYAML`、`PYTHONOPTIMIZE=1` AST、MSVC 严格编译标志、Docker `--mount`、正则一致性与 `CreateProcessW` 结构检查；在 `win11-dev`（Godot 4.7.2、Go 1.27.5、GCC 16.2.0、MSVC 2022）通过 92/92（`T1–T92`）零跳过验证。
- **PR #4（完备性升级，`T51–T60`）**：原文内嵌 7 份 JSON Schema 与离线 RFC 6901 校验器、多文件 `validate`、对象形式 `overrides`、选择性 `update`、多源 `add`、`remove` 锁文件与状态同步、`init --template`/`--write-git-config`、`pack --dry-run`/`executable_paths`/`plugin.cfg` 检查、`store verify --quarantine/--repair`、`dlx_cache` 清理、`export-prepare --check-only --platform`、实时进度回调、Windows 可移植性守卫、扩展 WASM/GDExtension/`libgodot` 桥接、完整纯 GDScript CLI + 4 页签 `GdpmPanel` UI + 23/23 GDScript 修复建议以及 5 语言 SDK 辅助方法对齐。
- **PR #3（三阶段路线图全栈落地，`T43–T50`）**：RFC-03 HTTP 重试与 ETag 缓存、Linux `FICLONE`、Asset Store Beta 静态桥接、带实时 Godot 执行的三层 `gdx`、纯 GDScript Godot 4.7.2 无头支持、Rust/Go/C# SDK 对齐、`libgodot` 符号探测、WASM 编译目标以及 CI Node 24 迁移。
- **PR #2（Agent 工程升级，`T35–T42`）**：`agent_support.hpp` 中的 23 个标准 `ERR_*` 错误码与修复建议、密钥脱敏、点号路径 `--fields` 投影、非交互检测、完整 MCP Server 协议（10 工具 / 5 只读、5 资源、4 提示词、一次性 TOCTOU `plan_hash`）、Code Mode SDK 对齐、`AGENTS.md`/`CLAUDE.md` 与 `skills/gdpm/`。
- **PR #1（核心实现，`T1–T34`）**：零额外依赖 C++20 核心（`libgdpm_core` + C ABI）、原生 `gdpm`/`gdx` CLI、纯 GDScript 兜底插件、7 份 Draft 2020-12 JSON Schema、5 语言绑定、Docker OCI 定义与端到端/安全测试套件。
