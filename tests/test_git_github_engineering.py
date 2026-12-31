#!/usr/bin/env python3
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
import check_github_hygiene  # noqa: E402
import install_git_hooks  # noqa: E402

HOOKS_DIR = REPO / ".githooks"
CHECKOUT_PIN = "actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1 # v7.0.1"


def test_t61_github_hygiene_and_workflow_lint():
    violations = check_github_hygiene.audit_repository(REPO)
    assert not violations, f"T61 repo hygiene failed: {violations}"

    with tempfile.TemporaryDirectory(prefix="gdpm_t61_") as tmp:
        fixture_root = Path(tmp)
        (fixture_root / ".github" / "workflows").mkdir(parents=True)
        wf_path = fixture_root / ".github" / "workflows" / "bad.yml"

        wf_path.write_text(
            "name: bad\n"
            "on: push\n"
            "permissions:\n  contents: read\n"
            "jobs:\n"
            "  test:\n"
            "    runs-on: ubuntu-latest\n"
            "    timeout-minutes: 5\n"
            "    steps:\n"
            "      - uses: actions/checkout@v4\n",
            encoding="utf-8",
        )
        found = check_github_hygiene.audit_workflow_file(wf_path, fixture_root)
        assert any("not pinned" in item for item in found), f"T61 failed to catch unpinned action: {found}"

        wf_path.write_text(
            "name: bad\n"
            "on: push\n"
            "permissions:\n  contents: read\n"
            "jobs:\n"
            "  test:\n"
            "    runs-on: ubuntu-latest\n"
            "    steps:\n"
            f"      - uses: {CHECKOUT_PIN}\n",
            encoding="utf-8",
        )
        found = check_github_hygiene.audit_workflow_file(wf_path, fixture_root)
        assert any("timeout-minutes" in item for item in found), f"T61 failed to catch missing timeout: {found}"

        unsafe_expr = "${{ github.event.pull_request.title }}"
        wf_path.write_text(
            "name: bad\n"
            "on: pull_request\n"
            "permissions:\n  contents: read\n"
            "jobs:\n"
            "  test:\n"
            "    runs-on: ubuntu-latest\n"
            "    timeout-minutes: 5\n"
            "    steps:\n"
            f"      - run: echo {unsafe_expr}\n",
            encoding="utf-8",
        )
        found = check_github_hygiene.audit_workflow_file(wf_path, fixture_root)
        assert any("untrusted expression interpolation" in item for item in found), (
            f"T61 failed to catch unsafe interpolation: {found}"
        )

        wf_path.write_text(
            "name: bad\n"
            "on: pull_request_target\n"
            "permissions:\n  contents: read\n"
            "jobs:\n"
            "  test:\n"
            "    runs-on: ubuntu-latest\n"
            "    timeout-minutes: 5\n"
            "    steps:\n"
            f"      - uses: {CHECKOUT_PIN}\n",
            encoding="utf-8",
        )
        found = check_github_hygiene.audit_workflow_file(wf_path, fixture_root)
        assert any("pull_request_target" in item for item in found), (
            f"T61 failed to catch pull_request_target: {found}"
        )

        (fixture_root / ".github" / "labeler.yml").write_text(
            "documentation:\n  - changed-files:\n      - any-glob-to-any-file:\n          - docs/**\n          - llms.txt\n",
            encoding="utf-8",
        )
        (fixture_root / ".github" / "repo-settings.json").write_text(
            json.dumps(
                {
                    "settings": {"homepage": "https://example.com/gdpm"},
                    "pages": {"build_type": "workflow"},
                    "labels": [{"name": "documentation"}],
                }
            ),
            encoding="utf-8",
        )
        (fixture_root / "llms-zh.txt").write_text("# 索引\n", encoding="utf-8")
        hygiene_found = check_github_hygiene.audit_repository(fixture_root)
        assert any("llms-zh.txt" in item for item in hygiene_found), (
            f"T61 failed to catch missing llms-zh.txt in labeler.yml: {hygiene_found}"
        )

    print("[PASS] T61: GitHub hygiene audit & negative workflow fixtures")


def test_t62_commit_msg_hook():
    commit_msg_hook = HOOKS_DIR / "commit-msg"
    valid_messages = [
        "feat(cli): add flag\n",
        "fix!: drop legacy\n",
        "Merge pull request #5 from ChasLui/x\n",
        'Revert "feat: x"\n',
        "# comment line\nchore(ci): update config\n",
    ]
    invalid_messages = [
        "bad commit\n",
        "WIP\n",
        "\n   \n# only comments\n",
    ]

    with tempfile.TemporaryDirectory(prefix="gdpm_t62_") as tmp:
        msg_file = Path(tmp) / "COMMIT_EDITMSG"
        for text in valid_messages:
            msg_file.write_text(text, encoding="utf-8")
            proc = subprocess.run([sys.executable, str(commit_msg_hook), str(msg_file)], capture_output=True, text=True)
            assert proc.returncode == 0, f"T62 rejected valid message {text!r}: {proc.stderr}"

        for text in invalid_messages:
            msg_file.write_text(text, encoding="utf-8")
            proc = subprocess.run([sys.executable, str(commit_msg_hook), str(msg_file)], capture_output=True, text=True)
            assert proc.returncode != 0, f"T62 accepted invalid message {text!r}"

    print("[PASS] T62: commit-msg Conventional Commits hook")


