# ADR-0001: Single C++20 Core, 7-Function C ABI, and Eleven Entrypoints

- **Status**: Accepted
- **Date**: 2026-12-22
- **Scope**: `core_cpp`, `addons/gdpm`, `bindings`, `docker`

> Return to [Documentation Hub](../README.md) · [Repository Overview](../../README.md).

## Context

Godot 4.7.2 teams operate across heterogeneous environments: headless CI runners without Godot pre-installed, standard C++ editors, `Godot_mono` (.NET) editors, DCC Python pipelines (Blender/Maya), Node.js/Rust/Go automation, Web/WASI sandboxes, OCI containers, and zero-binary platforms requiring pure GDScript. Reimplementing dependency resolution, lockfile serialization, CAS deduplication, and security guards separately in each ecosystem would cause behavioral drift and maintenance debt.

## Decision

Adopt a **single zero-dependency C++20 core (`libgdpm_core`)** paired with a **7-function versioned C ABI (`core_cpp/include/gdpm_c_api.h`)** using opaque handles (`gdpm_ctx_t`) and JSON envelope exchange (`gdpm_exec_command`), complemented by a protocol-equivalent **Pure GDScript fallback (`addons/gdpm/`)**:

- Native CLI (`gdpm`, `gdx`), GDExtension, `libgodot` host, C# (`Godot_mono`), Rust (`bindings/rust/`), Node.js (`bindings/nodejs/`), Python (`bindings/python/`), Go (`bindings/go/` via `cgo` or `!cgo` stub), WASM, and OCI Docker images all delegate to the same core logic or CLI contract.
- Pure GDScript implements the exact same manifest, lockfile, schema, and error contracts for platforms without prebuilt native binaries.

## Consequences

- **Positive**: Zero business-logic duplication across 11 entrypoints, byte-identical `godot-lock.json` output, zero extra runtime dependencies, strict `-Wall -Wextra -Werror` compilation, and stable cross-language ABI alignment.
- **Negative / Trade-offs**: Changes to the core command contract must preserve C ABI v1 compatibility and stay aligned with the Pure GDScript fallback implementation.

## Verification

- `scripts/verify_local.py` enforces 7 C ABI exports in `core_cpp/include/gdpm_c_api.h`, binding symbol parity across C#/Rust/Go/Python/Node.js, Release + ASan/UBSan builds, and cross-runtime tests (`T1–T93`).
- Detailed specification: [System Architecture](../architecture.md) and [Module Contracts](../module-contracts.md).
