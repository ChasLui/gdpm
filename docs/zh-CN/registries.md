# 多注册表适配器与网络可靠性设计

<!-- gdpm:i18n canonical=docs/registries.md sha256=6bd15662579e37e9 -->

> **文档状态**：已落地并经 `T1–T93` 自动化门禁持续验证（权威 Schema 见 `schemas/v1/`）。 · [English](../registries.md)
> **目标引擎**：Godot 4.7.2（内置 `HTTPRequest`、`TLSOptions`、`ZIPReader`）
> **图例约定**：本文明确区分 **`[基线]`**（源自方案参考规格的架构与选型结论）与 **`[已确认规范]`**（补全 RFC-01 索引 Schema 与 RFC-03 认证/重定向/限流/重试规范的评审定稿）。

相关文档：[项目总览](../../README.zh-CN.md) · [文档中心](./README.md) · [总体架构](./architecture.md) · [清单规范与依赖解析](./manifests-and-resolution.md) · [JSON Schema 规范](./json-schema.md) · [存储与链接引擎](./storage-and-linking.md) · [`gdx` 临时执行器](./gdx-runner.md) · [CLI 与 CI/CD 规范](./cli-and-ci.md) · [高性能架构](./performance.md) · [核心模块契约](./module-contracts.md) · [安全边界与路线图](./security-and-roadmap.md)

---

## 1. 注册表总体选型结论 `[基线]`

在 Godot 4.7.2 生态过渡期，`gdpm` 采用**以 GitHub 为主力、兼容旧版官方 Asset Library、为新版官方 Asset Store 预留实验适配器与桥接能力**的多注册表策略：

- **为什么不能强依赖新版官方 Asset Store（`https://store.godotengine.org/api/v1`）作为唯一后端**：
  1. 尽管 Godot 4.7.2 已将编辑器内置商店默认端点切换至 `https://store.godotengine.org/api/v1` 并在启动时清除了旧版 `asset_library/available_urls` 配置，但官方新商店仍处于 **Beta** 阶段。
  2. 官方文档尚未记载包与包之间的依赖声明机制，且既有的旧版 AssetLib 插件并未自动迁移，需作者手动重新上传。
  3. 第三方工具 `godot-store-mcp` 的接入说明指出，新商店认证基于 Keycloak OIDC、页面采用 HTMX 服务端渲染，尚未开放公开稳定的 JSON REST API 文档。
  4. 2026 年 9 月末至 10 月初期间，社区已在 Godot 4.7.2 桌面端与 Steam 版中复现并确认访问 `/api/v1` 返回 `Request failed, return code: 500` 错误。
- **可行落地路径**：以 **GitHub 静态 JSON 索引**（主力推荐）与 **GitHub 仓库直连**（默认零配置）承担核心包分发与传递依赖解析，辅以 **旧版 Asset Library** 覆盖存量 4.x 插件，并通过静态索引中的桥接条目承接新版 Asset Store 资产。

### 四大注册表适配器能力总览

| 注册表适配器 | `source` 值 | 协议与基准端点 | 元数据与传递依赖能力 | Godot 4.7.2 阶段定位 |
| :--- | :--- | :--- | :--- | :--- |
| **GitHub 静态 JSON 索引** | `registry` | HTTPS 拉取 GitHub Raw / Pages 托管的 JSON 索引 | 完整支持多版本 SemVer 列表、SHA-256 摘要、`dependencies` 与 Asset Store 桥接 | **主力推荐模式**（单次或极少次静态请求完成整棵依赖树求解，适合团队私服与社区源） |
| **GitHub 仓库直连** | `github` | GitHub Releases / Tags API + Raw `godot.json` + Release Asset / Tag Archive ZIP | 可通过 Raw 地址预读包内 `godot.json` 解析传递依赖与 `godot_version` | **默认零配置模式**（直接引用 `owner/repo`，适合快速接入开源插件） |
| **旧版官方 Asset Library** | `assetlib` | `https://godotengine.org/asset-library/api` | 提供公开 JSON REST API，但无传递依赖声明机制 | **存量兼容模式**（已趋于只读且缺乏 4.7 新包，用于补充 4.x 存量插件） |
| **新版官方 Asset Store** | `asset_store` | `https://store.godotengine.org/api/v1`（Beta） | 支持单包 1 GB、多版本、变更日志与 Godot 版本范围，但无包间依赖字段 | **实验预留模式**（当前缺公开 JSON API 规范且存在 500 故障记录，经由静态索引桥接过渡） |

---

