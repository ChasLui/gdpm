---
description: Run the gdpm verification gate and summarize results
argument-hint: "[--static-only|--skip-asan]"
---

# Verify gdpm

Run `python3 scripts/verify_local.py ${@:-}` and summarize:

- Static audit, docs SSOT, multi-agent environment audit, and Git/GitHub hygiene status.
- Release `T1–T78` and ASan/UBSan `T1–T78` pass/skip/fail results.
- `T20` benchmark timings (`BM-01 <= 50 ms`, `BM-02 <= 80 ms`).