def run_pre_commit_on_repo(repo_dir: Path) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    env["GDPM_SKIP_PRECOMMIT_STATIC"] = "1"
    return subprocess.run(
        [sys.executable, str(HOOKS_DIR / "pre-commit")],
        cwd=repo_dir,
        env=env,
        capture_output=True,
        text=True,
    )


def test_t63_pre_commit_hook():
    with tempfile.TemporaryDirectory(prefix="gdpm_t63_") as tmp:
        repo_dir = Path(tmp)
        subprocess.run(["git", "init", "-q"], cwd=repo_dir, check=True)

        target_file = repo_dir / "sample.txt"
        marker_left = "<" * 7 + " HEAD\n"
        marker_mid = "=" * 7 + "\n"
        marker_right = ">" * 7 + " feature\n"
        target_file.write_text(marker_left + "a\n" + marker_mid + "b\n" + marker_right, encoding="utf-8")
        subprocess.run(["git", "add", "sample.txt"], cwd=repo_dir, check=True)
        proc = run_pre_commit_on_repo(repo_dir)
        assert proc.returncode != 0 and "conflict marker" in proc.stderr, f"T63 conflict check failed: {proc.stderr}"

        fake_token = "ghp_" + ("A" * 24)
        target_file.write_text(f"token={fake_token}\n", encoding="utf-8")
        subprocess.run(["git", "add", "sample.txt"], cwd=repo_dir, check=True)
        proc = run_pre_commit_on_repo(repo_dir)
        assert proc.returncode != 0 and "secret" in proc.stderr, f"T63 secret check failed: {proc.stderr}"

        fake_personal_path = "/" + "Users/" + "alice/project"
        target_file.write_text(f"path={fake_personal_path}\n", encoding="utf-8")
        subprocess.run(["git", "add", "sample.txt"], cwd=repo_dir, check=True)
        proc = run_pre_commit_on_repo(repo_dir)
        assert proc.returncode != 0 and "personal path" in proc.stderr, f"T63 path check failed: {proc.stderr}"

        json_file = repo_dir / "bad.json"
        target_file.write_text("clean content\n", encoding="utf-8")
        json_file.write_text("{broken json", encoding="utf-8")
        subprocess.run(["git", "add", "sample.txt", "bad.json"], cwd=repo_dir, check=True)
        proc = run_pre_commit_on_repo(repo_dir)
        assert proc.returncode != 0 and "invalid JSON" in proc.stderr, f"T63 json check failed: {proc.stderr}"

        json_file.write_text('{"ok": true}\n', encoding="utf-8")
        subprocess.run(["git", "add", "bad.json"], cwd=repo_dir, check=True)
        proc = run_pre_commit_on_repo(repo_dir)
        assert proc.returncode == 0, f"T63 rejected clean staged files: {proc.stderr}"

        shutil.copy2(REPO / "scripts" / "sync_i18n_docs.py", repo_dir / "scripts" / "sync_i18n_docs.py") if (repo_dir / "scripts").is_dir() else (
            (repo_dir / "scripts").mkdir(parents=True, exist_ok=True),
            shutil.copy2(REPO / "scripts" / "sync_i18n_docs.py", repo_dir / "scripts" / "sync_i18n_docs.py"),
        )
        (repo_dir / "docs" / "zh-CN").mkdir(parents=True, exist_ok=True)
        en_arch = repo_dir / "docs" / "architecture.md"
        zh_arch = repo_dir / "docs" / "zh-CN" / "architecture.md"
        en_arch.write_text("# Architecture\n\n## Overview\n\nDeterministic design.\n", encoding="utf-8")
        zh_arch.write_text("# 架构\n\n<!-- gdpm:i18n canonical=docs/architecture.md sha256=0000000000000000 -->\n\n## 概览\n\n面向 Godot 的确定性包管理器架构设计与跨端约束说明文档。\n", encoding="utf-8")
        subprocess.run(["git", "add", "docs/architecture.md", "docs/zh-CN/architecture.md"], cwd=repo_dir, check=True)
        proc = run_pre_commit_on_repo(repo_dir)
        assert proc.returncode != 0 and "bilingual documentation sync check failed" in proc.stderr, (
            f"T63 did not block stale bilingual staged commit: {proc.stderr}"
        )

    print("[PASS] T63: pre-commit conflict/secret/path/JSON checks")