## 2. `RegistryAdapter` 统一 GDScript 契约

为解耦依赖求解器与不同后端协议，`gdpm` 定义统一的 `RegistryAdapter` 抽象基类（逻辑契约，`RefCounted` 派生），按依赖项的 `source` 自动路由至对应实现。

### 2.1 核心方法接口契约 `[已确认规范]`

| 方法签名 | 异步 | 职责与契约 |
| :--- | :---: | :--- |
| `get_adapter_id() -> String` | 否 | 返回适配器唯一标识（`registry`、`github`、`assetlib`、`asset_store`）。 |
| `get_capabilities() -> Dictionary` | 否 | 声明能力标志：`supports_semver_list`、`supports_transitive_deps`、`supports_search`、`supports_sha256`、`experimental`。 |
| `list_versions(pkg_spec: Dictionary, ctx: ResolveContext) -> AdapterResult` | 是 | 返回目标包的所有可用版本列表（含 SemVer、`godot_version`、`yanked` 标记），用于求解器初步筛选。 |
| `fetch_version_manifest(pkg_spec: Dictionary, version: String, ctx: ResolveContext) -> AdapterResult` | 是 | 返回指定版本的依赖清单视图（`dependencies`、`godot_version`、`bin`、`requires_editor`、`executable_paths`）。静态索引适配器可直接命中内存索引零额外请求。 |
| `resolve_download(pkg_spec: Dictionary, version: String, ctx: ResolveContext) -> AdapterResult` | 是 | 解析最终归档下载地址、已知 `archive_sha256`（如有）、`strip_single_root` 与 `subfolder` 提取规则及溯源字段 `resolved_from`。 |
| `search(query: String, filters: Dictionary, ctx: ResolveContext) -> AdapterResult` | 是 | 可选搜索接口，供编辑器内置插件浏览面板与 CLI 搜索命令调用（按 `godot_version` 过滤）。 |

### 2.2 统一返回模型与错误码 `[已确认规范]`

所有异步方法统一返回结构化的 `AdapterResult`（`ok: bool`, `data: Variant`, `error: AdapterError`, `from_cache: bool`），屏蔽不同后端的 HTTP/JSON 差异：

- **`PackageVersionMeta`（`list_versions` 元素）**：
  - `version: String`（规范 SemVer）
  - `godot_version: String`（引擎兼容区间）
  - `yanked: bool`（已撤回版本默认不可新选，但已锁定项目可给出警告后继续还原）
  - `prerelease: bool`
- **`DownloadSpec`（`resolve_download` 返回）**：
  - `url: String`（不含凭据的规范下载 URL）
  - `archive_sha256: String`（已知摘要；若上游不提供则为空字符串，由下载完成后写入 `godot-lock.json` 首次锁定）
  - `strip_single_root: bool`
  - `subfolder: String`
  - `resolved_from: Dictionary`（如 `{"repo": "...", "tag": "v3.4.2", "commit_sha": "..."}`）
- **统一错误码枚举（`AdapterError.code`，对齐 [模块接口契约](./module-contracts.md) §1.2）**：
  - `ERR_REGISTRY_NOT_FOUND`：包名、仓库或版本不存在（404）
  - `ERR_AUTH_REQUIRED`：私有源缺少有效 Token 或权限不足（401 / 403 非限流）
  - `ERR_RATE_LIMITED`：触发上游速率限制（403 RateLimit / 429），附带 `retry_after_sec` 与 `reset_epoch`
  - `ERR_UPSTREAM_5XX`：上游服务异常（如新商店 `/api/v1` 返回 500）
  - `ERR_NETWORK_TIMEOUT`：连接/读取超时或 TLS 校验失败
  - `ERR_SCHEMA_INVALID`：响应非合法 JSON（例如 HTML 登录页或 HTMX 片段）或缺少必要字段
  - `ERR_UNSUPPORTED_OPERATION`：适配器不支持该能力（如旧版 AssetLib 的传递依赖或实验适配器未开启）

### 2.3 缓存钩子（Caching Hooks）`[已确认规范]`

所有适配器共用内核 `HttpCacheLayer`，遵循两级缓存策略：

