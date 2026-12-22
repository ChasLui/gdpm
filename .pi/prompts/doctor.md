---
description: Inspect multi-agent harness readiness across all configured platforms
argument-hint: "[--portable]"
---

# Agent Environment Doctor

Run `python3 scripts/doctor_agents.py ${@:---portable} --json` and `python3 scripts/check_agent_environment.py`, then summarize binary availability, Git hooks status, and per-harness health.
