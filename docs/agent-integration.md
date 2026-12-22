# AI Agent 友好架构规范（CLI / MCP / Skill / Code Mode）

> 本文档属于 **`gdpm` & `gdx`（Godot 4.7.2 多入口包管理方案）** 架构设计文档集。返回总览：[README.md](../README.md) · [文档中心](./README.md)。
> 相关文档：[总体架构](./architecture.md) · [CLI 与 CI/CD 规范](./cli-and-ci.md) · [核心模块接口契约](./module-contracts.md) · [安全边界与实施路线](./security-and-roadmap.md) · [高性能架构](./performance.md) · [测试与验收矩阵](./testing-and-verification.md)

本文定义 `gdpm` & `gdx` 面向 **AI 编程助手与自动化 Agent**（如 Gemini、Claude Code、Cursor、Codex、CI Agent 与自定义编排器）的四层友好接入规范：**Agent-First CLI**、**内建 MCP Server**、**标准 Agent Skill（`SKILL.md`）** 以及 **Code Mode 编程式编排**。所有 Agent 入口均复用 `libgdpm_core` 与同一套安全红线，绝不引入绕过安全校验的后门。

---

## 1. 四层 Agent 接入架构总览

不同 Agent 宿主与任务复杂度适合不同的交互形态：`gdpm` 提供由简到繁、按需渐进的四层 Agent 接入面，避免单一形态导致的工具膨胀或上下文爆炸：

```mermaid
flowchart TD
    Agent["AI Agent / 编排器 (IDE / CLI / CI / Cloud)"] --> ModeSelect{"按任务形态选择接入层"}

    ModeSelect -->|"单步终端操作"| AgentCLI["1. Agent-First CLI (--json / --dry-run / remediation)"]
    ModeSelect -->|"工具协议直连"| MCPServer["2. 内建 MCP Server (gdpm mcp --transport stdio/http)"]
    ModeSelect -->|"规范化工作流引导"| SkillPkg["3. 标准 Agent Skill (skills/gdpm/SKILL.md)"]
    ModeSelect -->|"多步复合筛选与批处理"| CodeMode["4. Code Mode (TS/Python/Rust SDK + gdpm schema + WASM 沙箱)"]

    AgentCLI --> CABI["libgdpm_core (C++20 / C ABI) 或纯 GDScript 兜底"]
    MCPServer --> CABI
    CodeMode --> CABI
    SkillPkg -.->|"指导精准调用"| AgentCLI
    SkillPkg -.->|"指导安全编排"| MCPServer
    SkillPkg -.->|"指导零幻觉脚本"| CodeMode

    CABI --> Guard["统一安全与事务闸口 (plan_hash 两阶段提交 / auto_enable:false / 凭据脱敏)"]
```

| 接入形态 | 适用场景 | Token 效率与延迟 | 核心能力 |
| --- | --- | --- | --- |
| **1. Agent-First CLI** | 任意具备 Shell 能力的 Agent | 中（依赖 `--fields`/`--limit` 裁剪） | 零交互挂起、单对象 `--json` 信封、全命令 `--dry-run`、结构化 `remediation` 自修复建议 |
| **2. 内建 MCP Server** | 支持 Model Context Protocol 的 IDE / Agent | 高（按需拉取 Resources + 精简 10 工具） | 无运行时 C++ 二进制内建 `gdpm mcp`（冷启动 `< 10 ms`），支持 `--read-only` 与 `plan_hash` 两阶段提交 |
| **3. Agent Skill（`SKILL.md`）** | 需要遵循团队最佳实践与避坑指南的通用 Agent | 极高（渐进式披露，正文 `< 200` 行） | 封装 Godot 4.7.2 已知 Issue 规避、扁平冲突解决、`overrides` 与两步无头 CI 标准流程 |
| **4. Code Mode（编程式编排）** | 批量升级筛选、依赖审计、多仓库治理等复杂任务 | **最高（10+ 轮往返压缩为 1 次脚本执行）** | 通过 `gdpm schema` 导出 `.d.ts`/`.pyi`/JSON Schema，直接用 Python/TS/Rust/WASM SDK 编排并仅返回精简摘要 |

