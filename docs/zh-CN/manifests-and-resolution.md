# 清单规范、确定性锁文件与扁平化依赖解析

<!-- gdpm:i18n canonical=docs/manifests-and-resolution.md sha256=12ae74c127afec33 -->

> **文档状态**：已落地并经 `T1–T93` 自动化门禁持续验证（权威 Schema 见 `schemas/v1/`）。 · [English](../manifests-and-resolution.md)
> **目标引擎**：Godot 4.7.2（一核十一端：C++20 原生内核 + 纯 GDScript 兜底）
> **图例约定**：本文明确区分 **`[基线]`**（源自方案参考规格的核心约定）与 **`[已确认规范]`**（补全 RFC-01 Schema 与求解器细化并完成评审定稿的工程规范）。

相关文档：[项目总览](../../README.zh-CN.md) · [文档中心](./README.md) · [总体架构](./architecture.md) · [JSON Schema 规范](./json-schema.md) · [存储与链接引擎](./storage-and-linking.md) · [多注册表适配器](./registries.md) · [`gdx` 临时执行器](./gdx-runner.md) · [CLI 与 CI/CD 规范](./cli-and-ci.md) · [安全边界与路线图](./security-and-roadmap.md)

---

## 1. 清单文件 `godot.json` 规范

`godot.json` 对标 npm 的 `package.json` 与 `GodotEnv` 的 `addons.json` `[基线]`，用于统一描述 **游戏业务项目** 与 **插件 / CLI 工具包** 的元数据、引擎兼容性、依赖声明、注册表路由、存储物化策略与受限权限白名单。

- **业务项目根目录**：将 `godot.json` 与 `godot-lock.json` 提交至 Git，同时将受管第三方 `res://addons/<pkg>/` 与 `.godot_pm/` 排除出版本控制（详见 [CLI 与 CI/CD 规范](./cli-and-ci.md)）。
- **插件 / 工具包根目录**：与 Godot 原生 `plugin.cfg` 共存，补充依赖版本约束、可执行工具入口（`bin`）与原生二进制权限白名单（`executable_paths`）。

### 1.1 业务项目 `godot.json` 完整示例

<!-- gdpm:schema=godot -->

```json
{
  "$schema": "./.godot_pm/schemas/godot.schema.json",
  "name": "my-godot-game",
  "version": "1.0.0",
  "godot_version": ">=4.7.0 <5.0.0",
  "install_root": "res://addons",
  "cache_dir": ".godot_pm/cache",
  "store_dir": "",
  "import_method": "auto",
  "registries": {
    "default": "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json",
    "assetlib": "https://godotengine.org/asset-library/api"
  },
  "dependencies": {
    "dialogue_manager": {
      "source": "github",
      "repo": "nathanhoad/godot_dialogue_manager",
      "version": "^3.4.0",
      "subfolder": "addons/dialogue_manager",
      "auto_enable": false
    },
    "ai_core": {
      "source": "registry",
      "version": "~1.2.0"
    },
    "my_local_kit": {
      "source": "local",
      "path": "../my_local_kit",
      "link": true
    }
  },
  "overrides": {
    "shared_math": "2.1.0"
  }
}
```

### 1.2 插件与 CLI 工具包 `godot.json` 扩展示例

面向插件作者与一次性开发工具（供 `gdx` / `gdpm exec` / `gdpm dlx` 调用）的包清单，在基础字段之上增加 `bin`、`requires_editor` 与 `executable_paths` `[基线]`：

<!-- gdpm:schema=godot -->

```json
{
  "name": "godot-scene-migrator",
  "version": "1.3.0",
  "godot_version": ">=4.7.0 <5.0.0",
  "dependencies": {
    "scene_ast_utils": {
      "source": "registry",
      "version": "^1.0.0"
    }
  },
  "bin": {
    "scene-migrator": "bin/migrator_cli.gd"
  },
  "requires_editor": false,
  "executable_paths": [
    "bin/linux/helper_tool"
  ]
}
```

### 1.3 顶层字段逐项说明

