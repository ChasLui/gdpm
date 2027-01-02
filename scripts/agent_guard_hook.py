#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import os
import posixpath
import re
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
    "-P",
    "--paginate",
    "--no-pager",
    "--no-replace-objects",
    "--no-optional-locks",
    "--bare",
    "--literal-pathspecs",
    "--glob-pathspecs",
    "--noglob-pathspecs",
    "--icase-pathspecs",
}
SHELL_KEYWORDS = {"if", "then", "else", "elif", "do", "while", "until", "for", "case", "in", "!", "time", "nohup", "exec", "builtin"}
SHELL_INTERPRETERS = {"sh", "bash", "zsh", "dash", "ksh", "ash"}
ENV_VALUE_FLAGS = {"-u", "--unset", "-C", "--chdir"}
ENV_BOOL_FLAGS = {"-i", "-0", "--ignore-environment", "--"}
COMMAND_BOOL_FLAGS = {"-p", "-v", "-V", "--"}
SUDO_VALUE_FLAGS = {"-u", "-g", "-C", "-D", "-h", "-p", "-r", "-t", "-U"}
SUDO_BOOL_FLAGS = {"-A", "-b", "-E", "-e", "-H", "-i", "-K", "-k", "-l", "-n", "-P", "-S", "-s", "-V", "-v", "--"}
XARGS_VALUE_FLAGS = {"-a", "-d", "-E", "-I", "-L", "-n", "-P", "-s", "--arg-file", "--delimiter", "--eof", "--replace", "--max-lines", "--max-args", "--max-procs", "--max-chars"}
REDIR_OP_PATTERN = re.compile(r"^(?:\d*>>?|\d*<<-?|\d*<<<|\d*<|&>>?)$")
REDIR_FULL_PATTERN = re.compile(r"^(?:\d*>>?\S+|\d*<<-?\S+|\d*<<<\S+|\d*<\S+|&>>?\S+|\d*>&\d+|\d*<&-|\d*>&-)$")
MAX_EVAL_DEPTH = 4


def _extract_balanced_paren(text: str, start_idx: int) -> int:
    depth = 1
    idx = start_idx
    quote: str | None = None
    ansi_c = False
    while idx < len(text):
        ch = text[idx]
        if quote == "'":
            if ansi_c and ch == "\\" and idx + 1 < len(text):
                idx += 2
                continue
            if ch == "'":
                quote = None
                ansi_c = False
            idx += 1
            continue
        if quote == '"':
            if ch == "\\" and idx + 1 < len(text):
                idx += 2
                continue
            if ch == '"':
                quote = None
            idx += 1
            continue
        if ch == "\\" and idx + 1 < len(text):
            idx += 2
            continue
        if ch == "$" and idx + 1 < len(text) and text[idx + 1] == "'":
            quote = "'"
            ansi_c = True
            idx += 2
            continue
        if ch in ("'", '"'):
            quote = ch
            idx += 1
            continue
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0:
                return idx
        idx += 1
    return -1


