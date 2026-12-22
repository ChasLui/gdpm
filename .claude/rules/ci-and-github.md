---
paths:
  - ".github/**"
  - ".githooks/**"
---

# CI and GitHub Supply-Chain Rules

- Pin every `uses:` action reference to a verified 40-character commit SHA with a version comment.
- Run workflows on Node 24 with minimal `permissions:` and explicit per-job `timeout-minutes:`.
- Never use `pull_request_target` or untrusted `${{ ... }}` interpolation directly in `run:`.
- Keep `CODEOWNERS` paths valid and `labeler.yml` labels aligned with `.github/repo-settings.json`.
- Verify changes with `python3 scripts/check_github_hygiene.py`.