| 字段名 | 类型 | 必填 | 默认值 | 规范状态 | 说明与约束 |
| :--- | :--- | :---: | :--- | :---: | :--- |
| `$schema` | `string` | 否 | `""` | `[已确认规范]` | 可选的 JSON Schema（Draft 2020-12）引用 URI 或本地路径（如 `./.godot_pm/schemas/godot.schema.json`），供 IDE 实时补全与静态校验使用；**严格排除出 `manifest_hash` 计算**，切换本地/远程路径不触发锁文件漂移（详见 [JSON Schema 规范](./json-schema.md)）。 |
| `name` | `string` | 是 | — | `[基线]` | 项目或包唯一标识。建议使用 `^[a-z0-9][a-z0-9_-]{0,63}$`（纯小写以避免跨平台导出时的 `Case mismatch` 警告，Issue `#119526`）。 |
| `version` | `string` | 是 | — | `[基线]` | 遵循 SemVer 2.0.0 的自身版本号（如 `1.0.0`、`1.3.0-rc.1`）。插件包应与 `plugin.cfg` 中的 `version` 保持一致。 |
| `godot_version` | `string` | 否 | `">=4.7.0 <5.0.0"` | `[基线]` | 兼容的 Godot 引擎 SemVer 区间。求解器会先基于宿主引擎版本（如 `4.7.2`）过滤不兼容候选版本。 |
| `engine_flavor` | `string` | 否 | `"any"` | `[已确认规范]` | 目标引擎构建形态：`"any"`（标准版与 .NET 通用）、`"standard"`（标准 C++/GDScript 版）、`"mono"`（要求 `Godot_mono` / .NET C# 运行时）。求解器在安装前按当前宿主形态过滤不兼容包，避免把纯 C# 插件错装进标准版 Godot。 |
| `runtime` | `string` | 否 | `"gdscript"` | `[已确认规范]` | 包主体实现形态声明：`"gdscript"`、`"csharp"`、`"cpp"`（GDExtension 原生库）、`"wasm"`（含 WebAssembly 模块）或 `"hybrid"`（多语言混合），供审阅视图、导出预检与跨平台二进制矩阵校验使用。 |
| `install_root` | `string` | 否 | `"res://addons"` | `[基线]` | 受管依赖的扁平化安装根目录。仅允许 `res://` 相对路径，禁止包含 `..` 或绝对文件系统路径。 |
| `cache_dir` | `string` | 否 | `".godot_pm/cache"` | `[基线]` | 项目局部缓存目录（元数据缓存、临时下载工作区）。初始化时自动写入空 `.gdignore` 以屏蔽编辑器扫描。 |
| `store_dir` | `string` | 否 | `""` | `[基线]` | 全局内容寻址存储（CAS）路径。留空 `""` 时采用按磁盘卷自动匹配策略（详见 [存储与链接引擎](./storage-and-linking.md)）；显式指定则固定至目标路径（异盘时自动降级为 `copy`）。 |
| `import_method` | `string` | 否 | `"auto"` | `[基线]` | 从 CAS 物化文件到 `install_root` 的策略枚举：`"auto"`（`clone` -> `hardlink` -> `copy`）、`"clone"`、`"hardlink"`、`"copy"`、`"virtual_link"`。 |
| `registries` | `object` | 否 | `{}` | `[基线]` | 命名注册表映射表（`alias -> endpoint URL`）。`"default"` 为 `source: "registry"` 时的默认静态索引地址（`gdpm init` 默认写入社区索引 `https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json`，可用 `--no-default-registry` 置空或经 `GDPM_DEFAULT_REGISTRY` / `.gdpmrc` 覆盖），`"assetlib"` 指向旧版官方 Asset Library API。 |
| `dependencies` | `object` | 否 | `{}` | `[基线]` | 运行时与核心插件依赖字典，键为安装目录名 `<pkg_id>`（安装至 `<install_root>/<pkg_id>/`），值为依赖描述符对象。 |
| `dev_dependencies` | `object` | 否 | `{}` | `[已确认规范]` | 开发期/测试期依赖字典（如 GUT 测试框架、静态检查与迁移工具），结构与 `dependencies` 完全一致；安装时与 `dependencies` 共同参与扁平化求解（杜绝全局 `class_name` 冲突），支持通过 `ci-install --production` 或 `export-prepare` 在发布导出时识别与排除。 |
| `overrides` | `object` | 否 | `{}` | `[基线]` | 冲突裁决表。主项目用于强制指定传递依赖的最终版本或替换来源（见第 4.4 节）。 |
| `bin` | `object` | 否 | `{}` | `[基线]` | 插件/工具作者字段。命令行可执行入口映射（`<cmd_name> -> <relative_path.gd>`），由 `gdx` / `gdpm exec` 解析并调用（详见 [`gdx` 临时执行器](./gdx-runner.md)）。 |
| `requires_editor` | `boolean` | 否 | `false` | `[基线]` | 插件/工具作者字段。声明 `bin` 工具是否依赖 `EditorInterface`（需以短生命周期 `--headless --editor` 启动）。首次远程运行时会向用户显式高亮警示。 |
| `executable_paths` | `string[]` | 否 | `[]` | `[基线]` | 插件/工具作者字段。受限 POSIX 可执行权限白名单（相对包根路径，用于 GDExtension 辅助二进制或平台工具）。`gdpm` 禁止任意 `postinstall` 脚本，仅在用户确认后为列表内文件补全 `+x`。 |
| `resource_pack` | `string` | 否 | `""` | `[已确认规范]` | 工具作者可选字段。声明随包附带的 `.pck` / `.zip` 资源包相对路径，供 `gdx` 运行前校验并在模式二（动态资源包挂载）预检挂载需求（详见 [`gdx` 临时执行器](./gdx-runner.md)）。 |

### 1.4 `dependencies.<pkg_id>` 依赖描述符字段

