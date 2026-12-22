# Audit Security and Hygiene

Run read-only repository audits in sequence and report any violations:

- `python3 scripts/verify_local.py --static-only`
- `python3 scripts/check_github_hygiene.py`
- `python3 scripts/check_docs_engineering.py`
- `python3 scripts/check_agent_environment.py`
- `python3 scripts/doctor_agents.py --portable --json`