1. **进程/会话内存缓存与在途请求合并（Singleflight）**：单次 `install` / `update` 求解回溯期间，对同一 `(adapter_id, cache_key)` 的并发元数据查询自动合并至同一个在途请求，零重复网络往返。
2. **磁盘条件请求缓存 + 二进制镜像加速（`.godot_pm/cache/registry/`）**：
   - 目录内自动放置 `.gdignore` 屏蔽编辑器扫描。
   - 按 `SHA-256(normalized_url)` 存储原始 JSON 正文与校验头（`etag`、`last_modified`、`fetched_at`、`ttl_sec`），同时为静态索引等大 JSON 维护同级 `*.bin` 二进制缓存镜像（使用 `FileAccess.store_var(..., false)` / `get_var(false)`，**强制 `allow_objects = false`**，加载速度较 `JSON.parse_string()` 快 10x–30x，版本或源 SHA-256 不匹配时自动从 JSON 重建）。
   - 再次请求时自动附加 `If-None-Match` / `If-Modified-Since`；收到 `304 Not Modified` 时直接复用本地缓存，且在 GitHub API 中**不计入每小时限流配额**。
   - 支持 `--offline` 模式（仅读取本地缓存与 CAS，不触发任何外网请求）与 `--refresh` 模式（强制跳过 TTL 重新协商）。

---

## 3. 四大注册表适配器详细设计

### 3.1 GitHub 静态 JSON 索引适配器（`source: "registry"`，主力推荐）

> **补全 RFC-01**：本节定义完整的静态索引 `index.json` 与分片包元数据 `packages/<name>.json` JSON Schema `[已确认规范]`，满足“单次或极少次静态 HTTPS GET 获取多版本 SemVer、SHA-256 与传递依赖，并支持桥接官方 Asset Store 条目”的核心要求 `[基线]`。

#### 索引布局模式

静态索引托管于任意 GitHub 仓库的 Raw 地址、GitHub Pages 或企业内部静态 HTTPS 服务器，支持两种平滑演进的布局：

1. **单文件内联模式（`layout: "inline"`）**：适用于中小型团队或精选社区源（`< 200` 个包），客户端一次 HTTPS GET 拉取 `index.json` 即可在本地完成整棵依赖树求解，零额外往返。
2. **分片索引模式（`layout: "sharded"`）**：适用于大型公共源，`index.json` 仅保存轻量目录清单与分片路径模板，求解器仅按需并发拉取涉及到的 `packages/<pkg_id>.json`。

#### 根索引 `index.json` Schema 示例 `[已确认规范]`

<!-- gdpm:schema=registry-index -->

```json
{
  "index_version": 1,
  "name": "org-gdpm-registry",
  "generated_at": "2026-10-05T08:00:00Z",
  "layout": "sharded",
  "packages_path_template": "packages/{name}.json",
  "packages": {
    "ai_core": {
      "latest": "1.2.4",
      "description": "Behavior tree and utility AI toolkit for Godot 4.7+",
      "godot_versions": ">=4.7.0 <5.0.0",
      "tags": ["ai", "gameplay"]
    },
    "terrain3d": {
      "latest": "1.0.2",
      "description": "Bridged entry for Godot Asset Store terrain plugin",
      "godot_versions": ">=4.7.0 <5.0.0",
      "bridge_source": "asset_store",
      "tags": ["3d", "terrain"]
    }
  }
}
```

> 当 `layout` 为 `"inline"` 时，根索引可直接内联 `"package_details": { "<name>": { ... } }`（与下方分片文件结构完全一致），客户端单次请求即可获得全部版本与依赖图。

#### 分片包元数据 `packages/<name>.json` Schema 示例（含 Asset Store 桥接）`[已确认规范]`

<!-- gdpm:schema=registry-package -->

```json
{
  "schema_version": 1,
  "name": "ai_core",
  "homepage": "https://github.com/org/ai-core",
  "license": "MIT",
  "versions": {
    "1.2.4": {
      "godot_version": ">=4.7.0 <5.0.0",
      "download_url": "https://github.com/org/ai-core/releases/download/v1.2.4/ai_core-1.2.4.zip",
      "archive_sha256": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "strip_single_root": true,
      "subfolder": "addons/ai_core",
      "dependencies": {
        "shared_math": "^2.0.0"
      },
      "bin": {},
      "requires_editor": false,
      "executable_paths": [],
      "yanked": false
    }
  }
}
```

**新版官方 Asset Store 桥接条目示例**（在官方稳定 JSON API 发布前的标准过渡方案 `[基线]`）：

<!-- gdpm:schema=registry-package -->

