---
name: gdpm
description: Manage Godot 4.7.2 dependencies, lockfiles, CAS storage, and ephemeral gdx tools safely via gdpm CLI, MCP, or Code Mode.
---

# gdpm Agent Workflow

1. **Inspect First**: Run `gdpm list --json` or MCP `gdpm_inspect` before changing dependencies.
2. **Plan Before Apply**: Run `gdpm install --dry-run --json` or MCP `gdpm_plan` to inspect `plan_hash` and risk files (`@tool`, `EditorPlugin`, `.gdextension`, `executable_paths`).
3. **Never Auto-Enable Untrusted Plugins**: Keep `auto_enable: false` for third-party packages; surface risk files to the user before enabling.
4. **Two-Step Headless CI**: Always run `gdpm ci-install` first, then `godot --headless --import` separately (never combine `--headless --editor --script`).
5. **Respect `is_link()` & `ejected.json`**: Never delete `res://addons/<pkg>` via raw `rm -rf`; always use `gdpm remove` or `gdpm eject`.
6. **Pass Tool Args After `--`**: When invoking `gdx`, place `gdx` flags before `<tool>` and tool arguments after `<tool>` or `--`.
