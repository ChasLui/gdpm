# gdpm Code Mode 示例

<!-- gdpm:i18n canonical=skills/gdpm/references/codemode-recipes.md sha256=17dc597893d01758 -->

> [English](../../../../../skills/gdpm/references/codemode-recipes.md) · **简体中文** · 返回 [Agent Skill](../SKILL.md)

## Python（通过 `bindings/python/gdpm` 调用 C ABI）

```python
from gdpm import GdpmClient

with GdpmClient(project=".") as client:
    health = client.inspect(fields="name,manifest_hash,lockfile_synced,ejected_packages,editor_running")
    print(health["data"])

    result = client.plan_and_apply(
        allow_tool_scripts=False,
        allow_editor_plugins=False,
        allow_gdextensions=False,
        allow_executables=False,
    )
    if result["ok"]:
        print("applied", result["data"]["plan_hash"], result["data"]["install"]["installed"])
    else:
        print("blocked", result["error"]["code"], result["error"]["context"])
```

## Node.js / TypeScript（`bindings/nodejs/index.mjs`）

```js
import { GdpmClient } from "./bindings/nodejs/index.mjs";

const client = new GdpmClient(".");
const health = await client.inspect(["--fields", "name,manifest_hash,lockfile_synced,editor_running"]);
const page = await client.search("", ["--limit", "10", "--cursor", "0"]);
const result = await client.planAndApply({
  allowToolScripts: false,
  allowEditorPlugins: false,
  allowGdextensions: false,
  allowExecutables: false,
});
console.log({ health: health.data, total: page.data?.total_count, ok: result.ok });
```

## 导出强类型存根

```bash
gdpm schema --target all --format ts --out .godot_pm/types/gdpm.d.ts
gdpm schema --target all --format pyi --out .godot_pm/types/gdpm.pyi
```

以上示例展示如何通过 Python 与 Node.js 客户端执行健康检查、分页检索以及受风险策略保护的两阶段原子安装，并导出供脚本编排使用的 TypeScript 与 Python 类型声明。