```json
{
  "schema_version": 1,
  "name": "terrain3d",
  "bridge": {
    "type": "asset_store",
    "store_url": "https://store.godotengine.org/asset/tokisan/terrain3d/",
    "publisher": "tokisan",
    "slug": "terrain3d"
  },
  "versions": {
    "1.0.2": {
      "godot_version": ">=4.7.0 <5.0.0",
      "download_url": "https://github.com/TokisanGames/Terrain3D/releases/download/v1.0.2/terrain3d-1.0.2.zip",
      "archive_sha256": "8f434346648f6b96df89dda901c5176b10a6d83961dd3c1ac88b59b2dc327aa4",
      "strip_single_root": true,
      "subfolder": "addons/terrain_3d",
      "dependencies": {},
      "requires_editor": false,
      "executable_paths": [
        "bin/libterrain.linux.template_release.x86_64.so"
      ],
      "yanked": false
    }
  }
}
```

#### 索引仓库维护自动化建议 `[已确认规范]`

团队或社区维护索引仓库时，可通过 GitHub Actions 在插件发布新 Release 时自动拉取归档、计算 SHA-256、提取并校验其 `godot.json`、生成分片 JSON 与根 `index.json` 并推送至 `main` 分支或 GitHub Pages，无需自建数据库或后端服务。

#### 官方社区静态索引与默认源覆盖 `[已确认规范]`

`gdpm` 默认对接精选社区静态索引 `https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json`（`layout: "inline"`，同时收录并桥接官方 `asset_store` 与旧版 `assetlib` 高质量插件，全量含 `archive_sha256`、`subfolder`、`godot_version` 与 `tags`）。

- `gdpm init` 默认在 `godot.json` 写入 `registries.default`；传递 `--no-default-registry` 可生成空 `registries: {}`。
- 只读 `gdpm search` 在当前目录缺少 `godot.json` 或未配置 `registries.default` 时回退查询默认源；`install` / `plan` / `update` 仍严格遵循 `godot.json` 显式声明的 `registries`。
- 企业内网或自定义镜像可通过环境变量 `GDPM_DEFAULT_REGISTRY` 或 `.gdpmrc` 中 `[registry "default"]` 的 `url = "..."` 覆盖默认源。
- 仓库提供独立的定时巡检工作流 `.github/workflows/registry-smoke.yml`（调用 `scripts/check_live_registry.py`），不阻塞离线确定性 PR CI。

---

### 3.2 GitHub 仓库直连适配器（`source: "github"`，默认零配置）

面向零基础设施接入场景 `[基线]`，用户在 `godot.json` 中只需声明 `"source": "github", "repo": "owner/repo", "version": "^3.4.0"` 即可完成解析与安装：

1. **Releases / Tags 版本枚举与分页上限**：
   - 优先请求 `GET https://api.github.com/repos/{owner}/{repo}/releases?per_page=100`（携带 `ETag` 缓存），过滤 `draft: true` 的草稿发布；若响应包含 `Link` 翻页头且尚未命中满足约束的候选版本，按需继续翻页（默认上限 **5 页 / 500 条**防限流耗尽）。
   - 若约束为精确版本（如 `1.2.3`）且首页未命中，直接探测 `GET /repos/{owner}/{repo}/releases/tags/v{ver}` 与 `tags/{ver}` 快速定位。
   - 若仓库未创建 GitHub Releases，则回退请求 `GET https://api.github.com/repos/{owner}/{repo}/tags?per_page=100`。
   - 对 `tag_name` 执行 SemVer 规范化提取（自动剥离前导 `v`，如 `v3.4.2` -> `3.4.2`；非 SemVer 标签默认忽略），并记录 Tag 指向的 `commit_sha` 写入锁文件 `resolved_from`。
2. **Raw `godot.json` 预读（避免下载完整 ZIP 即可求解传递依赖）**：
   - 对通过范围初筛的候选 Tag，优先发起轻量 `GET` 读取：
     1. `https://raw.githubusercontent.com/{owner}/{repo}/{tag}/godot.json`
     2. 若 `subfolder` 非空且根目录无清单，则尝试 `https://raw.githubusercontent.com/{owner}/{repo}/{tag}/{subfolder}/godot.json`
   - 若两者均返回 `404`，将目标视作传统无传递依赖的 Godot 插件（`dependencies: {}`），继续尝试读取 `plugin.cfg` 以做基础健康校验，兼容现有大量未接入 `gdpm` 的开源仓库。