| 字段名 | 类型 | 适用 `source` | 默认值 | 规范状态 | 说明与约束 |
| :--- | :--- | :--- | :--- | :---: | :--- |
| `source` | `string` | 全部 | `"registry"` | `[基线]` | 依赖来源适配器：`github`、`registry`、`local`、`assetlib`、`asset_store`（最后一项为实验预留）。 |
| `repo` | `string` | `github` | — | `[基线]` | GitHub 仓库标识 `owner/repo`（如 `nathanhoad/godot_dialogue_manager`）。 |
| `registry` | `string` | `registry` | `"default"` | `[已确认规范]` | 指向顶层 `registries` 中的某个命名注册表键名，便于在同项目内混用团队私服与公共社区索引。 |
| `version` | `string` | `github` / `registry` / `assetlib` / `asset_store` | — | `[基线]` | SemVer 2.0.0 版本范围表达式（如 `^3.4.0`、`~1.2.0`、`>=1.0.0 <2.0.0`、`1.5.2`）。`local` 源可省略。 |
| `asset_id` | `string` | `assetlib` | — | `[已确认规范]` | 旧版官方 Asset Library 的数字资源 ID，用于精确锁定避免同名检索歧义。 |
| `store_url` | `string` | `asset_store` | — | `[已确认规范]` | 新版官方 Asset Store 资产页面地址（`https://store.godotengine.org/asset/{publisher}/{slug}/`），现阶段用于桥接登记。 |
| `subfolder` | `string` | 远程归档源 | `""` | `[基线]` | 归档解压并剥离单层包裹目录后，要提取的子目录相对路径（如 `addons/dialogue_manager`）。禁止包含 `..` 或以 `/` 开头。 |
| `exclude` | `string[]` | 远程归档源 | `[]` | `[已确认规范]` | 相对包根路径的排除 glob 列表（如 `["examples/**", "docs/**"]`），用于在物化前过滤不需要的示例或文档目录；与编辑器文件树审阅框的取消勾选联动，同步写入锁文件 `extraction.exclude` 并参与 `manifest_hash` 计算，确保团队与 `ci-install` 结果确定一致。 |
| `auto_enable` | `boolean` | 全部 | `false` | `[基线]` | 安装后是否自动启用编辑器插件。**默认必须为 `false`**，防止恶意 `@tool` 或 `EditorPlugin` 脚本未经审阅即在编辑器进程中执行。 |
| `path` | `string` | `local` | — | `[基线]` | 本地自研插件目录路径（推荐使用相对项目根的相对路径如 `../my_local_kit`，保持团队仓库可移植）。 |
| `link` | `boolean` | `local` | `false` | `[基线]` | 为 `true` 时在本地联调模式下建立目录链接（macOS/Linux 使用 `DirAccess.create_link()` 软链，Windows 使用 `cmd /c mklink /J` 目录联接）；为 `false` 时同步复制。 |

### 1.5 路径与命名安全校验规则

解析 `godot.json` 时必须执行前置静态校验，任一检查不通过立即中止：

1. **包 ID 规范（`<pkg_id>`）与规范目录名校验**：仅允许 `[a-z0-9_-]` 且不得以 `.`、`-` 开头，严禁包含路径分隔符（`/`、`\`）或 `..`；同时校验同一项目中不存在仅大小写不同的包名（避免 macOS/Windows 大小写不敏感文件系统冲突及导出 `Case mismatch` 警告 `#119526`）。此外，由于大量 Godot 插件在代码与 `.tscn` 中硬编码了 `res://addons/<canonical_name>/...`，当 `dependencies` 键名与上游包 `godot.json.name` 或 `subfolder` 末段目录名不一致时，内核默认输出强警告（`--strict` 下报错），禁止无感知静默重命名。
2. **路径沙箱约束**：`subfolder`、`exclude[*]`、`bin.*`、`executable_paths[*]` 与 `resource_pack` 均必须为包内规范化相对路径，不得越出包根目录；`install_root` 必须位于 `res://` 之内。
3. **防依赖混淆（Dependency Confusion Prevention）**：多注册表场景下禁止跨源或跨注册表别名静默回退（如私有源未命中时自动回退公共 `"default"` 源）；任何同名包在两个源之间产生歧义时立即以 `ERR_SOURCE_CONFLICT`（退出码 `3`）中止。
4. **凭据零落地原则**：`registries` 中的 URL 禁止内嵌明文 Token 或账号密码，认证凭据统一通过环境变量或被 Git 忽略的 `.gdpmrc` 注入（详见 [多注册表适配器](./registries.md)）。

---

## 2. 确定性锁文件 `godot-lock.json` 规范（补全 Spec Gap #1）

`godot-lock.json` 记录每次依赖求解后的确定性快照 `[基线]`，确保不同操作系统、不同分支与 CI 流水线安装出**逐字节一致**的依赖内容。

> **规范边界说明**：
>
> - **`[基线]`**：锁文件必须包含精确 SemVer 版本、最终下载归档 URL、归档 SHA-256 摘要、子目录剥离配置、传递依赖关系，以及面向 CAS 校验的文件级完整性摘要索引。
> - **`[已确认规范]`**：下文给出的 `lockfile_version: 1` 完整 JSON 结构、字段命名、`manifest_hash` 漂移检测与 `files`（SHA-256）映射格式已通过 RFC-01 评审定稿。

### 2.1 `godot-lock.json`（`lockfile_version: 1`）完整示例 `[已确认规范]`

<!-- gdpm:schema=lock -->