---

## 2. 第一层：Agent-First CLI 规范

传统面向人类的 CLI 存在交互式阻塞、ANSI 转义噪音、无界输出撑爆上下文、报错无结构化修复指引等痛点。`gdpm` CLI 在 [CLI 规范](./cli-and-ci.md) 基础上强制增加以下 Agent 友好契约：

1. **零挂起非交互检测**：
   - 当检测到非 TTY `stdin`、`CI=true` 或 `GDPM_NON_INTERACTIVE=1` 时，自动禁用交互式提示、进度动画与 ANSI 颜色。
   - 遇到需要人类确认的高危动作（未缓存远程 `gdx`、`executable_paths` 提权）时，立即以退出码 `5` 返回结构化 JSON 错误，**绝不阻塞等待输入**。
2. **上下文窗口保护（`--fields` 与 `--limit`）**：
   - `list`、`outdated`、`search`、`store status` 在 `--json` 模式下支持 `--limit <n>`（默认上限 `50`）、`--cursor <token>` 分页与 `--fields <csv>` 字段投影，防止大型项目或公共索引一次吐出数百 KB 撑爆 Agent 上下文。
3. **全写命令支持 `--dry-run --json` 预演**：
   - `install`、`add`、`remove`、`update`、`eject`、`export-prepare`、`store prune` 均支持 `--dry-run --json`，返回结构化 `PlanDiff`（新增/升级/删除包列表、风险文件高亮 `@tool`/`EditorPlugin`/`.gdextension`、`plan_hash`），供 Agent 先审阅再落盘。
4. **结构化自修复建议（`remediation`）**：
   - `--json` 失败信封的 `error` 对象附带机器可读的 `remediation` 数组，明确指出可执行的修复命令与是否允许自动执行：

     <!-- gdpm:schema=cli-envelope -->

     ```json
     {
       "schema_version": 1,
       "command": "add",
       "gdpm_version": "0.1.0",
       "ok": false,
       "exit_code": 3,
       "duration_ms": 12,
       "data": null,
       "warnings": [],
       "error": {
         "code": "ERR_SEMVER_CONFLICT",
         "message": "Cannot converge shared_math: ^1.4.0 vs ^2.1.0",
         "context": { "package": "shared_math", "chains": ["ai_core@1.2.4 -> ^1.4.0", "combat_fx@2.0.1 -> ^2.1.0"] },
         "remediation": [
           { "action": "add_override", "description": "Pin shared_math in root godot.json overrides", "command": "gdpm override shared_math 2.1.0", "safe_auto": false }
         ]
       }
     }
     ```

---

## 3. 第二层：内建 MCP Server 规范（`gdpm mcp`）

无运行时 C++ 二进制内建轻量 MCP（Model Context Protocol，JSON-RPC 2.0）服务端，无需安装 Node.js 或 Python 即可启动（冷启动 `< 10 ms`）：

```bash
# 本地 IDE / Agent 标准 stdio 模式
gdpm mcp --project /path/to/godot-project

# 只读审计沙箱模式（仅暴露只读 Tools 与 Resources）
gdpm mcp --project /path/to/godot-project --read-only
```

### 3.1 精简高信号 Tool Surface（10 个核心工具）

避免暴露数十个碎片化工具消耗 Agent 工具选择注意力，按“只读探测”与“受控变更”严格分层并标注 MCP 注解：