def _split_shell_segments(command_line: str) -> list[str]:
    segments: list[str] = []
    extra_segments: list[str] = []
    buf: list[str] = []
    quote: str | None = None
    ansi_c = False
    escaped = False
    idx = 0
    length = len(command_line)

    def flush() -> None:
        seg = "".join(buf).strip()
        if seg:
            segments.append(seg)
        buf.clear()

    while idx < length:
        ch = command_line[idx]
        if escaped:
            buf.append(ch)
            escaped = False
            idx += 1
            continue
        if quote == "'":
            if ansi_c and ch == "\\" and idx + 1 < length:
                buf.append(ch)
                buf.append(command_line[idx + 1])
                idx += 2
                continue
            if ch == "'":
                quote = None
                ansi_c = False
            buf.append(ch)
            idx += 1
            continue
        if quote == '"':
            if ch == "\\" and idx + 1 < length:
                buf.append(ch)
                buf.append(command_line[idx + 1])
                idx += 2
                continue
            if ch == "$" and idx + 1 < length and command_line[idx + 1] == "(":
                end_pos = _extract_balanced_paren(command_line, idx + 2)
                if end_pos != -1:
                    inner = command_line[idx + 2 : end_pos]
                    extra_segments.extend(_split_shell_segments(inner))
                    buf.append(command_line[idx : end_pos + 1])
                    idx = end_pos + 1
                    continue
            if ch == "`":
                end_bt = idx + 1
                while end_bt < length:
                    if command_line[end_bt] == "\\" and end_bt + 1 < length:
                        end_bt += 2
                        continue
                    if command_line[end_bt] == "`":
                        break
                    end_bt += 1
                if end_bt < length:
                    inner = command_line[idx + 1 : end_bt]
                    extra_segments.extend(_split_shell_segments(inner))
                    buf.append(command_line[idx : end_bt + 1])
                    idx = end_bt + 1
                    continue
            if ch == '"':
                quote = None
            buf.append(ch)
            idx += 1
            continue
        if ch == "\\":
            escaped = True
            buf.append(ch)
            idx += 1
            continue
        if ch == "$" and idx + 1 < length and command_line[idx + 1] == "'":
            quote = "'"
            ansi_c = True
            buf.append("$'")
            idx += 2
            continue
        if ch in ("'", '"'):
            quote = ch
            buf.append(ch)
            idx += 1
            continue
        if ch == "#":
            prev_ch = command_line[idx - 1] if idx > 0 else "\n"
            if prev_ch in (" ", "\t", "\n", ";", "&", "|", "(", ")", "{", "}", "`"):
                nl = command_line.find("\n", idx)
                if nl == -1:
                    break
                flush()
                idx = nl + 1
                continue
        if ch == "$" and idx + 1 < length and command_line[idx + 1] == "(":
            flush()
            idx += 2
            continue
        if ch in (";", "\n", "(", ")", "{", "}", "`"):
            flush()
            idx += 1
            continue
        if ch in ("&", "|"):
            flush()
            if idx + 1 < length and (command_line[idx + 1] == ch or (ch == "|" and command_line[idx + 1] == "&")):
                idx += 2
            else:
                idx += 1
            continue
        buf.append(ch)
        idx += 1
    flush()
    segments.extend(extra_segments)
    return segments


def _strip_redirections(tokens: list[str]) -> list[str]:
    cleaned: list[str] = []
    idx = 0
    while idx < len(tokens):
        tok = tokens[idx]
        if REDIR_OP_PATTERN.match(tok):
            idx += 2
            continue
        if REDIR_FULL_PATTERN.match(tok):
            idx += 1
            continue
        cleaned.append(tok)
        idx += 1
    return cleaned


def _normalize_prog(raw_token: str) -> str:
    name = os.path.basename(raw_token.replace("\\", "/")).lower()
    if name.endswith(".exe"):
        name = name[:-4]
    return name