```json
{
  "gdpm_version": "0.1.0",
  "godot_version_constraint": ">=4.7.0 <5.0.0",
  "lockfile_version": 1,
  "manifest_hash": "sha256:9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
  "packages": {
    "ai_core": {
      "auto_enable": false,
      "bin": {},
      "dependencies": {
        "shared_math": "^2.0.0"
      },
      "download": {
        "archive_sha256": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        "url": "https://github.com/org/ai-core/releases/download/v1.2.4/ai_core-1.2.4.zip"
      },
      "extraction": {
        "exclude": [],
        "executable_paths": [],
        "strip_single_root": true,
        "subfolder": "addons/ai_core"
      },
      "files": {
        "ai_core.gd": {
          "executable": false,
          "sha256": "1111111111111111111111111111111111111111111111111111111111111111",
          "size": 4820
        },
        "ai_core.gd.uid": {
          "executable": false,
          "sha256": "2222222222222222222222222222222222222222222222222222222222222222",
          "size": 31
        },
        "plugin.cfg": {
          "executable": false,
          "sha256": "3333333333333333333333333333333333333333333333333333333333333333",
          "size": 215
        }
      },
      "godot_version": ">=4.7.0 <5.0.0",
      "overridden": false,
      "requires_editor": false,
      "resolved_from": {
        "registry": "default",
        "registry_url": "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json"
      },
      "source": "registry",
      "version": "1.2.4"
    },
    "dialogue_manager": {
      "auto_enable": false,
      "bin": {},
      "dependencies": {},
      "download": {
        "archive_sha256": "2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae",
        "url": "https://github.com/nathanhoad/godot_dialogue_manager/archive/refs/tags/v3.4.2.zip"
      },
      "extraction": {
        "exclude": ["examples/**"],
        "executable_paths": [],
        "strip_single_root": true,
        "subfolder": "addons/dialogue_manager"
      },
      "files": {
        "plugin.cfg": {
          "executable": false,
          "sha256": "4444444444444444444444444444444444444444444444444444444444444444",
          "size": 268
        }
      },
      "godot_version": ">=4.7.0 <5.0.0",
      "overridden": false,
      "requires_editor": false,
      "resolved_from": {
        "repo": "nathanhoad/godot_dialogue_manager",
        "tag": "v3.4.2"
      },
      "source": "github",
      "version": "3.4.2"
    },
    "my_local_kit": {
      "auto_enable": false,
      "dependencies": {},
      "link": true,
      "local_path": "../my_local_kit",
      "source": "local",
      "version": "0.0.0-local"
    },
    "shared_math": {
      "auto_enable": false,
      "bin": {},
      "dependencies": {},
      "download": {
        "archive_sha256": "4e07408562bedb8b60ce05c1decfe3ad16b72230967de01f640b7e4729b49fce",
        "url": "https://github.com/org/shared-math/releases/download/v2.1.0/shared_math-2.1.0.zip"
      },
      "extraction": {
        "exclude": [],
        "executable_paths": [],
        "strip_single_root": true,
        "subfolder": "addons/shared_math"
      },
      "files": {
        "math_ext.gd": {
          "executable": false,
          "sha256": "5555555555555555555555555555555555555555555555555555555555555555",
          "size": 1920
        }
      },
      "godot_version": ">=4.7.0 <5.0.0",
      "overridden": true,
      "requires_editor": false,
      "resolved_from": {
        "registry": "default",
        "registry_url": "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json"
      },
      "source": "registry",
      "version": "2.1.0"
    }
  },
  "root_dependencies": {
    "ai_core": "~1.2.0",
    "dialogue_manager": "^3.4.0",
    "my_local_kit": "local:../my_local_kit"
  }
}
```

### 2.2 锁文件字段规范表

| 字段路径 | 类型 | 说明 |
| :--- | :--- | :--- |
| `lockfile_version` | `integer` | 锁文件格式版本号，固定为 `1`。未来不兼容升级时递增，客户端检测到未知版本拒绝盲目解析并提示升级 `gdpm`。 |
| `gdpm_version` | `string` | 生成该锁文件的 `gdpm` 版本号，仅用于诊断与审计，不触发无意义重装。 |
| `godot_version_constraint` | `string` | 快照生成时项目 `godot.json` 中的 `godot_version` 约束。 |
| `manifest_hash` | `string` | 对 `godot.json` 中影响依赖解析与物化的子集（`godot_version`、`engine_flavor`、`install_root`、`registries`、`dependencies`、`dev_dependencies`、`overrides`，含 `exclude`）规范化序列化后的 SHA-256 摘要，用于快速判断清单与锁文件是否失配。 |
| `root_dependencies` | `object` | 根项目直接依赖的原始约束快照（`pkg_id -> range_or_local_ref`），用于区分直接依赖与传递依赖。 |
| `packages.<pkg_id>` | `object` | 扁平化后的全量已解析依赖表（包含直接依赖与所有传递依赖）。键名即 `res://addons/<pkg_id>/` 目录名。 |
| `packages.<pkg_id>.version` | `string` | 求解后确定的精确 SemVer 版本（不含 `^` / `~` 范围符）。 |
| `packages.<pkg_id>.dev` | `boolean` | 标记该包是否仅被 `dev_dependencies` 引入，供 `ci-install --production` 与导出裁剪判断。 |
| `packages.<pkg_id>.source` | `string` | 来源适配器类型（`registry`、`github`、`assetlib`、`asset_store`、`local`）。 |
| `packages.<pkg_id>.resolved_from` | `object` | 溯源元数据（如 `repo`、`tag`、`commit_sha`、`registry_url`、`asset_id`），用于审计、来源一致性校验与防上游 Tag 漂移。 |
| `packages.<pkg_id>.download` | `object` | 包含精确下载 `url`（无凭据）与归档整体 `archive_sha256`（64 位小写十六进制）。 |
| `packages.<pkg_id>.extraction` | `object` | 解压剥离配置：`strip_single_root`（是否剥离单层包裹目录，参照 `editor_asset_installer.cpp` 的 `open_asset(file, true)`）、`subfolder`、`exclude`（排除 glob 列表）以及受限 `executable_paths` 白名单。 |
| `packages.<pkg_id>.dependencies` | `object` | 该包声明的直接传递依赖（`dep_id -> semver_range`），用于完整还原依赖图与验证冲突。 |
| `packages.<pkg_id>.overridden` | `boolean` | 标记该包最终版本或来源是否由根项目 `overrides` 强制裁决。 |
| `packages.<pkg_id>.files` | `object` | **文件级 CAS 完整性映射表**：键为安装到 `res://addons/<pkg_id>/` 后的相对路径（统一 `/` 分隔符），值包含 `sha256`（64 位小写十六进制，直接复用 Godot 原生 C++ `HashingContext.HASH_SHA256`）、`size`（字节数）与 `executable`（布尔值）。 |

### 2.3 双层完整性校验与 `local` 依赖特例

