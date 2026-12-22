# ADR-0002: Flat Single-Version SemVer and Volume-Sharded SHA-256 CAS

- **Status**: Accepted
- **Date**: 2026-12-22
- **Scope**: `core_cpp`, `addons/gdpm`, `schemas`

> Return to [Documentation Hub](../README.md) · [Repository Overview](../../README.md).

## Context

Unlike Node.js where nested `node_modules/` directories allow multiple versions of the same package side by side, Godot 4.7.2 registers global `class_name` entries (`.godot/global_script_class_cache.cfg`) and `Autoload` singletons in a single project-wide namespace. In addition, symlinking an entire addon directory to a shared cache contaminates `.import` and `.uid` sidecar files across projects.

## Decision

1. **Enforce single-version flat SemVer resolution** into `res://addons/<pkg>/`, failing deterministically with conflict chains (`ERR_SEMVER_CONFLICT` / `ERR_SOURCE_CONFLICT`, exit `3`) unless explicitly resolved by root `overrides` in `godot.json`.
2. **Use a volume-sharded, file-level SHA-256 Content-Addressable Store (CAS)** with per-project reference shards (`<store>/projects/<hash>.json`), cross-process locking (`<store>/.lock`), and a tiered materialization pipeline: **CoW Reflink (`clonefile` / `FICLONE`) → Hardlink (`CreateHardLinkW` / POSIX `link`) → Copy**, keeping `.import` and `.uid` files project-isolated.
3. **Require `is_link()` guards** prior to every recursive delete (`godot-ai` #185) and prohibit arbitrary `postinstall` scripts (allowing only explicit `executable_paths` after approval).

## Consequences

- **Positive**: Eliminates Godot namespace collisions, achieves near-zero disk duplication across projects on the same volume, enables O(1) hot installs (`BM-01 <= 50 ms`) and fast CAS tree cloning (`BM-02 <= 80 ms`), and prevents accidental deletion of linked local source trees.
- **Negative / Trade-offs**: Incompatible transitive version diamonds require explicit root `overrides` instead of automatic nesting; cross-volume installs fall back to safe file copies when Reflink/Hardlink is unavailable.

## Verification

- `T20` enforces `BM-01 <= 50 ms` and `BM-02 <= 80 ms` in both Release and ASan/UBSan builds.
- Security tests verify `is_link()` deletion safety, hardlink read-only protection, and CAS garbage collection concurrency.
- Detailed specification: [Manifests & Resolution](../manifests-and-resolution.md) and [Storage & Linking](../storage-and-linking.md).