| MCP Tool 名 | 权限注解 | 核心职责 |
| --- | --- | --- |
| `gdpm_inspect` | `readOnlyHint: true` | 单次调用返回项目 `godot.json`、锁文件对齐状态、宿主 Godot 版本/`engine_flavor`、已弹出包与 CAS 健康摘要 |
| `gdpm_search` | `readOnlyHint: true` | 按关键词、`godot_version`、`engine_flavor` 分页检索已配置注册表 |
| `gdpm_outdated` | `readOnlyHint: true` | 检查可升级的兼容版本与主版本变更 |
| `gdpm_plan` | `readOnlyHint: true` | 针对 `install`/`add`/`update`/`remove` 执行求解、风险文件静态扫描（`@tool`/`EditorPlugin`/`.gdextension`/`executable_paths`）并返回唯一 `plan_hash` |
| `gdpm_store_status` | `readOnlyHint: true` | 查看同卷 CAS 路径、去重率、活跃项目数与可回收估算 |
| `gdpm_apply` | `idempotentHint: true` | **必须携带 `gdpm_plan` 返回的 `plan_hash`** 执行原子落盘（防规划到执行期间的 TOCTOU 漂移），默认保持 `auto_enable: false` |
| `gdpm_eject` | `destructiveHint: false` | 解除指定包硬链接转为本地可写副本并写入 `.godot_pm/ejected.json` |
| `gdpm_export_prepare` | `idempotentHint: true` | 审计/解引用 `.gdextension` 软链（#109075）与大小写一致（#119526） |
| `gdpm_store_prune` | `destructiveHint: true` | 支持 `dry_run: true` 预览后按 TTL 与 10 分钟活跃保护窗口回收孤立 CAS 与 `trees/` |
| `gdpm_gdx_run` | `destructiveHint: true` | 运行本地或已批准的 `gdx` 工具；未缓存远程包或 `requires_editor: true` 必须经人类确认/显式策略放行，默认拒绝静默执行 |

`gdpm_plan` 与 `gdpm --dry-run --json` 返回的规划对象符合 `schemas/v1/mcp-plan.schema.json`：

<!-- gdpm:schema=mcp-plan -->

```json
{
  "plan_hash": "sha256:0f1e2d3c4b5a69788796a5b4c3d2e1f00f1e2d3c4b5a69788796a5b4c3d2e1f0",
  "manifest_hash": "sha256:9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
  "operations": [
    {
      "action": "upgrade",
      "pkg_id": "dialogue_manager",
      "from_version": "3.4.0",
      "to_version": "3.4.2",
      "auto_enable": false
    }
  ],
  "risk_summary": {
    "tool_scripts": [],
    "editor_plugins": ["dialogue_manager/plugin.cfg"],
    "gdextensions": [],
    "executable_paths": [],
    "requires_editor": false
  }
}
```

### 3.2 MCP Resources（按需只读 URI）

提供轻量只读资源 URI，避免 Agent 反复执行命令或整文件读取数千行锁文件：

- `gdpm://project/manifest` — 规范化后的 `godot.json`
- `gdpm://project/lockfile-summary` — 仅含包名、版本、来源与依赖边（**自动省略冗长 `files` 哈希表**，Token 节省 95%+）
- `gdpm://project/health` — 锁漂移、缺失包、`ejected` 状态与引擎版本兼容性诊断
- `gdpm://store/status` — 同卷 CAS 状态与链接能力探测结果
- `gdpm://errors/catalog` — 23 个全局稳定错误码与修复映射表

---

## 4. 第三层：标准 Agent Skill 规范（`skills/gdpm/`）

仓库规划随 `gdpm` 分发一套跨平台标准 Agent Skill 包（兼容 Gemini / Claude Code / Cursor / OpenAI Agents Skills 规范），采用**渐进式披露（Progressive Disclosure）**结构：

```text
skills/gdpm/
├── SKILL.md                       # 入口技能文件（YAML frontmatter + <200 行核心决策树与安全铁律）
└── references/
    ├── cli-json-schema.md         # --json 信封、--fields 与退出码速查（按需读取）
    ├── error-remediation.md       # 冲突/漂移/引擎不兼容的标准化排错手册（按需读取）
    └── codemode-recipes.md        # Python / TypeScript / Rust Code Mode 复合脚本范例
```

`SKILL.md` 核心指令约束（规范要点）：

1. **先探测、再规划、后落盘**：优先 `gdpm_inspect` / `gdpm list --json`，任何依赖变更前先跑 `gdpm_plan` / `--dry-run --json` 检查风险文件。
2. **默认不自动启用**：新增第三方插件后绝不私自将 `auto_enable` 设为 `true`，必须向用户汇总检出的 `@tool` / `EditorPlugin` / `.gdextension` / `executable_paths` 清单。
3. **严格遵守 Godot 4.7.2 红线**：CI 必须拆两步（`ci-install` + `godot --headless --import`，禁合并 `--headless --editor --script`）；禁止在编辑器内热升级 `gdpm` 自身；透传 `gdx` 参数遵循 `--` 边界。

