# JSON Schema 规范与跨运行时校验契约（Draft 2020-12）

<!-- gdpm:i18n canonical=docs/json-schema.md sha256=783d2706dbb8abc8 -->

> 本文档属于 **`gdpm` & `gdx`（Godot 4.7.2 多入口包管理方案）** 架构设计文档集。返回总览：[README.md](../../README.zh-CN.md) · [文档中心](./README.md)。 · [English](../json-schema.md)
> 相关文档：[清单规范与依赖解析](./manifests-and-resolution.md) · [多注册表适配器](./registries.md) · [存储与链接引擎](./storage-and-linking.md) · [CLI 与 CI/CD 规范](./cli-and-ci.md) · [核心模块接口契约](./module-contracts.md) · [AI Agent 友好架构](./agent-integration.md) · [测试与验收矩阵](./testing-and-verification.md)

本文定义 `gdpm` & `gdx` 生态的权威 **JSON Schema（Draft 2020-12）** 体系，覆盖清单文件、锁文件、注册表协议、CLI `--json` 信封、MCP 规划结果与 CAS 索引等 7 份核心数据契约。通过单一权威 Schema 源（Single Source of Truth），同时服务于 **IDE 智能补全与实时校验**、**C++20 与纯 GDScript 双内核离线校验**、**CI 静态门禁（`gdpm validate`）** 以及 **AI Agent / Code Mode 强类型推导（`gdpm schema`）**。

---

## 1. 标准选型与全局设计原则

1. **统一标准版本**：全部 Schema 采用 **JSON Schema Draft 2020-12**（`$schema: "https://json-schema.org/draft/2020-12/schema"`），利用 `$defs`、`$dynamicRef`、`if/then/else` 条件分支与 `unevaluatedProperties` 精确表达按 `source` 区分的依赖描述符约束。
2. **离线零网络依赖（Bundled First）**：
   - 全部 7 份 Schema 在构建期随 `libgdpm_core` 二进制（只读静态字节数组）与纯 GDScript 包内资源一同内置打包。
   - 运行 `gdpm validate`、安装前静态校验或 IDE 本地校验时**绝不发起任何外部 HTTP 请求**，保证离线内网环境、air-gapped CI 与 WASI 沙箱 100% 可用。