3. **归档下载源选择优先级与 Tag Archive 漂移防护**：
   - **强烈优先 Release Asset**：若对应 Release 附带了 `.zip` 附件（优先匹配含包名或 `gdpm` 标识的资产，跳过源码 tarball），优先下载该不可变预打包资产——此类包通常已由作者经 `gdpm pack` 附带 `.uid`/`.import` 文件或预编译的 GDExtension 动态库。
   - **回退 Tag Archive ZIP 与重压缩漂移双层判定**：无合适附件时，回退使用 GitHub 官方 Tag 归档地址 `https://github.com/{owner}/{repo}/archive/refs/tags/{tag}.zip`（私有仓库通过 API zipball 端点下载）。由于 GitHub 不保证动态生成的源码归档在压缩器升级后长期逐字节不变，当 Tag Archive 的 `archive_sha256` 与锁文件失配时，内核按以下双层规则判定：
     1. 校验上游 `commit_sha` 是否一致，并在沙箱解压后逐文件校验 `godot-lock.json` 中记录的**全量文件级 SHA-256**；
     2. 若所有文件内容 100% 字节一致，则判定为上游归档重压缩漂移，输出明确 `WARN` 提示刷新锁文件并允许本次构建通过；若任意文件字节不符或文件列表变化，则判定为供应链篡改，立即中止并返回退出码 `5`。
4. **包裹目录剥离规则**：
   - GitHub Tag Archive 解压后默认包含一层 `{repo}-{tag}/` 包裹目录。解压器遵循 Godot 4.7.2 `editor_asset_installer.cpp` 中 `open_asset(file, true)` 的逻辑 `[基线]`：当 `strip_single_root: true` 且归档顶层仅含单一目录时，自动剥离该顶层目录，再依据 `subfolder`（如 `addons/dialogue_manager`）提取目标子树并写入同卷 CAS。

---

### 3.3 旧版官方 Asset Library 适配器（`source: "assetlib"`，存量兼容）

面向尚未迁移至新商店的 Godot 4.x 存量插件 `[基线]`：

- **基准端点**：`https://godotengine.org/asset-library/api`
  - 检索列表：`GET /asset?filter=<query>&godot_version=4.7`
  - 资产详情：`GET /asset/{asset_id}`
- **字段映射**：
  - `version_string` -> 尝试按 SemVer 解析；若作者填写了非标准版本字符串（如 `1.2` 或 `2026.03`），规范化为 `1.2.0` 或仅允许精确匹配并在控制台打印兼容性提示。
  - `download_url` -> 直接作为归档下载地址（通常指向 GitHub commit/tag ZIP，默认启用 `strip_single_root: true`）。
  - `godot_version` -> 映射为兼容引擎版本提示。
- **能力边界**：
  - 旧版 API **不支持传递依赖声明**，`dependencies` 固定为空（若下载解压后发现包内实际附带了 `godot.json`，可在安装前向用户提示并二次确认是否解析其子依赖）。
  - 旧版库已趋于只读且缺乏 Godot 4.7 专属新包，仅作为兼容兜底源，不作为新建项目的默认主力源。

---

### 3.4 新版官方 Asset Store 适配器（`source: "asset_store"`，实验预留）

面向官方新一代商店 `https://store.godotengine.org/api/v1` `[基线]`：

- **现状与已确认限制**：
  1. 仍处于 **Beta** 阶段，尚未提供公开稳定的 JSON REST API 规范。
  2. 认证体系使用 **Keycloak OIDC**，前端页面由 **HTMX 服务端渲染**（现有外部集成如 `godot-store-mcp` 只能依赖浏览器自动化或 HTML 抓取，不适合作为包管理器稳定内核协议）。
  3. 数据模型目前支持单包最大 1 GB、多版本发布、变更日志与最低/最高 Godot 版本范围，但**尚无包间依赖（inter-package dependencies）Schema**。
  4. Godot 4.7.2 桌面端与 Steam 版均已有社区复现并确认访问 `https://store.godotengine.org/api/v1` 返回 `Request failed, return code: 500` 的记录。
- **当前行为与安全降级**：
  - 默认处于 **disabled / experimental** 状态。直接引用 `source: "asset_store"` 且未显式开启实验开关时，提示用户改用 GitHub 静态索引中的 `bridge` 条目或 `source: "github"`。
  - 开启实验探测后，若收到 `500` 或非 `application/json` 响应（如 HTML / HTMX 片段），统一映射为 `ERR_UPSTREAM_5XX` / `ERR_SCHEMA_INVALID`，绝不崩溃或解析非法内容，并给出降级指引。
- **未来平滑升级路径**：
  - 保持 `RegistryAdapter` 统一抽象与 `bridge.store_url` 元数据对齐；待 Godot 官方正式发布稳定的 Asset Store v1 JSON OpenAPI 文档（及未来的包间依赖字段）后，仅需补全 `AssetStoreAdapter` 内部解析实现即可无缝启用原生拉取，无需修改项目清单或锁文件格式。