---

## 5. 第四层：Code Mode 编程式编排规范

在批量依赖治理（例如“扫描 12 个依赖中所有仅补丁升级且不含新增 `@tool` 脚本的包并批量更新”）中，传统 Tool Calling 需要十余次 LLM 往返且中间结果会污染上下文。借助一核十一端架构的 **Python (`gdpm`) / Node.js-TS (`@gdpm/core`) / Rust (`gdpm-rs`) / Golang (`gdpm-go`) / WASM / Docker** 绑定与容器分发，`gdpm` 原生支持 **Code Mode**：

1. **自描述类型契约（零幻觉代码生成）**：
   - 提供 `gdpm schema --format <jsonschema|ts|pyi>` 命令，直接输出当前版本权威的 JSON Schema、TypeScript `.d.ts` 或 Python `.pyi` 类型存根，供 Agent 在编写编排脚本前一键注入精确类型定义。
2. **单脚本复合事务与本地过滤**：
   - Agent 在 1 段短脚本内直接调用强类型 SDK 完成“查询 → 过滤 → 规划 → 审计风险 → 按 `plan_hash` 应用 → 校验”，只向 LLM 返回精简的 JSON 汇总结果：

     ```python
     # Code Mode 调用示例（完整可运行配方见 skills/gdpm/references/codemode-recipes.md）
     import gdpm
     ctx = gdpm.Context(project=".")
     candidates = [p.name for p in ctx.outdated().data if p.is_patch_only]
     plan = ctx.plan_update(candidates)
     safe = [p.pkg_id for p in plan.packages if not p.risk_files]
     if safe:
         res = ctx.apply(ctx.plan_update(safe).plan_hash)
         print(res.summary_json())  # 仅向 Agent 返回几十字节摘要
     ```

3. **沙箱化 Code Mode 与容器化隔离（WASM / WASI & Docker）**：
   - 在云端或不可信代码执行沙箱中，Agent 可通过 WASI Preview 2 加载 `gdpm.wasm`（或直接拉起 `ghcr.io/<org>/gdpm:slim` 非 root 只读容器执行 `gdpm mcp --read-only`）运行 Code Mode 与只读审计逻辑：宿主仅授予目标项目目录的受控挂载句柄，**认证凭据（`GITHUB_TOKEN`/`.gdpmrc`）由宿主代理层按白名单域名注入**，沙箱内脚本完全无法读取宿主凭据或越出项目目录。

---

## 6. Autonomous Agent 专属安全红线

| 风险场景 | 强制防线 |
| --- | --- |
| **Agent 盲目启用恶意 `@tool` 插件** | `gdpm_apply` 与 CLI 默认强制 `auto_enable: false`；若 Agent 显式请求启用含 `@tool`/`EditorPlugin` 的新第三方包，MCP 层要求人工确认或策略白名单 |
| **规划与执行间的 TOCTOU 漂移** | MCP `gdpm_apply` 强制校验 `plan_hash` 与当前 `manifest_hash`、锁文件摘要一致，否则拒绝执行并要求重新 `gdpm_plan` |
| **MCP / 外部 CLI 与运行中编辑器并发踩踏** | 任何写操作前强制获取 `.godot_pm/project.lock`；若检测到 `.godot_pm/editor.pid` 存活，落盘后写入 `.godot_pm/reload_signal.json` 触发编辑器安全停用重扫，避免状态撕裂 |
| **凭据泄露进 LLM 上下文** | `libgdpm_core` 在所有 `--json`、MCP 响应、错误栈与日志出口统一强制脱敏 `Authorization`、`Cookie`、Token 查询参数与 `.gdpmrc` 路径内容 |
| **Agent 静默执行不可信远程 `gdx`** | 非 TTY / MCP 模式下未缓存远程 `gdx` 与 `requires_editor: true` 默认拦截（退出码 `5`），仅允许命中本地已锁定工具或显式人工批准 |
| **Agent 破坏性删除本地魔改或误删源码** | 强制遵循 `ejected.json` 保护与 `DirAccess.is_link()` 防删库守卫（#185）；`gdpm_store_prune` 与 `remove` 在 MCP 标注 `destructiveHint: true` |