def _tokenize_segment(segment: str) -> list[str]:
    try:
        tokens = shlex.split(segment, posix=True)
    except ValueError:
        tokens = segment.split()
    tokens = _strip_redirections(tokens)
    idx = 0
    while idx < len(tokens):
        tok = tokens[idx]
        if tok in SHELL_KEYWORDS:
            idx += 1
            continue
        if "=" in tok and not tok.startswith("-") and tok.split("=", 1)[0].isidentifier():
            idx += 1
            continue
        prog = _normalize_prog(tok)
        if prog == "env":
            idx += 1
            while idx < len(tokens):
                etok = tokens[idx]
                if etok == "--":
                    idx += 1
                    break
                if etok in ("-S", "--split-string") and idx + 1 < len(tokens):
                    split_args = shlex.split(tokens[idx + 1], posix=True) if tokens[idx + 1] else []
                    tokens = tokens[:idx] + split_args + tokens[idx + 2 :]
                    continue
                if etok.startswith("-S") and len(etok) > 2:
                    split_args = shlex.split(etok[2:], posix=True)
                    tokens = tokens[:idx] + split_args + tokens[idx + 1 :]
                    continue
                if etok in ENV_VALUE_FLAGS:
                    idx += 2
                    continue
                if etok in ENV_BOOL_FLAGS or (etok.startswith("-u") and len(etok) > 2):
                    idx += 1
                    continue
                if "=" in etok and not etok.startswith("-") and etok.split("=", 1)[0].isidentifier():
                    idx += 1
                    continue
                break
            continue
        if prog == "command":
            idx += 1
            while idx < len(tokens) and tokens[idx] in COMMAND_BOOL_FLAGS:
                flag = tokens[idx]
                idx += 1
                if flag == "--":
                    break
            continue
        if prog in ("sudo", "doas"):
            idx += 1
            while idx < len(tokens):
                stok = tokens[idx]
                if stok == "--":
                    idx += 1
                    break
                if stok in SUDO_VALUE_FLAGS:
                    idx += 2
                    continue
                if stok in SUDO_BOOL_FLAGS or (stok.startswith("-") and not stok.startswith("--")):
                    idx += 1
                    continue
                break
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
        if (tok.startswith("-C") or tok.startswith("-c")) and len(tok) > 2:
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
    if "--" in rest:
        dd_pos = rest.index("--")
        before_dd = rest[:dd_pos]
        after_dd = rest[dd_pos + 1 :]
    else:
        before_dd = rest
        after_dd = []

    if sub == "push":
        for arg in before_dd:
            if arg in ("--force", "--force-with-lease", "--force-if-includes", "-f"):
                return "Blocked destructive 'git push --force' / '-f' command."
            if arg.startswith("--force-with-lease="):
                return "Blocked destructive 'git push --force-with-lease' command."
            if arg.startswith("-") and not arg.startswith("--") and "f" in arg[1:]:
                return "Blocked destructive 'git push --force' / '-f' command."
        positionals = [arg for arg in before_dd if not arg.startswith("-")] + after_dd
        for pos in positionals:
            if pos.startswith("+") and len(pos) > 1:
                return "Blocked destructive 'git push' with '+' force refspec."
        if not allow_main_push and any(_is_main_ref(arg) for arg in positionals):
            return "Blocked direct push to 'main'; open a Pull Request or set GDPM_ALLOW_MAIN_PUSH=1."
        if not allow_main_push and any(arg in ("-d", "--delete") for arg in before_dd):
            if any(p in ("main", "refs/heads/main") for p in positionals):
                return "Blocked destructive deletion of 'main' ref."
        return None

    if sub == "reset":
        if "--hard" in before_dd:
            return "Blocked destructive 'git reset --hard' command."
        return None

    if sub == "clean":
        has_force = False
        for arg in before_dd:
            if arg == "--force":
                has_force = True
            elif arg.startswith("-") and not arg.startswith("--") and "f" in arg[1:]:
                has_force = True
        if has_force:
            return "Blocked destructive 'git clean -f' command."
        return None

    if sub == "branch":
        has_upper_d = False
        has_delete = False
        has_force = False
        positionals = [arg for arg in before_dd if not arg.startswith("-")] + after_dd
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
        if (has_upper_d or (has_delete and has_force)) and any(p in ("main", "master") for p in positionals):
            return "Blocked destructive 'git branch -D main' command."
        return None

    return None


def _is_protected_rm_target(raw_target: str) -> bool:
    cleaned = raw_target.strip().replace("\\", "/")
    if cleaned in ("/", "*", "/*", "./*"):
        return True
    if cleaned.startswith("res://"):
        cleaned = cleaned[6:]
    while cleaned.startswith("./"):
        cleaned = cleaned[2:]
    cleaned = cleaned.rstrip("/")
    if cleaned in ("", ".", "..", "*", "addons", "/addons"):
        return True
    if cleaned.startswith("addons") or cleaned.startswith("/addons/"):
        return True
    norm = posixpath.normpath(cleaned)
    return norm in (".", "..", "/", "addons", "/addons") or norm.startswith("addons/") or norm.startswith("/addons/")


