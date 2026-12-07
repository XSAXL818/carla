"""Tests for the delivery gate's acceptance modes.

Every test builds a throwaway git repository, so the real index and the real
acceptance directory are never touched.
"""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

import pytest

GATE = Path(__file__).resolve().parents[1] / "delivery_gate.py"
PRODUCT = "Unreal/CarlaUnreal/Source/TestPlatform/Private/Probe.cpp"
REPORT_DIR = "Unreal/CarlaUnreal/acceptance"


def run(args: list[str], cwd: Path, env: dict[str, str] | None = None):
    environ = dict(os.environ)
    environ.pop("ACCEPTANCE_MODE", None)
    if env:
        environ.update(env)
    return subprocess.run(
        [sys.executable, str(GATE), *args],
        cwd=str(cwd),
        env=environ,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )


def git(*args: str, cwd: Path) -> None:
    subprocess.run(["git", *args], cwd=str(cwd), check=True, capture_output=True)


@pytest.fixture()
def repo(tmp_path: Path) -> Path:
    root = tmp_path / "repo"
    (root / Path(PRODUCT).parent).mkdir(parents=True)
    (root / PRODUCT).write_text("// probe\n", encoding="utf-8")
    (root / REPORT_DIR).mkdir(parents=True)
    git("init", "-q", cwd=root)
    git("config", "user.email", "gate-test@example.com", cwd=root)
    git("config", "user.name", "gate test", cwd=root)
    git("add", PRODUCT, cwd=root)
    return root


def write_report(repo: Path, verdict: str, name: str = "2026-12-07T0000Z-probe.md") -> Path:
    path = repo / REPORT_DIR / name
    path.write_text(f"# probe report\n\nverdict: {verdict}\n", encoding="utf-8")
    return path


def test_agent_mode_refuses_without_report(repo: Path):
    result = run([], repo)
    assert result.returncode == 1
    assert "refusing to commit" in result.stderr


def test_agent_mode_allows_with_fresh_pass_report(repo: Path):
    write_report(repo, "PASS")
    result = run([], repo)
    assert result.returncode == 0
    assert "covered by" in result.stdout


def test_agent_mode_refuses_when_report_says_fail(repo: Path):
    write_report(repo, "FAIL")
    result = run([], repo)
    assert result.returncode == 1


def test_human_mode_via_env_allows_and_lists_product_files(repo: Path):
    result = run([], repo, env={"ACCEPTANCE_MODE": "human"})
    assert result.returncode == 0
    assert "human" in result.stdout
    assert PRODUCT in result.stdout


def test_human_mode_via_cli_allows(repo: Path):
    result = run(["--mode", "human"], repo)
    assert result.returncode == 0


def test_human_mode_warns_about_fail_report_but_does_not_block(repo: Path):
    write_report(repo, "FAIL")
    result = run(["--mode", "human"], repo)
    assert result.returncode == 0
    assert "FAIL" in result.stderr


def test_set_mode_persists_inside_the_git_dir(repo: Path):
    assert run(["--set-mode", "human"], repo).returncode == 0
    mode_file = repo / ".git" / "acceptance-mode"
    assert mode_file.read_text(encoding="utf-8").strip() == "human"
    assert run([], repo).returncode == 0
    shown = run(["--show-mode"], repo)
    assert shown.returncode == 0
    assert "human" in shown.stdout


def test_set_mode_rejects_an_unknown_value(repo: Path):
    result = run(["--set-mode", "yolo"], repo)
    assert result.returncode == 2
    assert not (repo / ".git" / "acceptance-mode").exists()


def test_invalid_env_value_falls_back_to_the_strict_mode(repo: Path):
    result = run([], repo, env={"ACCEPTANCE_MODE": "yolo"})
    assert result.returncode == 1
    assert "invalid acceptance mode" in result.stderr


def test_show_mode_reports_the_default(repo: Path):
    result = run(["--show-mode"], repo)
    assert result.returncode == 0
    assert "agent" in result.stdout
    assert "default" in result.stdout


def test_non_product_change_is_allowed(repo: Path):
    git("reset", "-q", cwd=repo)
    doc = repo / "Docs" / "note.md"
    doc.parent.mkdir(parents=True, exist_ok=True)
    doc.write_text("hi\n", encoding="utf-8")
    git("add", "Docs/note.md", cwd=repo)
    assert run([], repo).returncode == 0


def test_exempt_tool_path_is_not_product_code(repo: Path):
    git("reset", "-q", cwd=repo)
    tool = repo / "Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/Note.txt"
    tool.parent.mkdir(parents=True, exist_ok=True)
    tool.write_text("note\n", encoding="utf-8")
    git("add", str(tool.relative_to(repo)).replace("\\", "/"), cwd=repo)
    assert run([], repo).returncode == 0


def write_message(tmp_path: Path, text: str) -> Path:
    path = tmp_path / "COMMIT_EDITMSG"
    path.write_text(text, encoding="utf-8")
    return path


def test_commit_msg_appends_trailer_in_human_mode(repo: Path, tmp_path: Path):
    message = write_message(tmp_path, "subject\n\nbody line\n\n# a comment\n# another\n")
    result = run(["--commit-msg", str(message)], repo, env={"ACCEPTANCE_MODE": "human"})
    assert result.returncode == 0
    text = message.read_text(encoding="utf-8")
    assert "Acceptance-Mode: human" in text
    # The trailer lands after the body and before git's comment block.
    assert text.index("body line") < text.index("Acceptance-Mode: human") < text.index("# a comment")


def test_commit_msg_trailer_for_a_plain_dash_m_message(repo: Path, tmp_path: Path):
    message = write_message(tmp_path, "just a subject\n")
    assert run(["--commit-msg", str(message)], repo, env={"ACCEPTANCE_MODE": "human"}).returncode == 0
    assert message.read_text(encoding="utf-8") == "just a subject\n\nAcceptance-Mode: human\n"


def test_commit_msg_is_idempotent(repo: Path, tmp_path: Path):
    message = write_message(tmp_path, "subject\n")
    run(["--commit-msg", str(message)], repo, env={"ACCEPTANCE_MODE": "human"})
    first = message.read_text(encoding="utf-8")
    run(["--commit-msg", str(message)], repo, env={"ACCEPTANCE_MODE": "human"})
    assert message.read_text(encoding="utf-8") == first


def test_commit_msg_leaves_an_author_written_trailer_alone(repo: Path, tmp_path: Path):
    message = write_message(tmp_path, "subject\n\nAcceptance-Mode: agent\n")
    run(["--commit-msg", str(message)], repo, env={"ACCEPTANCE_MODE": "human"})
    assert message.read_text(encoding="utf-8") == "subject\n\nAcceptance-Mode: agent\n"


def test_commit_msg_does_nothing_in_agent_mode(repo: Path, tmp_path: Path):
    message = write_message(tmp_path, "subject\n\nbody\n")
    result = run(["--commit-msg", str(message)], repo)
    assert result.returncode == 0
    assert message.read_text(encoding="utf-8") == "subject\n\nbody\n"


def test_commit_msg_keeps_an_empty_message_empty(repo: Path, tmp_path: Path):
    message = write_message(tmp_path, "\n# only comments\n# nothing to commit\n")
    result = run(["--commit-msg", str(message)], repo, env={"ACCEPTANCE_MODE": "human"})
    assert result.returncode == 0
    assert message.read_text(encoding="utf-8") == "\n# only comments\n# nothing to commit\n"