---

## 4. 认证、限流与网络可靠性（补全 Spec Gap #3）

> **规范边界说明**：本节针对 RFC-03 定稿认证凭据、跨域名重定向剥离、私有仓库 SSH 回退、HTTP 缓存限流、重试退避与 Godot 4.7.2 `HTTPRequest` 工程约束 `[已确认规范]`，同时遵循 `mbedTLS` 修复（GH-121759）、`DirAccess.create_temp` 修复（GH-121315）及按需调用系统 SSH Git 的基线原则 `[基线]`。

### 4.1 认证凭据分层与 `.gdpmrc` 规范 `[已确认规范]`

凭据按以下优先级解析，**严禁将任何 Token 写入 `godot.json` 或 `godot-lock.json`**：

1. **环境变量（最高优先级，CI/CD 首选）**：
   - `GITHUB_TOKEN`（或 `GH_TOKEN`）：用于 GitHub API、私有 GitHub 仓库 Release Asset 与 Raw 清单访问。
   - `GDPM_TOKEN_<UPPER_ALIAS>`：用于 `godot.json` 中命名注册表私服的 Bearer Token（例如 `registries.corp` 对应 `GDPM_TOKEN_CORP`）。
2. **项目本地 `.gdpmrc`（必须加入 `.gitignore`）**：适用于项目级私有源覆盖。
3. **用户全局 `~/.gdpmrc`**（Windows 为 `%USERPROFILE%\.gdpmrc`）：适用于开发者本机跨项目复用凭据，文件权限建议限制为仅当前用户可读（POSIX `0600`）。

**`.gdpmrc` 示例（INI / ConfigFile 风格，可直接用 Godot 原生 `ConfigFile` 解析）**：

```ini
[auth]
github_token="ghp_xxxxxxxxxxxxxxxxxxxx"

[registry "corp"]
token="gdpm_corp_secret_token"
ca_bundle="/etc/ssl/certs/corp-root-ca.pem"

[mirrors]
; 企业内网镜像前缀重写：不改写已提交的 godot.json / godot-lock.json，仍强制校验原始 archive_sha256 与文件级 SHA-256
https://github.com/="https://artifacts.corp.internal/github-mirror/"
https://raw.githubusercontent.com/="https://artifacts.corp.internal/github-raw/"

[network]
max_concurrency=4
request_timeout_sec=30
max_retries=3
```

**企业气隙 / 离线内网（Air-Gapped）与镜像透明重写规则**：

- **`[mirrors]` 零侵入重写**：当团队处于受控企业内网或镜像加速环境时，可在 `.gdpmrc` 的 `[mirrors]` 中配置 URL 前缀映射；内核仅在发起实际 HTTPS 请求时替换下载端点，**绝不改写 `godot.json` 与 `godot-lock.json` 中提交的规范上游 URL**，且仍强制执行 100% 一致的 `archive_sha256` 与文件级 `files.*.sha256` 校验（零安全降级）。
- **完全离线气隙 CI 工作流**：预先将离线构建好的同卷 CAS 存储卷同步至内网只读介质后，CI 执行 `gdpm ci-install --offline --store-dir <preseeded_cas>`，全程零外网请求即可完成 100% 字节级一致的依赖还原与校验。

**凭据安全脱敏规则**：

- 所有日志输出、报错栈与诊断报告在打印前必须脱敏 `Authorization`、`Cookie` 请求头及 URL 查询参数中的敏感字段。
- `godot-lock.json` 中记录的 `download.url` 严禁包含签名临时令牌或 Basic Auth 凭据。

### 4.2 私有仓库访问与 SSH Git 回退规则

1. **默认优先 HTTPS + Token（纯引擎原生路径）**：
   - 对托管在私有 GitHub / GitHub Enterprise 仓库的包，携带 `Authorization: Bearer <GITHUB_TOKEN>` 与 `Accept: application/vnd.github+json` 通过内置 `HTTPRequest` 访问 Releases API 与归档下载（下载私有 Release Asset 时设置 `Accept: application/octet-stream`）。
   - **强制手动重定向与凭据剥离**：所有携带 `Authorization` 头的 `HTTPRequest` 必须显式设置 `max_redirects = 0`，由内核手动解析 `301/302/307/308` 响应的 `Location` 头（上限 5 跳）；一旦目标 Host 与原请求 Host 不同（例如重定向至 AWS S3 / 对象存储 CDN 预签名地址），**必须彻底剥离 `Authorization` 与 `Cookie` 请求头**后再发起二次请求，既防止 Token 泄露给第三方域名，也避免对象存储因收到多余 `Authorization` 头返回 `400 Bad Request`。
