#!/usr/bin/env python3
import argparse
import json
import os
import posixpath
import shlex
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402

GIT_VALUE_GLOBAL_FLAGS = {
    "-C",
    "-c",
    "--git-dir",
    "--work-tree",
    "--namespace",
    "--super-prefix",
    "--exec-path",
    "--config-env",
}
GIT_BOOL_GLOBAL_FLAGS = {
    "-p",
    "--paginate",
    "--no-pager",
    "--no-replace-objects",
    "--bare",
    "--literal-pathspecs",
    "--glob-pathspecs",
    "--noglob-pathspecs",
    "--icase-pathspecs",
}
ENV_ASSIGN_INVALID_CMD = {"env", "command"}


def _split_shell_segments(command_line: str) -> list[str]:
    segments: list[str] = []
    buf: list[str] = []
    quote: str | None = None
    escaped = False
    idx = 0
    length = len(command_line)
    while idx < length:
        ch = command_line[idx]
        if escaped:
            buf.append(ch)
            escaped = False
            idx += 1
            continue
        if quote == "'":
            if ch == "'":
                quote = None
            buf.append(ch)
            idx += 1
            continue
        if ch == "\\":
            escaped = True
            buf.append(ch)
            idx += 1
            continue
        if quote == '"':
            if ch == '"':
                quote = None
            buf.append(ch)
            idx += 1
            continue
        if ch in ("'", '"'):
            quote = ch
            buf.append(ch)
            idx += 1
            continue
        if ch in (";", "\n"):
            seg = "".join(buf).strip()
            if seg:
                segments.append(seg)
            buf = []
            idx += 1
            continue
        if ch in ("&", "|"):
            seg = "".join(buf).strip()
            if seg:
                segments.append(seg)
            buf = []
            if idx + 1 < length and command_line[idx + 1] == ch:
                idx += 2
            else:
                idx += 1
            continue
        buf.append(ch)
        idx += 1
    tail = "".join(buf).strip()
    if tail:
        segments.append(tail)
    return segments


def _tokenize_segment(segment: str) -> list[str]:
    try:
        tokens = shlex.split(segment, posix=True)
    except ValueError:
        tokens = segment.split()
    idx = 0
    while idx < len(tokens):
        tok = tokens[idx]
        if "=" in tok and not tok.startswith("-") and tok.split("=", 1)[0].isidentifier():
            idx += 1
            continue
        if tok in ENV_ASSIGN_INVALID_CMD:
            idx += 1
            continue
        break
    return tokens[idx:]


def _is_main_ref(ref_token: str) -> bool:
    cleaned = ref_token.lstrip("+")
    rhs = cleaned.split(":", 1)[1] if ":" in cleaned else cleaned
    return rhs in ("main", "refs/heads/main")


def _evaluate_git(tokens: list[str], allow_main_push: bool) -> str | None:
    idx = 1
    while idx < len(tokens):
        tok = tokens[idx]
        if tok in GIT_VALUE_GLOBAL_FLAGS:
            idx += 2
            continue
        if any(tok.startswith(flag + "=") for flag in GIT_VALUE_GLOBAL_FLAGS):
            idx += 1
            continue
        if tok in GIT_BOOL_GLOBAL_FLAGS:
            idx += 1
            continue
        break
    if idx >= len(tokens):
        return None
    sub = tokens[idx]
    rest = tokens[idx + 1 :]
    before_dd = rest[: rest.index("--")] if "--" in rest else rest

    if sub == "push":
        for arg in before_dd:
            if arg in ("--force", "--force-with-lease", "--force-if-includes", "-f"):
                return "Blocked destructive 'git push --force' / '-f' command."
            if arg.startswith("-") and not arg.startswith("--") and "f" in arg[1:]:
                return "Blocked destructive 'git push --force' / '-f' command."
            if not arg.startswith("-") and arg.startswith("+") and len(arg) > 1:
                return "Blocked destructive 'git push' with '+' force refspec."
        positionals = [arg for arg in before_dd if not arg.startswith("-")]
        if not allow_main_push and any(_is_main_ref(arg) for arg in positionals):
            return "Blocked direct push to 'main'; open a Pull Request or set GDPM_ALLOW_MAIN_PUSH=1."
        return None

    if sub == "reset":
        if "--hard" in before_dd:
            return "Blocked destructive 'git reset --hard' command."
        return None

    if sub == "clean":
        has_force = False
        has_dirs = False
        for arg in before_dd:
            if arg == "--force":
                has_force = True
            elif arg.startswith("-") and not arg.startswith("--"):
                flags = arg[1:]
                if "f" in flags:
                    has_force = True
                if "d" in flags:
                    has_dirs = True
        if has_force and has_dirs:
            return "Blocked destructive 'git clean -fd' command."
        return None

    if sub == "branch":
        has_upper_d = False
        has_delete = False
        has_force = False
        positionals: list[str] = []
        for arg in before_dd:
            if arg == "--delete":
                has_delete = True
            elif arg == "--force":
                has_force = True
            elif arg.startswith("-") and not arg.startswith("--"):
                flags = arg[1:]
                if "D" in flags:
                    has_upper_d = True
                if "d" in flags:
                    has_delete = True
                if "f" in flags:
                    has_force = True
            elif not arg.startswith("-"):
                positionals.append(arg)
        if (has_upper_d or (has_delete and has_force)) and any(p in ("main", "master") for p in positionals):
            return "Blocked destructive 'git branch -D main' command."
        return None

    return None


def _is_protected_rm_target(raw_target: str) -> bool:
    if raw_target == "/":
        return True
    cleaned = raw_target.strip()
    if cleaned.startswith("res://"):
        cleaned = cleaned[6:]
    while cleaned.startswith("./"):
        cleaned = cleaned[2:]
    cleaned = cleaned.rstrip("/")
    if cleaned in ("", ".", ".."):
        return True
    if cleaned == "addons" or cleaned.startswith("addons/"):
        return True
    norm = posixpath.normpath(cleaned)
    return norm in (".", "..", "/", "addons") or norm.startswith("addons/")


def _evaluate_rm(tokens: list[str]) -> str | None:
    has_recursive = False
    has_force = False
    targets: list[str] = []
    after_dd = False
    for arg in tokens[1:]:
        if after_dd:
            targets.append(arg)
            continue
        if arg == "--":
            after_dd = True
            continue
        if arg == "--recursive":
            has_recursive = True
            continue
        if arg == "--force":
            has_force = True
            continue
        if arg.startswith("-") and not arg.startswith("--") and len(arg) > 1:
            flags = arg[1:]
            if "r" in flags or "R" in flags:
                has_recursive = True
            if "f" in flags:
                has_force = True
            continue
        targets.append(arg)
    if has_recursive and has_force:
        for target in targets:
            if _is_protected_rm_target(target):
                return "Blocked raw 'rm -rf' on root or addons/; use 'gdpm remove' or 'gdpm eject' to respect is_link() guards."
    return None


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
    allow_main_push = os.environ.get("GDPM_ALLOW_MAIN_PUSH") == "1"
    for segment in _split_shell_segments(command_line):
        tokens = _tokenize_segment(segment)
        if not tokens:
            continue
        prog = os.path.basename(tokens[0])
        if prog == "git":
            reason = _evaluate_git(tokens, allow_main_push)
            if reason:
                return reason
        elif prog == "rm":
            reason = _evaluate_rm(tokens)
            if reason:
                return reason
    for match in _audit_common.SECRET_PATTERN.finditer(command_line):
        token_value = match.group(0)
        if not _audit_common.ALLOWED_DUMMY_TOKENS.fullmatch(token_value):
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
