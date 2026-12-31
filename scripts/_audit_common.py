#!/usr/bin/env python3
from __future__ import annotations

import re
import sys


def configure_utf8_stdio() -> None:
    for stream in (sys.stdin, sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if callable(reconfigure):
            try:
                reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError, AttributeError):
                pass

WASM_MAGIC = b"\x00asm\x01\x00\x00\x00"

SECRET_PATTERN = re.compile(
    r"(?:ghp_[A-Za-z0-9]{16,}"
    r"|gho_[A-Za-z0-9]{16,}"
    r"|ghs_[A-Za-z0-9]{16,}"
    r"|ghu_[A-Za-z0-9]{16,}"
    r"|ghr_[A-Za-z0-9]{16,}"
    r"|github_pat_[A-Za-z0-9_]{16,}"
    r"|glpat-[A-Za-z0-9_-]{16,}"
    r"|sk-proj-[A-Za-z0-9_-]{20,}"
    r"|sk-[A-Za-z0-9]{20,}"
    r"|AKIA[0-9A-Z]{16}"
    r"|-----BEGIN (?:RSA |EC |OPENSSH |DSA |ENCRYPTED )?PRIVATE KEY-----)"
)

ALLOWED_DUMMY_TOKENS = re.compile(r"^(?:ghp_x+|ghp_dummy_token_for_test)$")

PERSONAL_PATH_PATTERN = re.compile(
    r"(?:/Users/(?!dev(?:/|\"|'|\s|$)|runner(?:/|\"|'|\s|$))[A-Za-z0-9._-]+(?:/|\"|'|\s|$)"
    r"|/home/(?!runner(?:/|\"|'|\s|$)|dev(?:/|\"|'|\s|$)|gdpm(?:/|\"|'|\s|$)|web_user(?:/|\"|'|\s|$))[A-Za-z0-9._-]+(?:/|\"|'|\s|$)"
    r"|[A-Za-z]:\\{1,2}Users\\{1,2}(?!runneradmin(?:\\|\"|'|\s|$)|dev(?:\\|\"|'|\s|$))[A-Za-z0-9._-]+(?:\\|\"|'|\s|$))"
)

CONFLICT_MARKER_PATTERN = re.compile(r"^(<<<<<<< |=======$|>>>>>>> )", re.MULTILINE)


def scan_text_privacy(text: str, label: str, *, allow_dummy_tokens: bool = False) -> list[str]:
    issues: list[str] = []
    for lineno, line in enumerate(text.splitlines(), 1):
        for match in SECRET_PATTERN.finditer(line):
            tok = match.group(0)
            if allow_dummy_tokens and ALLOWED_DUMMY_TOKENS.fullmatch(tok):
                continue
            issues.append(f"{label}:{lineno}: potential credential token leaked ({tok[:10]}...)")
        for match in PERSONAL_PATH_PATTERN.finditer(line):
            snippet = match.group(0)
            if "example" in snippet.lower() or "your-user" in snippet.lower():
                continue
            issues.append(f"{label}:{lineno}: personal path leaked ({snippet})")
    return issues