2. **按需 SSH Git 回退（企业内网无 HTTPS Token 场景）** `[基线]`：
   - 仅当仓库显式声明 SSH 地址（如 `git@git.corp.internal:team/pkg.git`）或用户配置 `prefer_ssh = true` 且 HTTPS Token 不可用时，按需调用本机 `git` 可执行文件：
     - 使用 `git ls-remote --tags --refs <ssh_url>` 枚举版本标签；
     - 使用 `git archive --format=zip --remote=<ssh_url> <tag>`（若服务端不支持 `git archive --remote`，则降级为临时目录浅克隆 `git clone --depth 1 --branch <tag>` 并移除 `.git` 后打包校验）；
     - 获取到的归档与文件仍统一进入 `gdpm` 的归档级与文件级 SHA-256 CAS 校验与物化流水线。

### 4.3 速率限制、HTTP 缓存与指数退避重试 `[已确认规范]`

| 机制 | 具体策略 |
| :--- | :--- |
| **条件请求缓存** | 所有元数据请求（索引、Releases/Tags、Raw `godot.json`）记录 `ETag` 与 `Last-Modified`，复查时携带 `If-None-Match` / `If-Modified-Since`；GitHub 返回 `304` 不扣减 API 限额。 |
| **限流感知与引导** | 解析 `X-RateLimit-Remaining`、`X-RateLimit-Reset` 与 `Retry-After`。未认证 GitHub API 仅 60 次/小时，一旦触发限流（`Remaining == 0`），立即提示具体恢复时间，并引导配置 `GITHUB_TOKEN`（提升至 5,000 次/小时）或切换为静态 JSON 索引源。 |
| **指数退避重试** | 对 `429`、`500`、`502`、`503`、`504` 及瞬时网络超时执行最多 `3` 次重试，等待间隔为 `1s -> 2s -> 4s` 叠加 `±20%` 随机抖动；若响应包含 `Retry-After` 且不超过上限（默认 `30s`），优先按其等待；超过上限则快速失败避免 CI 卡死。 |
| **非重试快速失败** | 对 `400`、`401`、`403`（非限流）、`404` 及 SHA-256 校验不匹配不重试，立即返回明确错误码与修复指引。 |

### 4.4 Godot 4.7.2 `HTTPRequest` 与 TLS 工程约束 `[基线]`

`gdpm` 完全依托 Godot 4.7.2 内置网络栈，必须遵循以下引擎级约束：

1. **利用 4.7.2 底层修复**：
   - Godot 4.7.2 修复了 `mbedTLS` 熵源获取问题（**GH-121759**），使内置 `HTTPRequest` + `TLSOptions` 在跨平台 HTTPS 下载中稳定可靠。
   - Godot 4.7.2 修复了 `DirAccess::create_temp` 在空前缀参数下的失败问题（**GH-121315**），桌面端下载归档统一落盘至 `DirAccess.create_temp("gdpm_", true)`（显式传 `keep = true` 防止引用释放提前删目录）；在 Android 编辑器等非桌面平台（未实现 `create_temp`）则自动回退至 `user://.gdpm_tmp/`。
2. **强制节点参数配置**：
   - `accept_gzip = true`：降低 JSON 索引与 API 元数据传输体积。
   - `use_threads = true`：防止大文件下载或 TLS 握手阻塞编辑器主线程 UI。
   - `max_redirects = 0`（鉴权请求强制）：由内核手动处理重定向并在跨 Host 时剥离 `Authorization`/`Cookie` 头。
   - `timeout = 30.0`（可由 `.gdpmrc` 覆盖）：防止半开连接永久挂起。
   - `set_tls_options(TLSOptions.client(trusted_ca))`：默认强制校验系统根证书；企业内网自签证书需在 `.gdpmrc` 显式提供 `ca_bundle`，**严禁默认使用 `TLSOptions.client_unsafe()`**。