1. **双层 SHA-256 校验机制**：
   - **传输层（归档级 `archive_sha256`）**：首次下载 ZIP 归档时强制校验 `archive_sha256`，防止上游静默覆盖 GitHub Tag / Release Asset 或中间人篡改 `[基线]`；对于 GitHub 动态 Tag Archive，若遇上游压缩器升级导致的重压缩漂移，结合 `resolved_from.commit_sha` 与全量 `files.*.sha256` 区分漂移告警与内容篡改（详见 [多注册表适配器](./registries.md) §3.2）。
   - **存储物化层（文件级 `files.*.sha256`）**：直接调用 Godot 原生 C++ `HashingContext.HASH_SHA256`（mbedTLS，规避引擎无原生 SHA-512 导致的纯脚本性能瓶颈），在入库同卷 CAS 及物化至 `res://addons/<pkg>/` 时逐文件核对 SHA-256，确保缓存未被意外改写（详见 [存储与链接引擎](./storage-and-linking.md)）。
2. **`source: "local"` 依赖在锁文件与 CI 中的处理** `[已确认规范]`：
   - 仅记录 `local_path`（相对路径）、`link` 标志与包自身声明的传递 `dependencies`，**不记录**本机绝对路径或高频变动的 `files` 哈希表，以免开发者在联调本地插件时产生海量无意义锁文件 Diff。
   - **Monorepo 嵌套 `local` 路径锚定与环检测**：当本地包 A 内部再声明相对路径 `source: "local"` 依赖 B 时，B 的 `path` 必须相对于**声明方 `godot.json` 所在父目录**（而非进程 `cwd` 或根项目目录）解析，并基于规范化绝对路径 `canonical_path` 维护已访问集合，防止本地目录嵌套或软链环引发无限递归。
   - 若本地插件内部声明了远程传递依赖，这些传递依赖仍正常参与扁平化求解并完整锁定在 `packages` 中。
   - **CI 环境约束**：在 Monorepo 内相对路径存在时 `ci-install` 正常物化/链接；若在独立仓库 CI 中 `local_path` 不存在，默认以退出码 `6` 快速失败中止，防止静默缺包。

### 2.4 确定性序列化与跨运行时逐字节一致规范 `[已确认规范]`

为避免多人协作时锁文件产生无序抖动，并保证 C++20 原生内核与纯 GDScript 兜底内核产出**逐字节 100% 一致**的 `godot-lock.json`：

- **Godot 4.x `JSON.parse_string()` 整型强转不变式**：Godot 4.x 的 `JSON.parse_string()` 会将所有 JSON 数值统一解析为 `float`（导致整数 `1` 重序列化时变成 `1.0`），若不处理将直接破坏与 C++20 内核的跨运行时一致性。因此纯 GDScript 内核在反序列化与写出前，必须依据 Schema 对所有整型字段（`lockfile_version`、`size`、`exit_code`、`schema_version`、`duration_ms` 等）执行显式 `int()` 强转。
- **键名全递归字典序排序（RFC 8785 风格）**：C++20 与 GDScript 均按 UTF-8 码点字典序递归排序全部对象键（GDScript 使用 `JSON.stringify(lock_data, "  ", true)` 启用 `sort_keys = true`）。
- **统一编码、空白与换行**：固定 UTF-8 无 BOM、2 空格缩进、统一 LF（`\n`）换行符，并在文件末尾保留单个换行符（与 `.gitattributes` 规范一致）。
- **无波动元数据**：严禁在锁文件中写入 `generated_at` 时间戳或本机绝对路径。
- **CI 严格只读约束**：`ci-install` 模式下先比对 `manifest_hash` 与 `godot.json`；若发现未同步更新锁文件，直接返回非零退出码并中止安装，绝不静默改写 `godot-lock.json`。

---

## 3. 与 Godot 4.7.2 原生元数据的协同规范

### 3.1 `godot.json` 与 `plugin.cfg` 共存分工 `[基线]`

`gdpm` 不替代 Godot 原生插件描述符 `plugin.cfg`，二者按职责清晰分工：

| 维度 | `plugin.cfg`（Godot 原生） | `godot.json`（`gdpm` 清单） |
| :--- | :--- | :--- |
| 消费方 | Godot 编辑器插件系统（`ProjectSettings` / `EditorPlugin`） | `gdpm` 内核与 `gdx` 临时执行器 |
| 核心职责 | 声明编辑器插件显示名、简介、作者、版本与 `EditorPlugin` 入口脚本路径 | 声明引擎版本范围、传递依赖、注册表源、存储策略、`bin` 工具入口、`requires_editor`、`executable_paths` |
| 存在范围 | 仅编辑器插件需要（纯脚本库或独立 CLI 工具可不含 `plugin.cfg`） | 所有接入 `gdpm` 的项目、库、编辑器插件与 `gdx` 工具 |
| 版本同步 | `[plugin]` 段下的 `version="x.y.z"` | 顶层 `"version": "x.y.z"`（`gdpm pack` 校验二者一致，不一致时报错提示） |

### 3.2 `.uid` 与 `.import` 伴生文件治理及 `gdpm pack` 约定 `[基线]`

Godot 4.4 延续至 4.7.2 的 `.uid` 机制要求除二进制资源（`.png`、`.glb` 等的 `.import`）外，脚本与着色器也会在同级目录生成 `.gd.uid` / `.shader.uid` 伴生文件，官方亦明确建议不要将 `.uid` 写入 `.gitignore`。但当业务项目将受管 `res://addons/<pkg>/` 排除在 Git 版本控制之外时，会产生如下工程矛盾：

