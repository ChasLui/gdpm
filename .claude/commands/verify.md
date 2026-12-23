# Verify Full Local Gate

Run `python3 scripts/verify_local.py` and report:

- Static audit status (Schemas, C ABI, `ERR_*`, Docs SSOT, Git/GitHub hygiene, Agent environment).
- Release `T1–T82` and ASan/UBSan `T1–T82` pass/skip/fail summary.
- `T20` performance budgets (`BM-01 <= 50 ms`, `BM-02 <= 80 ms`).