3. **流式落盘、单趟哈希与并发池管理**：
   - 元数据 JSON 请求保留内存读取并设置 `body_size_limit`（如 `16 MiB`）防异常大响应导致 OOM。
   - ZIP 归档下载必须设置 `download_file` 直接流式写入临时目录，不经由 `PackedByteArray` 全量驻留内存（兼容未来单包可达数百 MB 乃至 1 GB 的大型美术/GDExtension 插件）。
   - 由于单个 `HTTPRequest` 节点同时仅能处理一个请求，纯 GDScript 内核维护**双队列分离的 `HTTPRequest` 并发池**（默认总上限 `8`：轻量元数据队列与大归档流式下载队列隔离，可由 `.gdpmrc` 覆盖），避免大型美术包下载阻塞轻量 JSON 索引与依赖元数据抓取。
   - **C++20 原生核心（`libgdpm_core`）传输加速**：采用 HTTP/2 同 Host 多路复用与 TLS Session Resumption；流式下载回调落盘时同步喂入硬件加速 `SHA256_Update()`（单趟完成下载+归档哈希）；对支持 `Accept-Ranges: bytes`（返回 `206 Partial Content`）的远程 ZIP 归档，求解阶段可仅拉取尾部 64 KB 中央目录与 `godot.json` 单条目实现极速预读（收到 `200 OK` 时直接复用完整流）。**Split-View 防护**：正式下载完整 ZIP 并解压后，必须将包内实际 `godot.json` 摘要与预读阶段缓存的 `godot.json` 二次比对，不一致则按 `ERR_HASH_MISMATCH`（退出码 `5`）立即中止，且正式物化前绝不跳过完整 SHA-256 校验。

---

## 5. 多注册表路由、缓存与降级流程

```mermaid
flowchart TD
    Req["求解器请求包元数据或下载信息"] --> Route{"按依赖 source 路由适配器"}

    Route -- "registry" --> StaticCache["检查本地 ETag 缓存 (.godot_pm/cache/registry/)"]
    StaticCache --> StaticFetch["HTTPS GET 静态 index.json 或分片 packages/name.json"]
    StaticFetch --> BridgeCheck{"是否为 Asset Store 桥接条目"}
    BridgeCheck -- "是" --> BridgeMeta["读取桥接补充的依赖列表与 SHA-256"]
    BridgeCheck -- "否" --> StaticMeta["解析 SemVer 列表与传递依赖"]
    BridgeMeta --> DownloadPool
    StaticMeta --> DownloadPool

    Route -- "github" --> AuthCheck["加载 GITHUB_TOKEN 或 .gdpmrc 凭据"]
    AuthCheck --> GhApi["查询 Releases API (携带 If-None-Match) 或回退 Tags API"]
    GhApi --> RateCheck{"是否命中 429 或限流"}
    RateCheck -- "是" --> Backoff["指数退避或提示配置 Token 与静态索引"]
    RateCheck -- "否" --> RawManifest["预读 Raw godot.json (404 降级为无子依赖)"]
    RawManifest --> AssetPick["优先 Release Asset ZIP 否则回退 Tag Archive ZIP"]
    AssetPick --> DownloadPool

    Route -- "assetlib" --> LegacyApi["GET godotengine.org/asset-library/api"]
    LegacyApi --> LegacyMap["映射版本与 download_url (无传递依赖)"]
    LegacyMap --> DownloadPool

    Route -- "asset_store" --> ExpFlag{"是否开启实验标志"}
    ExpFlag -- "否" --> SuggestBridge["中止并建议使用静态索引桥接或 github 源"]
    ExpFlag -- "是" --> StoreProbe["探测 store.godotengine.org/api/v1"]
    StoreProbe --> StoreOk{"是否返回合法 JSON 且非 500"}
    StoreOk -- "否" --> SuggestBridge
    StoreOk -- "是" --> DownloadPool

    DownloadPool["HTTPRequest 并发池流式落盘至临时目录 (TLSOptions + SHA-256 校验)"] --> CasIngest["剥离包裹目录与 subfolder 后入库同卷 CAS"]
```

---

## 6. 已确认设计决策汇总

以下原待确认项均已评审拍板（详见 [安全边界与路线图](./security-and-roadmap.md) §4）：

1. **静态索引布局（RFC-01）**：同步支持单文件 `inline` 与分片 `sharded` 两种布局，由根 `index.json` 的 `layout` 字段自动分派。
2. **`.gdpmrc` 格式与重定向保护（RFC-03）**：采用 Godot 原生 `ConfigFile`（INI 格式）零依赖解析；鉴权下载强制 `max_redirects = 0` 手动剥离跨域名 `Authorization` 头。
3. **私有仓库 SSH 回退时机（RFC-03）**：Phase 1 先完整打通 HTTPS + `GITHUB_TOKEN`，私有 SSH `git` 回退按需安排在 Phase 2 后期/Phase 3。