3. **IDE 生态零配置接入**：
   - 在项目 `godot.json` 顶部支持可选 `"$schema"` 字段，可指向远程发布 URI（例如 `https://raw.githubusercontent.com/<org>/gdpm/main/schemas/v1/godot.schema.json`）或本地导出路径（例如 `./.godot_pm/schemas/godot.schema.json`）。
   - 规划向社区 [SchemaStore.org](https://www.schemastore.org/) 注册 `godot.json` 与 `godot-lock.json` 文件名自动匹配规则，使 VS Code、Cursor、JetBrains Rider、Neovim 与 Godot 外部编辑器开箱即得悬停文档、枚举补全与错误波浪线。
4. **`$schema` 严格排除出 `manifest_hash` 计算**：
   - 为避免团队成员在本地相对路径 Schema 与远程 Schema URI 之间切换时引发无意义的锁文件漂移，`$schema` 字段**绝不参与** `godot-lock.json` 的 `manifest_hash` 摘要计算（仅在编辑器提示与外部校验器定位 Schema 时生效）。
5. **严格边界与扩展槽分离**：
   - 对确定性协议对象（`godot.json` 顶层、`DepSpec`、`godot-lock.json`）默认启用 `additionalProperties: false`，第一时间拦截拼写错误（例如把 `auto_enable` 误写为 `autoEnable`）。
   - 若插件或工具确需承载自定义元数据，统一预留 `"x_metadata"` 扩展对象槽位，避免破坏主契约严格性。

---

## 2. 权威 Schema 目录（7 份核心契约）

所有 Schema 按主协议版本分目录管理（`schemas/v1/<name>.schema.json`），与各领域规范文档一一对应：

| Schema 标识（`--target`） | 规范文件名 | 校验目标 | 严格度策略 | 关联规范文档 |
| --- | --- | --- | --- | --- |
| `godot` | `godot.schema.json` | 项目与插件清单 `godot.json` | `additionalProperties: false` + 按 `source` 条件分支 | [清单规范与依赖解析](./manifests-and-resolution.md) §1 |
| `lock` | `godot-lock.schema.json` | 确定性锁文件 `godot-lock.json`（v1） | `additionalProperties: false` + 双层 SHA-256 格式 | [清单规范与依赖解析](./manifests-and-resolution.md) §2 |
| `registry-index` | `registry-index.schema.json` | GitHub 静态注册表总索引 `index.json` | 允许向前兼容扩展字段（`x_*`），强校验包索引结构 | [多注册表适配器](./registries.md) §2 |
| `registry-package` | `registry-package.schema.json` | 单包多版本元数据 `packages/<pkg>.json` | 强校验 SemVer、归档 SHA-256、下载 URL 与 `yanked` | [多注册表适配器](./registries.md) §2 |
| `cli-envelope` | `cli-envelope.schema.json` | 所有 `gdpm ... --json` 输出信封 | `oneOf` 严格区分 `ok: true` 成功体与 `ok: false` 错误体 | [CLI 与 CI/CD 规范](./cli-and-ci.md) §2 |
| `mcp-plan` | `mcp-plan.schema.json` | `gdpm --dry-run --json` 与 MCP `gdpm_plan` 响应 | 强校验 `plan_hash`、变更列表与风险文件分类 | [AI Agent 友好架构](./agent-integration.md) §3 |
| `cas-project-refs` | `cas-project-refs.schema.json` | CAS 分片引用清单 `projects/<hash>.json` | 强校验项目路径哈希、引用树摘要与活跃时间戳 | [存储与链接引擎](./storage-and-linking.md) §2 |

---

## 3. 核心 Schema 结构约束要点

以下约定对应已落地于 `schemas/v1/*.schema.json` 并逐字节嵌入 `core_cpp/src/embedded_schemas.hpp` 的权威 Draft 2020-12 契约：

### 3.1 `godot.schema.json`（项目与插件清单）

- **顶层必填字段**：`name`、`version`。
- **标识符与版本格式**：
  - `name` 与 `dependencies` / `dev_dependencies` / `overrides` 的键名匹配 `^[a-z0-9][a-z0-9_-]{0,63}$`（全小写，规避跨平台导出大小写冲突 `#119526`）。
  - `version` 遵循 SemVer 2.0.0 正则；`godot_version` 遵循多段 SemVer 区间表达式正则。
- **枚举白名单**：
  - `engine_flavor`：`["any", "standard", "mono"]`（默认 `"any"`）。
  - `runtime`：`["gdscript", "csharp", "cpp", "wasm", "hybrid"]`（默认 `"gdscript"`）。
  - `import_method`：`["auto", "clone", "hardlink", "copy", "virtual_link"]`（默认 `"auto"`）。
- **路径沙箱与安全模式约束**：
  - `install_root` 必须以 `res://` 开头，且正则禁止父目录跳转片段与反斜杠。
  - `subfolder`、`exclude[*]`、`bin.*`、`executable_paths[*]`、`resource_pack` 仅允许规范化相对路径，禁止前导斜杠、反斜杠与父目录越界片段。
  - `registries.*` 必须为 `https://`（或显式标注的本地开发地址），且格式校验拒绝 URL 内嵌用户名密码或明文 Token 凭据。
- **`dependencies` / `dev_dependencies` 与 `overrides` 规则**：
  - `dev_dependencies` 复用与 `dependencies` 完全一致的 `$defs/DepSpec`。
  - `overrides.<pkg>` 采用 `oneOf`：支持 SemVer 区间字符串简写，或完整 Fork 替换对象（复用 `$defs/DepSpec` 约束）。
- **`DepSpec` 按 `source` 的 `if / then` 条件校验**：
  - `source == "github"`：必填 `repo`（匹配 `^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$`）与 `version`；禁止 `path`、`registry`、`asset_id`、`store_url`。
  - `source == "registry"`（或省略 `source`）：必填 `version`，可选 `registry`（默认 `"default"`）；禁止 `repo`、`path`、`asset_id`、`store_url`。
  - `source == "local"`：必填 `path`，可选 `link`（布尔）；禁止 `repo`、`registry`、`version`、`asset_id`、`store_url`、`subfolder`、`exclude`。
  - `source == "assetlib"`：必填 `asset_id`（数字字符串）与 `version`；禁止 `repo`、`registry`、`path`、`store_url`。
  - `source == "asset_store"`：必填 `store_url`（匹配官方商店资产路径前缀）与 `version`；禁止 `repo`、`registry`、`path`、`asset_id`。

### 3.2 `godot-lock.schema.json`（确定性锁文件 v1）

- **版本钉死**：`lockfile_version` 必须为常量 `1`（`const: 1`），未知主版本在校验入口直接以退出码 `2` 拒绝。
- **摘要格式统一**：
  - `manifest_hash` 匹配 `^sha256:[0-9a-f]{64}$`。
  - `packages.<pkg>.download.archive_sha256` 与 `packages.<pkg>.files.<rel_path>.sha256` 统一匹配 64 位小写十六进制 `^[0-9a-f]{64}$`。
- **`local` 与远程包分支区分**：
  - `source == "local"` 要求 `local_path` 与 `link`，不要求 `download` 与 `files`。
  - 远程包要求 `download`、`extraction`、`resolved_from` 与 `files`（每个文件条目含 `sha256`、`size >= 0`、`executable` 布尔值）。

### 3.3 `cli-envelope.schema.json` 与 `mcp-plan.schema.json`

- **`cli-envelope`**：
  - 顶层固定字段：`schema_version`（`const: 1`）、`command`、`gdpm_version`、`ok`、`exit_code`（整数 `0..7` 或 `130`）、`duration_ms`（非负整数）、`data`、`warnings`（数组）、`error`。
  - `ok: true` 分支中 `data` 非空且 `error: null`；`ok: false` 分支中 `data: null` 且 `error` 必须包含对象（`code` 属于 23 个稳定 `ERR_*` 枚举之一、`message`、`context`、`remediation` 数组）。
- **`mcp-plan`**：
  - 必填 `plan_hash`（`^sha256:[0-9a-f]{64}$`）、`manifest_hash`、`operations`（`add` / `upgrade` / `downgrade` / `remove` / `keep`）、`risk_summary`（分类列出 `@tool`、`EditorPlugin`、`.gdextension`、`executable_paths` 与 `requires_editor` 风险项）。

---

## 4. Schema 生命周期、校验与代码派生架构

```mermaid
flowchart TD
    Source["权威 JSON Schema 集合 (Draft 2020-12 / schemas/v1/*.schema.json)"] --> BuildEmbed["构建期嵌入 (C++20 静态字节数组 + GDScript 资源)"]
    Source --> SchemaStore["社区发布 (GitHub Raw URI + SchemaStore.org 自动匹配)"]
    Source --> GenTypes["gdpm schema 派生输出 (JSON Schema / TypeScript .d.ts / Python .pyi)"]

    BuildEmbed --> CoreVal["libgdpm_core 离线校验引擎 (严格 RFC 8259 + Draft 2020-12 规则)"]
    BuildEmbed --> GdVal["纯 GDScript 兜底校验器 (100% 规则对等)"]

    SchemaStore --> IDE["IDE 实时补全与悬停文档 (VS Code / Cursor / Rider / Neovim)"]
    GenTypes --> Agent["AI Agent / Code Mode / CI 静态类型检查"]

    CoreVal --> Diag["统一诊断输出 (ERR_MANIFEST_INVALID / 退出码 2 / RFC 6901 JSON Pointer)"]
    GdVal --> Diag
```

---

## 5. 跨运行时离线校验与 RFC 6901 诊断规范

为遵守一核十一端架构的**字节级行为一致性**红线，校验器按双路径实现并受一致性套件约束：

1. **C++20 主路径（`libgdpm_core`）**：
   - 复用自研严格 RFC 8259 JSON 解析器（`json_util.hpp`）与内置校验引擎（`schema_validator.hpp`），执行 7 份 Draft 2020-12 Schema（全部 `additionalProperties: false`）与交叉字段规则校验。
   - 通过 `gdpm_c_api.h` 暴露给无运行时二进制 CLI、GDExtension、`libgodot`、`Godot_mono` C#、Rust、Node.js、Python、Golang、Docker 容器与 WASM。
2. **纯 GDScript 兜底路径**：
   - 鉴于 Godot 4.7.2 原生不内置通用 JSON Schema 引擎，纯 GDScript 兜底内核实现与上述 7 份 Schema **100% 规则语义对等**的结构化校验器（覆盖必填键、类型、枚举、正则、`additionalProperties` 与 `source` 条件分支），确保无原生二进制平台（如 Android 编辑器）输出完全一致的错误码与字段路径。
3. **语义补充校验（Schema 之上的运行时规则）**：
   - JSON Schema 负责结构、类型、格式与条件字段完整性；涉及跨字段与文件系统状态的约束（如 `registries` 别名引用存在性、同一项目内仅大小写不同的包名冲突、`godot-lock.json` 的 `manifest_hash` 一致性、`local` 路径存在性）由解析器在 Schema 校验通过后立即执行，共用同一诊断结构返回。
4. **RFC 6901 JSON Pointer 诊断格式**：
   - 校验失败统一返回错误码 `ERR_MANIFEST_INVALID`（退出码 `2`），并在 `error.context.violations` 中附带标准 **RFC 6901 JSON Pointer** 定位与修复建议，便于人类、IDE 与 AI Agent 精准定位单行缺陷：

     <!-- gdpm:schema=cli-envelope -->

     ```json
     {
       "schema_version": 1,
       "command": "validate",
       "gdpm_version": "0.1.0",
       "ok": false,
       "exit_code": 2,
       "duration_ms": 8,
       "data": null,
       "warnings": [],
       "error": {
         "code": "ERR_MANIFEST_INVALID",
         "message": "Schema validation failed for godot.json (2 violations)",
         "context": {
           "file": "godot.json",
           "schema": "godot",
           "violations": [
             {
               "pointer": "/dependencies/dialogue_manager/autoEnable",
               "keyword": "additionalProperties",
               "message": "Unknown property 'autoEnable'; did you mean 'auto_enable'?"
             },
             {
               "pointer": "/dependencies/ai_core",
               "keyword": "required",
               "message": "Missing required property 'version' for source 'registry'"
             }
           ]
         },
         "remediation": [
           {
             "action": "fix_manifest_field",
             "description": "Rename 'autoEnable' to 'auto_enable' and declare 'version' for 'ai_core'",
             "safe_auto": false
           }
         ]
       }
     }
     ```

---

## 6. CLI、IDE 与 AI Agent 集成工作流

### 6.1 命令行静态校验（`gdpm validate`）

```bash
# 默认校验当前项目根目录的 godot.json 与 godot-lock.json（若存在）
gdpm validate

# 在 CI 门禁或注册表 PR 检查中校验指定文件并输出机器可读 JSON 诊断
gdpm validate godot.json godot-lock.json --json
gdpm validate --schema registry-index index.json --json
```

### 6.2 离线导出 Schema 与派生类型（`gdpm schema`）

```bash
# 导出全部 7 份 JSON Schema 到项目本地目录供离线 IDE 或外部工具引用
gdpm schema --target all --format jsonschema --out .godot_pm/schemas

# 按需向 stdout 输出单个 Schema（供 Agent 或编辑器插件即时读取）
gdpm schema --target godot --format jsonschema

# 为 Code Mode 派生 TypeScript (.d.ts) 或 Python (.pyi) 强类型存根
gdpm schema --target all --format ts --out .godot_pm/types/gdpm.d.ts
gdpm schema --target all --format pyi --out .godot_pm/types/gdpm.pyi
```

### 6.3 与 `gdpm init` 及 MCP Server 的联动

- **`gdpm init`**：默认生成带 `"$schema"` 字段的 `godot.json`（可通过 `--template` 与 `--write-git-config` 定制初始模板与 `.gitignore`/`.gitattributes`）。
- **MCP Server**：Agent 可通过 `gdpm schema --target <name> --format jsonschema` 或读取只读资源快速获取精确结构定义；MCP 工具自身入参（Tool Input Schema）亦复用本体系的 Draft 2020-12 `$defs` 子集，消除 CLI 与 MCP 字段命名漂移。

---

## 7. 版本演进策略与一致性验收要求

1. **向后兼容演进（`v1` 内小改动）**：
   - 在 `schemas/v1/` 内仅允许**增量追加可选字段**或**放宽已有枚举**，绝不删除必填字段、收紧已有合法格式或变更字段类型。
2. **不兼容升级（`v2` 主版本）**：
   - 仅当 `godot-lock.json` 的 `lockfile_version` 或 CLI `schema_version` 升级至 `2` 时开辟 `schemas/v2/` 目录，并保留 `v1` Schema 供旧项目校验与迁移诊断。
3. **跨运行时一致性与回归门禁**（纳入 [测试与验收矩阵](./testing-and-verification.md)）：
   - **正反用例集（Schema Conformance Fixtures）**：为 7 份 Schema 维护合法样本与边界非法样本（拼写错误、缺必填字段、非法 `source` 组合、越界路径、非 64 位 SHA-256），要求 C++20 校验器、纯 GDScript 校验器与外部标准 Draft 2020-12 校验器（如 Python `jsonschema` / Node `ajv`）给出**完全一致的通过/拒绝判定与 JSON Pointer 路径**。
   - **CI 文档与自举校验**：所有示例 `godot.json`、`godot-lock.json`、注册表样例与 `--json` 集成测试输出均自动通过对应 Schema 校验，确保规范文档与实现零漂移。
