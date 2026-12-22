#!/usr/bin/env python3
import argparse
import json
import os
import re
import sys

ALLOWED_DUMMY_TOKENS = re.compile(r"^(?:ghp_x+|ghp_dummy_token_for_test)$")
FORCE_PUSH_PATTERN = re.compile(r"\bgit\s+push\b[^\n;&|]*(?:--force(?:-with-lease)?\b|\s-f\b)")
MAIN_PUSH_PATTERN = re.compile(
    r"\bgit\s+push\b[^\n;&|]*\b(?:origin\s+)?(?:HEAD:)?(?:refs/heads/)?main\b"
)
RESET_HARD_PATTERN = re.compile(r"\bgit\s+reset\s+--hard\b")
CLEAN_FD_PATTERN = re.compile(r"\bgit\s+clean\s+-[a-zA-Z]*f[a-zA-Z]*d|\bgit\s+clean\s+-[a-zA-Z]*d[a-zA-Z]*f")
BRANCH_DELETE_MAIN_PATTERN = re.compile(r"\bgit\s+branch\s+-[a-zA-Z]*D[a-zA-Z]*\s+(?:main|master)\b")
RAW_RM_RF_PATTERN = re.compile(
    r"\brm\s+-[a-zA-Z]*r[a-zA-Z]*f[a-zA-Z]*\s+(?:\.\.?/?(?:\s|$|;|&&|\|)|/(?:\s|$|;|&&|\|)|(?:res://)?addons(?:/|\s|$|;|&&|\|))"
    r"|\brm\s+-[a-zA-Z]*f[a-zA-Z]*r[a-zA-Z]*\s+(?:\.\.?/?(?:\s|$|;|&&|\|)|/(?:\s|$|;|&&|\|)|(?:res://)?addons(?:/|\s|$|;|&&|\|))"
)
TOKEN_PREFIXES = (
    "ghp" + "_",
    "gho" + "_",
    "github" + "_pat_",
    "sk" + "-",
    "AK" + "IA",
)
TOKEN_BODY_PATTERN = re.compile(
    "("
    + "|".join(re.escape(prefix) for prefix in TOKEN_PREFIXES)
    + r")[A-Za-z0-9_-]{16,}"
)


def extract_command(harness: str, payload: dict[str, object]) -> str:
    if harness == "agy":
        tool_call = payload.get("toolCall")
        if isinstance(tool_call, dict):
            args = tool_call.get("args")
            if isinstance(args, dict):
                for key in ("CommandLine", "commandLine", "command"):
                    value = args.get(key)
                    if isinstance(value, str):
                        return value
        return ""
    if harness in ("pi", "omp"):
        direct_command = payload.get("command")
        if isinstance(direct_command, str):
            return direct_command
        input_obj = payload.get("input")
        if isinstance(input_obj, dict):
            nested_command = input_obj.get("command")
            if isinstance(nested_command, str):
                return nested_command
        return ""
    tool_input = payload.get("tool_input")
    if isinstance(tool_input, dict):
        for key in ("command", "cmd"):
            value = tool_input.get(key)
            if isinstance(value, str):
                return value
    return ""


def evaluate_command(command_line: str) -> str | None:
    if not command_line.strip():
        return None
    if FORCE_PUSH_PATTERN.search(command_line):
        return "Blocked destructive 'git push --force' / '-f' command."
    allow_main_push = (
        os.environ.get("GDPM_ALLOW_MAIN_PUSH") == "1"
        or "GDPM_ALLOW_MAIN_PUSH=1" in command_line
    )
    if MAIN_PUSH_PATTERN.search(command_line) and not allow_main_push:
        return "Blocked direct push to 'main'; open a Pull Request or set GDPM_ALLOW_MAIN_PUSH=1."
    if RESET_HARD_PATTERN.search(command_line):
        return "Blocked destructive 'git reset --hard' command."
    if CLEAN_FD_PATTERN.search(command_line):
        return "Blocked destructive 'git clean -fd' command."
    if BRANCH_DELETE_MAIN_PATTERN.search(command_line):
        return "Blocked destructive 'git branch -D main' command."
    if RAW_RM_RF_PATTERN.search(command_line):
        return "Blocked raw 'rm -rf' on root or addons/; use 'gdpm remove' or 'gdpm eject' to respect is_link() guards."
    for match in TOKEN_BODY_PATTERN.finditer(command_line):
        token_value = match.group(0)
        if not ALLOWED_DUMMY_TOKENS.fullmatch(token_value):
            return "Blocked command containing potential plaintext credential token."
    return None


def format_decision(harness: str, deny_reason: str | None) -> dict[str, object]:
    if harness in ("agy", "gemini"):
        if deny_reason:
            return {"decision": "deny", "reason": deny_reason}
        return {"decision": "allow"}
    if harness in ("pi", "omp"):
        if deny_reason:
            return {"block": True, "reason": deny_reason}
        return {"block": False}
    if deny_reason:
        return {
            "hookSpecificOutput": {
                "hookEventName": "PreToolUse",
                "permissionDecision": "deny",
                "permissionDecisionReason": deny_reason,
            }
        }
    return {}


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Unified PreToolUse safety guard hook for gdpm.")
    parser.add_argument(
        "--harness",
        required=True,
        choices=("agy", "claude", "codex", "gemini", "pi", "omp"),
        help="Target agent harness protocol.",
    )
    return parser.parse_args()


def main() -> int:
    arguments = parse_arguments()
    raw_input = sys.stdin.read().strip()
    if not raw_input:
        print(json.dumps(format_decision(arguments.harness, None)))
        return 0
    try:
        payload = json.loads(raw_input)
    except json.JSONDecodeError:
        print(json.dumps(format_decision(arguments.harness, None)))
        return 0
    if not isinstance(payload, dict):
        print(json.dumps(format_decision(arguments.harness, None)))
        return 0
    command_line = extract_command(arguments.harness, payload)
    deny_reason = evaluate_command(command_line)
    print(json.dumps(format_decision(arguments.harness, deny_reason)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
