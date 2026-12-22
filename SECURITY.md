# Security Policy

## Supported Versions

| Version | Supported |
| --- | --- |
| `0.1.x` / `main` | Yes |

## Reporting a Vulnerability

Please do **not** report security vulnerabilities through public GitHub issues or pull requests.

Use GitHub Private Vulnerability Reporting:

- **URL**: <https://github.com/ChasLui/gdpm/security/advisories/new>

Include as much detail as possible: affected component/version, reproduction steps or minimal PoC, impact assessment, and any suggested remediation.

### Response Timeline

- **Acknowledgement**: within 3 business days
- **Initial triage & severity assessment**: within 7 business days
- **Fix & coordinated disclosure target**: depends on severity (critical issues prioritized immediately)

## Scope

Security reports covering any of the following components are in scope:

- Zero-dependency C++20 core (`core_cpp/`), including ZIP extraction (`zip_guard.hpp`), CAS linker (`cas_linker.hpp`), symlink/junction deletion guards (`is_link()`), HTTP redirect auth stripping, and secret redaction (`agent_support.hpp`)
- Built-in MCP server (`gdpm mcp`), including `plan_hash` single-use TOCTOU protection and `--read-only` sandbox boundaries
- Pure GDScript fallback plugin (`addons/gdpm/`)
- Language bindings (`bindings/python`, `bindings/nodejs`, `bindings/csharp`, `bindings/rust`, `bindings/go`)
- Container images (`docker/slim.Dockerfile`, `docker/godot-ci.Dockerfile`) and GitHub Actions supply-chain workflows

## Security Architecture Highlights

- Strict SHA-256 verification for downloaded archives and individual CAS entries
- ZIP traversal, Zip Bomb, and case-collision protection in `core_cpp/src/zip_guard.hpp`
- Default `auto_enable: false` for newly installed addons and confirmation gates for remote `gdx` tools
- Non-root runtime user (`UID 10001:10001`) in official OCI images
- Automated CodeQL (C/C++ and Python), Dependency Review, ASan+UBSan verification, and SHA-pinned Node-24 CI workflows