---

## 7. 多 Harness 仓库级 Agent 环境工程（8 大平台统一接入）

仓库为 8 类 AI Agent 与开发容器提供开箱即用、零重复逻辑、默认最小权限（`--read-only`）的共享配置，并由 `scripts/` 下 4 个零依赖脚本统一驱动与校验：

| Harness | 仓库配置入口 | 关键能力 |
| --- | --- | --- |
| **Antigravity (`agy`)** | `.agents/skills.json`, `.agents/plugins.json`, `.agents/hooks.json`, `.agents/rules/`, `.agents/plugins/gdpm-dev/` | 自动发现 `skills/gdpm/`、插件化 MCP 与 `PreToolUse` 安全守卫钩子 |
| **Claude Code (`claude`)** | `CLAUDE.md`, `.mcp.json`, `.claude/settings.json`, `.claude/rules/`, `.claude/agents/`, `.claude/commands/` | 路径作用域规则、最小权限白/黑名单、专用只读审查 Subagents 与快捷命令 |
| **OpenAI Codex (`codex`)** | `.codex/config.toml`, `.codex/hooks.json`, `.codex/agents/*.toml` | `workspace-write` 沙箱（禁网）、`on-request` 审批、`audit`/`ci` Profiles、`PreToolUse` 钩子与 TOML Subagents |
| **Gemini CLI (`gemini`)** | `GEMINI.md`, `.gemini/settings.json`, `.gemini/agents/*.md`, `.gemini/commands/*.toml` | 统一指令入口、非信任默认 MCP、`BeforeTool` 安全钩子、专用 Subagents 与 TOML 命令 |
| **Oh My Pi (`omp`)** | `.omp/config.yml`, `.omp/mcp.json`, `.omp/rules/`, `.omp/agents/`, `.omp/extensions/gdpm-guard.ts` | Worktree 任务隔离（`task.isolation.enabled: true`）、`bash.patterns` 拒绝规则、`tool_call` 守卫扩展与角色化 Subagents |
| **Pi (`pi`)** | `.pi/settings.json`, `.pi/mcp.json`, `.pi/APPEND_SYSTEM.md`, `.pi/prompts/*.md`, `.pi/extensions/gdpm-guard.ts` | Project-trust 安全配置、`codemode` 工具模式、直连只读 MCP、Prompt 模板与 `tool_call` 守卫扩展 |
| **DeepSeek Harness (`dsh`)** | `.dsh/gdpm.cordis.yml`, `.dsh/gdpm-audit.cordis.yml` | 可通过 `dsh --profile headless --patch .dsh/gdpm.cordis.yml` 挂载的 Cordis 覆盖层（审计层默认 `read-only` preset） |
| **Dev Container** | `.devcontainer/devcontainer.json` | 非 root `vscode` 用户、预装 Ninja/libcurl/zlib、自动安装 Git 钩子与静态门禁 |

共享支撑脚本：

- `scripts/gdpm_mcp_launcher.py`：跨 7 大 MCP 平台统一的 stdio MCP 启动器（默认 `--read-only`，自动定位 `build/gdpm` 或 `GDPM_BIN`）。
- `scripts/agent_guard_hook.py`：统一 `PreToolUse` / `BeforeTool` / `tool_call` 安全守卫（支持 `--harness agy|claude|codex|gemini|pi|omp`，拦截强推、直推 `main`、`reset --hard`、`clean -fd`、`branch -D main`、裸 `rm -rf addons/` 与命令行明文凭据）。
- `scripts/doctor_agents.py`：环境就绪体检工具（`--portable --json` 脱敏输出工具链、7 大 Agent CLI、二进制、Git 钩子与 8 套配置状态）。
- `scripts/check_agent_environment.py`：零依赖静态契约审计器（已接入 `scripts/verify_local.py`、`ci.yml` 与 `T71–T78`）。