> 若上游插件包未随分发 ZIP 附带 `.uid` 与 `.import` 文件，则开发者 A 与开发者 B 在各自机器打开项目时，Godot 编辑器会为同一插件脚本生成**不同的随机 UID**；一旦主工程场景（`.tscn`）或资源（`.tres`）中记录了 `uid://` 引用，就会出现跨机器引用失效或反复产生无意义的场景文件修改。

`gdpm` 采用发布侧与消费侧双轨协同机制解决此问题 `[基线]`：

1. **发布侧（`gdpm pack` 规范）**：
   - `gdpm pack` 在打包发布归档前自动扫描插件目录，检查脚本、着色器及二进制资产是否均附带经 Godot 编辑器生成的 `.uid` 与 `.import` 文件。
   - 若检测到缺失，输出明确警告（或通过 `--strict` 阻止打包），建议插件作者先在 Godot 编辑器中完成一次导入后再打包发布，使所有下游项目共享一致的稳定 UID。
   - 同时 `gdpm pack` 排除临时缓存（`.godot/`、`.godot_pm/`）并校验 `godot.json` 与 `plugin.cfg` 版本一致性。
2. **消费侧（确定性 UID 合成 + 隔离重建）**：
   - **确定性 `.uid` 合成（Deterministic UID Synthesis）**：对于未随包附带 `.gd.uid`/`.shader.uid` 的历史 GitHub 仓库，物化落盘后、调用 `EditorFileSystem.scan()` 之前，内核基于 `SHA-256("<pkg_id>/<rel_path>")` 截断为合法 63-bit 正整数（若截断值为 `0` 或 `ResourceUID.INVALID_ID` 则钳位为 `1`）并经 `ResourceUID.id_to_text()` 确定性合成标准 `.uid` 文件写入对应脚本同级目录。该合成文件仅作为当前项目本地伴生文件，**不覆盖上游已提供的 `.uid`、不写回全局 CAS、也不改写 `godot-lock.json` 的 `files` 映射**，从而在不引发锁漂移的前提下让不同机器与 CI 获得 100% 一致的 `uid://`。
   - 二进制资产（`.png`/`.glb` 等）在**当前项目独立的真实目录** `res://addons/<pkg>/` 中经 `EditorFileSystem.scan()` 生成本地 `.import`；得益于文件级 Reflink / Hardlink 物理隔离，多项目互不污染（详见 [存储与链接引擎](./storage-and-linking.md)）。

### 3.3 第三方依赖引用的 `res://` vs `uid://` 最佳实践 `[基线]`

| 引用方式 | 适用场景 | 风险与工程建议 |
| :--- | :--- | :--- |
| `res://addons/<pkg>/...` | **业务代码引用第三方受管包脚本与资源（推荐首选）** | 路径与包目录名强绑定，在编辑器与导出后运行时均可稳定加载，不受上游包是否随包附带 `.uid` 影响。 |
| `uid://...` | 主项目内部自有资源（`.uid` 已提交至 Git）；或明确随包固化 `.uid` 的受管插件 | **谨慎用于第三方脚本运行时查询**：社区已知问题表明，在导出包中 `ResourceLoader.get_resource_uid()` 在运行时可能返回 `-1`，若业务脚本依赖运行时 UID 反查易在发布包中失效。 |

### 3.4 `Godot_mono`（C#）、GDExtension（C++）与 WASM 包协同规范 `[已确认规范]`

为配合多入口架构下不同运行时形态的插件与项目：

1. **`Godot_mono`（C#）工程协同**：
   - 当插件声明 `"engine_flavor": "mono"` 或 `"runtime": "csharp"` 时，求解器核验当前宿主是否为 `Godot_mono`（检测 `.csproj` 或 `Engine.has_singleton("GodotSharp")`）；在标准版 Godot 上安装会以退出码 `3` 中止并提示切换 .NET 版引擎。
   - 安装或卸载含 `.cs` 源码的受管包后，`editor_bridge` 在 `EditorFileSystem.scan()` 之后触发 C# 解决方案刷新/提示重建（CI 在两步导入前按需执行 `dotnet build`）；若插件声明外部 NuGet 依赖，仅在清单中显式提示，由项目 `.csproj` 的 `<PackageReference>` 统一交由 `dotnet restore` 管理，不与 NuGet 争抢托管库解析。
2. **GDExtension（C++）多平台二进制协同**：
   - 含 `.gdextension` 的包在审阅框中强制高亮原生二进制条目；`export-prepare --platform <target>` 除审计 macOS `.app` 动态库软链（#109075）外，还会解析 `.gdextension` 的 `[libraries]` 段，逐项校验目标平台/架构所需的动态库（`.dylib`/`.so`/`.dll`/`.wasm`）是否真实存在于 `res://addons/`，缺失时提前阻断导出。
3. **WASM（Web 导出与 Web 编辑器）协同**：
   - 声明 `"runtime": "wasm"` 或随包附带 `.wasm` 资产的插件在 Web 导出及 Web 编辑器中走安全拷贝物化，绝不依赖原生硬链接或桌面 `DirAccess.create_temp()`。

---

## 4. 单版本扁平化 SemVer 解析引擎

### 4.1 为什么 Godot 不能支持多版本嵌套安装 `[基线]`

与 Node.js 可以按路径层级维护多个 `node_modules/<pkg>` 不同，**Godot 4.7.2 必须在项目范围内强制执行单版本扁平化收敛策略**，同一包 ID 在 `res://addons/<pkg>/` 下只能存在唯一版本。其底层原因在于引擎的两个全局唯一命名空间：