def test_t64_pre_push_hook():
    pre_push_hook = HOOKS_DIR / "pre-push"
    zero_sha = "0" * 40
    sample_sha = "a" * 40

    base_env = os.environ.copy()
    base_env["GDPM_SKIP_PREPUSH_STATIC"] = "1"
    base_env.pop("GDPM_ALLOW_MAIN_PUSH", None)

    main_ref_line = f"refs/heads/main {sample_sha} refs/heads/main {zero_sha}\n"
    proc = subprocess.run(
        [sys.executable, str(pre_push_hook)],
        cwd=REPO,
        env=base_env,
        input=main_ref_line,
        capture_output=True,
        text=True,
    )
    assert proc.returncode != 0 and "blocked" in proc.stderr, f"T64 did not block main push: {proc.stderr}"

    override_env = base_env.copy()
    override_env["GDPM_ALLOW_MAIN_PUSH"] = "1"
    proc = subprocess.run(
        [sys.executable, str(pre_push_hook)],
        cwd=REPO,
        env=override_env,
        input=main_ref_line,
        capture_output=True,
        text=True,
    )
    assert proc.returncode == 0, f"T64 override did not allow main push: {proc.stderr}"

    feat_ref_line = f"refs/heads/feat/test {sample_sha} refs/heads/feat/test {zero_sha}\n"
    proc = subprocess.run(
        [sys.executable, str(pre_push_hook)],
        cwd=REPO,
        env=base_env,
        input=feat_ref_line,
        capture_output=True,
        text=True,
    )
    assert proc.returncode == 0, f"T64 blocked feature branch push: {proc.stderr}"

    print("[PASS] T64: pre-push main protection & override")


def test_t65_hooks_installer_and_settings_dry_run():
    installer_script = REPO / "scripts" / "install_git_hooks.py"
    sync_script = REPO / "scripts" / "sync_github_settings.py"

    with tempfile.TemporaryDirectory(prefix="gdpm_t65_") as tmp:
        repo_dir = Path(tmp)
        subprocess.run(["git", "init", "-q"], cwd=repo_dir, check=True)
        shutil.copytree(HOOKS_DIR, repo_dir / ".githooks")

        proc = subprocess.run(
            [sys.executable, str(installer_script), "--repo", str(repo_dir)],
            capture_output=True,
            text=True,
        )
        assert proc.returncode == 0, f"T65 install failed: {proc.stderr}"

        proc = subprocess.run(
            [sys.executable, str(installer_script), "--repo", str(repo_dir), "--check"],
            capture_output=True,
            text=True,
        )
        assert proc.returncode == 0, f"T65 check failed: {proc.stderr}"

        assert len(install_git_hooks.GIT_CONFIG_SETTINGS) == 9
        for key, expected in install_git_hooks.GIT_CONFIG_SETTINGS.items():
            actual = subprocess.check_output(
                ["git", "config", "--local", "--get", key],
                cwd=repo_dir,
                text=True,
            ).strip()
            assert actual == expected, f"T65 config mismatch for {key}: {actual!r} != {expected!r}"

        proc = subprocess.run(
            [sys.executable, str(installer_script), "--repo", str(repo_dir), "--uninstall"],
            capture_output=True,
            text=True,
        )
        assert proc.returncode == 0, f"T65 uninstall failed: {proc.stderr}"

        proc = subprocess.run(
            [sys.executable, str(installer_script), "--repo", str(repo_dir), "--check"],
            capture_output=True,
            text=True,
        )
        assert proc.returncode != 0, "T65 check unexpectedly passed after uninstall"

    sync_proc = subprocess.run(
        [sys.executable, str(sync_script), "--dry-run"],
        cwd=REPO,
        capture_output=True,
        text=True,
    )
    assert sync_proc.returncode == 0, f"T65 sync dry-run failed: {sync_proc.stderr}"
    assert "ChasLui/gdpm" in sync_proc.stdout

    settings = json.loads((REPO / ".github" / "repo-settings.json").read_text(encoding="utf-8"))
    label_names = {entry["name"] for entry in settings["labels"]}
    labeler_keys = set(
        check_github_hygiene.extract_labeler_keys(
            (REPO / ".github" / "labeler.yml").read_text(encoding="utf-8")
        )
    )
    missing = labeler_keys - label_names
    assert not missing, f"T65 labeler keys missing from repo-settings.json: {missing}"

    print("[PASS] T65: install_git_hooks lifecycle & sync_github_settings dry-run parity")


def main():
    test_t61_github_hygiene_and_workflow_lint()
    test_t62_commit_msg_hook()
    test_t63_pre_commit_hook()
    test_t64_pre_push_hook()
    test_t65_hooks_installer_and_settings_dry_run()
    print("ALL GIT+GITHUB ENGINEERING TESTS PASSED (T61-T65).")


if __name__ == "__main__":
    main()