def _evaluate_rm(tokens: list[str]) -> str | None:
    has_recursive = False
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
            continue
        if arg.startswith("-") and not arg.startswith("--") and len(arg) > 1:
            flags = arg[1:]
            if "r" in flags or "R" in flags:
                has_recursive = True
            continue
        targets.append(arg)
    if has_recursive:
        for target in targets:
            if _is_protected_rm_target(target):
                return "Blocked raw 'rm -r' on root or addons/; use 'gdpm remove' or 'gdpm eject' to respect is_link() guards."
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


def _extract_xargs_command(tokens: list[str]) -> list[str]:
    idx = 1
    while idx < len(tokens):
        tok = tokens[idx]
        if tok == "--":
            idx += 1
            break
        if tok in XARGS_VALUE_FLAGS:
            idx += 2
            continue
        if tok.startswith("-"):
            idx += 1
            continue
        break
    return tokens[idx:]


def evaluate_command(command_line: str, _depth: int = 0) -> str | None:
    if not command_line.strip() or _depth > MAX_EVAL_DEPTH:
        return None
    allow_main_push = os.environ.get("GDPM_ALLOW_MAIN_PUSH") == "1"
    for segment in _split_shell_segments(command_line):
        tokens = _tokenize_segment(segment)
        if not tokens:
            continue
        prog = _normalize_prog(tokens[0])
        if prog == "git":
            reason = _evaluate_git(tokens, allow_main_push)
            if reason:
                return reason
        elif prog == "rm":
            reason = _evaluate_rm(tokens)
            if reason:
                return reason
        elif prog in SHELL_INTERPRETERS:
            t_idx = 1
            while t_idx < len(tokens):
                arg = tokens[t_idx]
                if arg == "--":
                    break
                if arg == "-c" or (arg.startswith("-") and not arg.startswith("--") and arg.endswith("c")):
                    if t_idx + 1 < len(tokens):
                        nested = evaluate_command(tokens[t_idx + 1], _depth + 1)
                        if nested:
                            return nested
                    break
                if arg in ("-o", "-O") and t_idx + 1 < len(tokens):
                    t_idx += 2
                    continue
                if arg.startswith("-"):
                    t_idx += 1
                    continue
                break
        elif prog == "eval":
            nested_cmd = " ".join(tokens[1:])
            if nested_cmd:
                nested = evaluate_command(nested_cmd, _depth + 1)
                if nested:
                    return nested
        elif prog == "xargs":
            sub_tokens = _extract_xargs_command(tokens)
            if sub_tokens:
                nested_prog = _normalize_prog(sub_tokens[0])
                if nested_prog == "git":
                    reason = _evaluate_git(sub_tokens, allow_main_push)
                    if reason:
                        return reason
                elif nested_prog == "rm":
                    reason = _evaluate_rm(sub_tokens)
                    if reason:
                        return reason
                elif nested_prog in SHELL_INTERPRETERS or nested_prog == "eval":
                    nested = evaluate_command(shlex.join(sub_tokens), _depth + 1)
                    if nested:
                        return nested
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
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    raw_input = sys.stdin.read().strip()
    if not raw_input:
        print(json.dumps(format_decision(arguments.harness, None)))
        return 0
    try:
        payload = json.loads(raw_input)
    except json.JSONDecodeError:
        print(json.dumps(format_decision(arguments.harness, "Blocked malformed JSON payload passed to gdpm safety guard.")))
        return 0
    if not isinstance(payload, dict):
        print(json.dumps(format_decision(arguments.harness, "Blocked non-object JSON payload passed to gdpm safety guard.")))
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