1. **全局脚本类缓存（`.godot/global_script_class_cache.cfg`）**：凡是在项目 `res://` 任意子目录的 GDScript 中使用 `class_name Foo` 声明的类，都会被扫描并注册到全局类表，不存在按目录作用域隔离的模块命名空间。
2. **全局单例（`Autoload`）**：插件启用时向 `project.godot` 注册的 `Autoload` 同样处于全局作用域。

社区在 Godot 4 中反复验证过该限制：一旦项目目录树下同时存在同一基础库的 `1.x` 与 `2.x` 两个版本（定义了相同的 `class_name`），或 `class_name` 与 `Autoload` 重名，编辑器便会直接抛出：

```text
Class "..." hides a global script class
```

进而触发连锁脚本编译失败或插件静默无法启用。因此，`gdpm` 求解器在任何文件写入磁盘前，必须确保整棵依赖图收敛为**无版本分叉的扁平单版本集合**。

### 4.2 SemVer 2.0.0 版本范围语法规范 `[已确认规范]`

求解器采用纯 GDScript 实现的 SemVer 2.0.0 解析与比较器，支持以下标准范围表达式：

| 语法形式 | 示例 | 等价区间语义 | 说明 |
| :--- | :--- | :--- | :--- |
| 精确版本 | `1.2.3` | `>=1.2.3 <=1.2.3` | 严格匹配唯一版本 |
| 插入符（Caret） | `^3.4.0` | `>=3.4.0 <4.0.0` | 兼容最左侧非零位；`^0.2.3` 等价 `>=0.2.3 <0.3.0`；`^0.0.3` 等价 `>=0.0.3 <0.0.4` |
| 波浪符（Tilde） | `~1.2.0` | `>=1.2.0 <1.3.0` | 允许补丁版本升级，锁定主版本与次版本 |
| 比较运算 | `>=4.7.0 <5.0.0` | `[4.7.0, 5.0.0)` | 空格分隔表示逻辑与（交集）；支持 `>`、`>=`、`=`、`<=`、`<` |
| 逻辑或（备选） | `^1.5.0 \|\| ^2.0.0` | `[1.5.0, 2.0.0) ∪ [2.0.0, 3.0.0)` | 用于插件跨大版本兼容声明 |
| 预发布标签 | `^1.2.0-beta.1` | 显式 opt-in | 默认区间（如 `^1.2.0`）**不匹配**预发布版本，仅当范围边界显式包含同主次补丁预发布标签时才允许选中 |

> **引擎版本过滤（`godot_version`）**：每个候选包版本的 `godot_version` 字段都必须满足当前运行的宿主引擎版本（如 `4.7.2`）。不兼容当前 Godot 版本的候选包在求交前直接过滤，并在无可用版本时向用户指明“候选版本均不兼容 Godot 4.7.2”。

### 4.3 扁平化求交、回溯与菱形/环依赖处理

#### 求解核心步骤 `[已确认规范]`

1. **输入收集与锁优先（Lockfile Preference）**：
   - 读取根项目 `godot.json` 的 `dependencies` 与 `overrides`。
   - 若存在有效 `godot-lock.json` 且非全量升级模式（如普通 `install` 或新增单个依赖），将已锁定版本排在对应包的候选队列首位，尽量减少无关依赖的版本漂移。
2. **元数据惰性预取与引擎兼容过滤**：
   - 通过 `RegistryAdapter`（详见 [多注册表适配器](./registries.md)）获取候选版本列表，按宿主 `godot_version` 过滤不兼容及 `yanked: true` 候选后按整数化 SemVer 降序排列（锁版本优先时置顶）。
   - **Top-1 惰性清单拉取**：仅对当前排名第一的候选版本拉取 `godot.json`（不预读历史版本），仅在发生冲突回溯时按需拉取次优版本。
3. **来源一致性校验、整数区间求交与 MRV 记忆化回溯**：
   - **跨源同名包冲突检测（Source Conflict）**：在对同名包 `pkg` 进行版本求交前，先校验所有引用方指向的规范化来源标识（如 `github:owner/repo`、`registry:<url>:<pkg>`、`assetlib:<id>`）是否一致。若 `pkg_a` 与 `pkg_b` 从不同仓库/不同注册表引入同名包 `pkg` 且根 `overrides` 未显式裁决，立即以退出码 `3` 中止并报告来源冲突链路。
   - **高性能求解启发式**：SemVer 区间在入队时完成一次整数化编码，区间求交为 O(1) 边界比较；采用 **MRV（Minimum Remaining Values，最受限包优先）** 顺序展开决策，并维护冲突对记忆表（Incompatibility Memoization），避免菱形冲突回溯时重复探索已知不可行分支。
   - 为每个被引用到的包维护约束列表 `constraints[pkg] = [(requester, range), ...]`，计算交集 $I(pkg) = \bigcap_i R_i$ 并在交集内选择最高优先候选版本展开传递依赖。
4. **菱形依赖（Diamond Dependency）收敛**：
   - 示例：项目依赖 `pkg_a` 与 `pkg_b`，`pkg_a` 要求 `shared_math: ^2.0.0`，`pkg_b` 要求 `shared_math: ^2.3.0`。
   - 求交集得 `[2.3.0, 3.0.0)`，自动收敛至满足该交集且兼容 Godot 4.7.2 的最高单一版本（如 `2.5.1`），仅安装一份至 `res://addons/shared_math/`。
