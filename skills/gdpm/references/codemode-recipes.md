# gdpm Code Mode Recipes

## Python (C ABI via `bindings/python/gdpm`)

```python
from gdpm import GdpmClient

with GdpmClient(project=".") as client:
    plan = client.plan()
    if plan["ok"] and not plan["data"]["risk_summary"]["tool_scripts"]:
        res = client.install()
        print(res["ok"], res["data"]["installed"])
```

## Node.js / TypeScript (`bindings/nodejs/index.mjs`)

```js
import { GdpmClient } from "./bindings/nodejs/index.mjs";

const client = new GdpmClient(".");
const status = await client.list();
console.log(status.data.manifest_hash, status.data.lockfile_synced);
```

## Export Typed Stubs

```bash
gdpm schema --target all --format ts --out .godot_pm/types/gdpm.d.ts
gdpm schema --target all --format pyi --out .godot_pm/types/gdpm.pyi
```
