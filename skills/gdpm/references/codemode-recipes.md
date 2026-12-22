# gdpm Code Mode Recipes

## Python (C ABI via `bindings/python/gdpm`)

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

## Node.js / TypeScript (`bindings/nodejs/index.mjs`)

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

## Export Strongly Typed Stubs

```bash
gdpm schema --target all --format ts --out .godot_pm/types/gdpm.d.ts
gdpm schema --target all --format pyi --out .godot_pm/types/gdpm.pyi
```