5. **环依赖（Circular Dependency）处理**：
   - 示例：`pkg_a@1.2.0 -> pkg_b (^1.0.0) -> pkg_a (^1.1.0)`。
   - 求解器维护当前决策状态机（`UNVISITED` / `RESOLVING` / `RESOLVED`）：当遇到已在栈中的包 `pkg_a` 时，不陷入无限递归，而是将新约束 `^1.1.0` 合并进 `constraints["pkg_a"]` 并校验当前选中版本 `1.2.0` 是否满足新约束。
   - 若满足则允许合法收敛并输出一条 `WARN: circular dependency detected (pkg_a -> pkg_b -> pkg_a)`；若不满足则触发回溯或冲突中止。
6. **冲突中止与诊断报告（Fail-Fast）**：
   - 若穷尽候选空间后仍有包交集为空，**立即在安装前中止**（不修改 `res://addons/` 与 `godot-lock.json`），并打印完整冲突链路：

```text
[gdpm ERROR] 依赖版本冲突：无法为 "shared_math" 找到同时满足所有约束的单一版本（Godot 仅支持扁平化单版本安装）

冲突约束链：
  ├─ root (my-godot-game) -> ai_core@1.2.4 -> shared_math (^1.4.0)
  └─ root (my-godot-game) -> combat_fx@2.0.1 -> shared_math (^2.1.0)

交集结果：空集 (empty intersection)
修复建议：
  1. 升级/调整其中一个直接依赖版本；或
  2. 在项目根目录 godot.json 的 "overrides" 中显式裁决唯一版本，例如：
     "overrides": { "shared_math": "2.1.0" }
```

### 4.4 `overrides` 优先级与裁决规则

当上游插件版本范围过严或存在跨大版本菱形冲突时，仅允许**主项目根 `godot.json`** 中的 `overrides` 进行最终裁决（传递子包内的 `overrides` 一律被忽略，避免子包劫持全局依赖树）`[基线]`：

- **简写形式（版本覆盖）**：`"shared_math": "2.1.0"` 或 `"shared_math": "^2.1.0"`，强制将整棵树中对 `shared_math` 的约束替换为该版本/区间。
- **完整对象形式（来源替换，如切换为团队修复后的 Fork）** `[已确认规范]`：

  <!-- gdpm:schema=none -->

  ```json
  {
    "overrides": {
      "shared_math": {
        "source": "github",
        "repo": "my-org/shared_math_fork",
        "version": "2.1.1-hotfix.1",
        "subfolder": "addons/shared_math"
      }
    }
  }
  ```

- **透明警告**：当 `overrides` 选定的版本超出了某个子包声明的原始版本范围时，求解器允许通过并在终端与编辑器面板输出显式 `WARN`，同时在 `godot-lock.json` 对应节点写入 `"overridden": true` 便于后续审计。

### 4.5 依赖解析与冲突检测流水线图

```mermaid
flowchart TD
    Start["读取根 godot.json 与已有 godot-lock.json"] --> Validate["校验包名与路径安全约束"]
    Validate --> InitQueue["初始化约束表并应用根 overrides"]
    InitQueue --> FetchMeta["通过 RegistryAdapter 获取候选版本与传递依赖"]
    FetchMeta --> FilterGodot["按宿主 Godot 4.7.2 版本过滤不兼容候选"]
    FilterGodot --> HasCompat{"是否存在兼容候选版本"}
    HasCompat -- "否" --> FailCompat["中止安装并报告引擎版本不兼容链路"]
    HasCompat -- "是" --> Intersect["对同名包全部 SemVer 区间求交集"]
    Intersect --> NonEmpty{"交集是否非空"}
    NonEmpty -- "否" --> CanBacktrack{"是否可回溯上游候选版本"}
    CanBacktrack -- "是" --> Backtrack["回退并尝试次优兼容版本"]
    Backtrack --> FetchMeta
    CanBacktrack -- "否" --> FailConflict["中止安装并打印冲突链路与 overrides 建议"]
    NonEmpty -- "是" --> PickVer["按锁优先与最高 SemVer 选择唯一版本"]
    PickVer --> CheckCycle{"是否命中正在解析的环依赖"}
    CheckCycle -- "是" --> VerifyCycle["校验已选版本满足环回约束并记录 WARN"]
    CheckCycle -- "否" --> ExpandDeps["展开该版本的传递依赖加入约束表"]
    VerifyCycle --> MoreDeps{"是否还有未收敛依赖"}
    ExpandDeps --> MoreDeps
    MoreDeps -- "是" --> FetchMeta
    MoreDeps -- "否" --> CheckClass["生成扁平单版本方案与 godot-lock.json"]
    CheckClass --> ReadyInstall["进入下载校验与 CAS 物化流水线"]
```

---

## 5. 已确认设计决策汇总

以下原待确认项均已评审拍板（汇总于 [安全边界与路线图](./security-and-roadmap.md) §4）：

1. **`godot-lock.json` 文件级哈希与过滤（RFC-01 / RFC-06）**：文件级哈希统一采用原生 C++ **SHA-256**（64 位小写 hex，较 SHA-512 体积减半且零脚本性能损耗）；内联 `files` 映射表与 `extraction.exclude`（面向 1 GB 级超大美术资产包，后续可平滑扩展可选 `compact` 分片清单模式，将 `files` 映射外置至 `.gdpm-files/<pkg>.sha256`）。
2. **`overrides` 演进策略**：Phase 1/2 先落地字符串版本覆盖，完整对象级来源替换（Fork 替换）纳入 Phase 2 求解器。
3. **预发布版本匹配策略**：默认遵循 npm/Cargo 惯例，非显式声明预发布标签时不匹配 `-alpha`/`-beta`/`-rc`，后续可按需扩展 `--pre` 标志。
