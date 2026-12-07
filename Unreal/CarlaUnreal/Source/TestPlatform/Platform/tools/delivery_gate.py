#!/usr/bin/env python3
"""Refuse a commit that ships product code without an acceptance report.

This runs as a git pre-commit hook. It exists because "remember to get an
independent review" is a rule that lives in a prompt, and prompts get skipped
when the implementer's own report looks convincing. A gate that answers to git
instead of to the model cannot be talked out of it.

What it enforces
----------------
1. Collect the staged paths. If none of them is product code, allow the commit.
2. If some are, require an acceptance report under
   'Unreal/CarlaUnreal/acceptance/' that is newer than the newest staged
   product file and whose verdict is PASS.
3. Otherwise refuse, name the offending files, and say what is missing.

Acceptance modes
----------------
Step 2 only applies in agent mode. There are two modes, because "someone
looked at it" can be an agent or a human, and a human pairing with the agent
does not need a report file to exist:

* agent (default) -- the rule above. An agent writes the report. The gate
  cannot tell whether the report matches the change it is gating; it can only
  tell that a report exists, is newer than the code and says PASS.
* human -- the human is the acceptor. The gate allows the commit and prints
  the staged product files, so the human can see exactly what they are
  accepting. A FAIL report that covers the change is still surfaced, as a
  warning, never as a block.

  In human mode the commit-msg hook (--commit-msg) appends the trailer
  'Acceptance-Mode: human' to the commit message, so history tells a
  human-accepted commit apart from one that skipped the gate with
  --no-verify (which bypasses that hook too, and therefore leaves no trailer).

Mode resolution, first valid value wins:

1. --mode on the command line (one-off, this run only)
2. the ACCEPTANCE_MODE environment variable
3. the file 'acceptance-mode' inside the git directory -- local to this clone,
   never tracked, written by --set-mode
4. the default, agent

An invalid value is reported and skipped. Resolution never falls back to
anything looser than the default, so a typo cannot silently disable the gate.

What it deliberately does not enforce
-------------------------------------
* Whether the reviewer was actually independent. A report can be written by the
  implementer; that is detectable by reading 'agent:' inside it, not here.
* Whether the review was any good, or whether it covered the same deliverable
  the commit ships. This gate guarantees a review happened, not that it was
  honest or on-topic.

Bypass
------
'git commit --no-verify' skips every hook, this one included. That is the
escape hatch and it is intentional: a gate you cannot get past at 3 a.m. gets
deleted at 4 a.m. If you use it, say so in the commit message so the record
shows the difference between "reviewed" and "skipped".
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import time

# Paths whose changes require an acceptance report. Kept narrow on purpose:
# documents, tools and the backend's own tests can be committed freely, because
# gating those would train everyone to use --no-verify and the gate would rot.
PRODUCT_PREFIXES = (
    "Unreal/CarlaUnreal/Source/TestPlatform/",
    "Unreal/CarlaUnreal/Plugins/Carla/",
)

# Paths that are product code by location but are not shipped behaviour: the
# tooling beside the backend and the backend's tests. Changing a PowerShell
# helper should not require a full acceptance round.
PRODUCT_EXEMPT_MARKERS = (
    "/Platform/tools/",
    "/Platform/backend/tests/",
)

ACCEPTANCE_DIR = "Unreal/CarlaUnreal/acceptance"

MODE_AGENT = "agent"
MODE_HUMAN = "human"
MODES = (MODE_AGENT, MODE_HUMAN)
DEFAULT_MODE = MODE_AGENT
MODE_ENV = "ACCEPTANCE_MODE"
MODE_FILE_NAME = "acceptance-mode"
TRAILER_KEY = "Acceptance-Mode"
GATE_SELF = "Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/delivery_gate.py"

# A verdict line is matched loosely because reports written by different agents
# over the last weeks use several shapes: "verdict: PASS", "**Verdict**: PASS",
# "判定：PASS", and a bare "PASS" in a summary table.
PASS_PATTERN = re.compile(r"(?im)^[\s*_|>#-]*(?:verdict|判定|结果)[\s*_|:：-]*\**\s*(pass|通过)")
BARE_PASS_PATTERN = re.compile(r"(?im)^[\s*_|>#-]*\**\s*(pass)\b[\s*_|]*$")
FAIL_PATTERN = re.compile(r"(?im)^[\s*_|>#-]*(?:verdict|判定|结果)[\s*_|:：-]*\**\s*(fail|不通过|失败)")


def git(*args: str) -> str:
    """Run git and return stdout, raising on failure."""
    result = subprocess.run(
        ("git",) + args,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(f"git {' '.join(args)} failed: {result.stderr.strip()}")
    return result.stdout


def staged_product_files() -> list[str]:
    """Staged paths that are product code and not explicitly exempt."""
    out = git("diff", "--cached", "--name-only", "--diff-filter=ACMR", "-z")
    files = [p for p in out.split("\0") if p]
    product: list[str] = []
    for path in files:
        normalised = path.replace("\\", "/")
        if not normalised.startswith(PRODUCT_PREFIXES):
            continue
        if any(marker in "/" + normalised for marker in PRODUCT_EXEMPT_MARKERS):
            continue
        # A deleted file has no content to review; the deletion itself is the
        # change and the reviewer cannot look at something that no longer exists.
        if not os.path.exists(path):
            continue
        product.append(path)
    return product


def report_verdict(text: str) -> str:
    """Return 'pass', 'fail' or 'unknown' for one report's text."""
    if FAIL_PATTERN.search(text):
        return "fail"
    if PASS_PATTERN.search(text) or BARE_PASS_PATTERN.search(text):
        return "pass"
    return "unknown"


def newest_mtime(paths: list[str]) -> float:
    return max((os.path.getmtime(p) for p in paths), default=0.0)


def find_covering_report(product_files: list[str]) -> tuple[str | None, list[str]]:
    """Find a PASS report newer than every staged product file.

    Returns (report path or None, list of near-miss explanations).
    """
    if not os.path.isdir(ACCEPTANCE_DIR):
        return None, [f"{ACCEPTANCE_DIR}/ does not exist"]

    newest_code = newest_mtime(product_files)
    notes: list[str] = []
    candidates = sorted(
        (
            os.path.join(root, name)
            for root, _dirs, names in os.walk(ACCEPTANCE_DIR)
            for name in names
            if name.lower().endswith((".md", ".markdown"))
        ),
        key=os.path.getmtime,
        reverse=True,
    )

    # Reports copied in by a commit arrive with the commit's timestamp, so a
    # report written before the last edit can still be legitimate if the edit
    # only touched its own copy. Allow a small slack rather than forcing a
    # pointless re-review after every rebase.
    slack = 60.0

    for path in candidates:
        mtime = os.path.getmtime(path)
        if mtime + slack < newest_code:
            notes.append(
                f"{path}: older than the newest product change "
                f"({time.strftime('%Y-%m-%d %H:%M', time.localtime(mtime))} vs "
                f"{time.strftime('%Y-%m-%d %H:%M', time.localtime(newest_code))})"
            )
            continue
        try:
            with open(path, "r", encoding="utf-8", errors="replace") as handle:
                text = handle.read()
        except OSError as exc:
            notes.append(f"{path}: unreadable ({exc})")
            continue
        verdict = report_verdict(text)
        if verdict == "pass":
            return path, notes
        if verdict == "fail":
            notes.append(f"{path}: verdict is FAIL")
        else:
            notes.append(f"{path}: no PASS verdict found")
    return None, notes


def mode_file() -> str:
    """Absolute path of the local mode file (inside the git dir, never tracked)."""
    return os.path.join(git("rev-parse", "--absolute-git-dir").strip(), MODE_FILE_NAME)


def read_mode_file() -> str | None:
    try:
        with open(mode_file(), "r", encoding="utf-8", errors="replace") as handle:
            for line in handle:
                value = line.strip().lower()
                if value and not value.startswith("#"):
                    return value
    except OSError:
        return None
    return None


def resolve_mode(cli_mode: str | None = None) -> tuple[str, str, list[str]]:
    """Return (mode, where it came from, warnings).

    Never returns anything looser than the default: an unreadable or invalid
    value is reported and skipped, and the default is the strict mode.
    """
    warnings: list[str] = []
    candidates: list[tuple[str, str]] = []
    if cli_mode:
        candidates.append(("--mode", cli_mode.strip().lower()))
    env_value = os.environ.get(MODE_ENV, "").strip().lower()
    if env_value:
        candidates.append((f"environment {MODE_ENV}", env_value))
    try:
        file_value = read_mode_file()
    except RuntimeError:
        file_value = None
    if file_value:
        candidates.append((f"file {mode_file()}", file_value))

    for source, raw in candidates:
        if raw in MODES:
            return raw, source, warnings
        warnings.append(
            f"ignoring invalid acceptance mode {raw!r} from {source} "
            f"(expected one of: {', '.join(MODES)})"
        )
    return DEFAULT_MODE, "default", warnings


def write_mode(value: str) -> int:
    path = mode_file()
    with open(path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(value + "\n")
    print(f"delivery gate: acceptance mode set to {value} ({path}, local to this clone)")
    return 0


def human_pass(product_files: list[str]) -> int:
    """Human mode: allow, but show exactly what the human is accepting."""
    print("delivery gate: acceptance mode = human -- the human is the acceptor; no report required.")
    print("Product files you are accepting in this commit:")
    for path in product_files:
        print(f"  {path}")
    _report, notes = find_covering_report(product_files)
    fails = [note for note in notes if "verdict is FAIL" in note]
    if fails:
        print("", file=sys.stderr)
        print(
            "delivery gate: heads-up -- a FAIL report covers this change "
            "(human mode does not block on it):",
            file=sys.stderr,
        )
        for note in fails[:5]:
            print(f"  {note}", file=sys.stderr)
    return 0


def comment_char() -> str:
    """The character git treats as a comment in the commit message file."""
    try:
        value = git("config", "--get", "core.commentChar").strip()
    except RuntimeError:
        value = ""
    if not value or value == "auto":
        return "#"
    return value[0]


def append_trailer(message_path: str, mode: str) -> int:
    """commit-msg hook body: record human acceptance in the message itself.

    Only human mode writes anything. The trailer goes after the last real
    content line and before git's comment block, so git's own comment stripping
    does not eat it. An author who wrote the trailer by hand is left alone, and
    an empty message stays empty so git can still abort the commit.
    """
    if mode != MODE_HUMAN:
        return 0
    try:
        with open(message_path, "r", encoding="utf-8", errors="replace") as handle:
            text = handle.read()
    except OSError as exc:
        print(f"delivery gate: cannot read the commit message ({exc}); no trailer added", file=sys.stderr)
        return 0

    marker = comment_char()
    lines = text.split("\n")
    last_content: int | None = None
    for index, line in enumerate(lines):
        stripped = line.strip()
        if not stripped or stripped.startswith(marker):
            continue
        last_content = index

    if last_content is None:
        print("delivery gate: empty commit message -- no trailer added", file=sys.stderr)
        return 0

    key = TRAILER_KEY.lower() + ":"
    if any(line.strip().lower().startswith(key) for line in lines):
        return 0

    trailer = f"{TRAILER_KEY}: {mode}"
    head = lines[: last_content + 1]
    tail = lines[last_content + 1 :]
    if head and head[-1].strip():
        head.append("")
    new_text = "\n".join(head + [trailer] + tail)
    if not new_text.endswith("\n"):
        new_text += "\n"
    try:
        with open(message_path, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(new_text)
    except OSError as exc:
        print(f"delivery gate: cannot write the commit message ({exc}); no trailer added", file=sys.stderr)
        return 0
    print(f"delivery gate: appended '{trailer}' (acceptance mode = human)")
    return 0


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Delivery gate: require an acceptance report for product code (agent mode), "
        "or let a human accept it (human mode)."
    )
    parser.add_argument("--mode", choices=MODES, help="one-off override of the acceptance mode")
    parser.add_argument("--show-mode", action="store_true", help="print the resolved mode and exit")
    parser.add_argument(
        "--commit-msg", metavar="FILE", help="commit-msg hook: record human acceptance in the message"
    )
    parser.add_argument(
        "--set-mode", choices=MODES, help="write the mode into the git dir (local) and exit"
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)

    # A hook runs with the repository root as cwd when git invokes it, but a
    # human running it by hand may be anywhere.
    try:
        root = git("rev-parse", "--show-toplevel").strip()
    except RuntimeError as exc:
        print(f"delivery gate: not inside a git repository ({exc})", file=sys.stderr)
        return 0
    message_path = os.path.abspath(args.commit_msg) if args.commit_msg else None
    os.chdir(root)

    if args.set_mode:
        return write_mode(args.set_mode)

    if message_path is not None:
        mode, source, warnings = resolve_mode(args.mode)
        for warning in warnings:
            print(f"delivery gate: {warning}", file=sys.stderr)
        return append_trailer(message_path, mode)

    mode, source, warnings = resolve_mode(args.mode)
    for warning in warnings:
        print(f"delivery gate: {warning}", file=sys.stderr)

    if args.show_mode:
        print(f"delivery gate: acceptance mode = {mode} (from {source})")
        return 0

    product_files = staged_product_files()
    if not product_files:
        return 0

    if mode == MODE_HUMAN:
        return human_pass(product_files)

    report, notes = find_covering_report(product_files)
    if report is not None:
        print(f"delivery gate: {len(product_files)} product file(s) covered by {report}")
        return 0

    print("", file=sys.stderr)
    print("=" * 78, file=sys.stderr)
    print("delivery gate: refusing to commit product code without an acceptance report", file=sys.stderr)
    print("=" * 78, file=sys.stderr)
    print("", file=sys.stderr)
    print("Product files in this commit:", file=sys.stderr)
    for path in product_files:
        print(f"  {path}", file=sys.stderr)
    print("", file=sys.stderr)
    print(f"Expected: a *.md under {ACCEPTANCE_DIR}/ that", file=sys.stderr)
    print("  * was written after the newest of the files above, and", file=sys.stderr)
    print("  * carries a PASS verdict.", file=sys.stderr)
    print("", file=sys.stderr)
    if notes:
        print("Reports considered:", file=sys.stderr)
        for note in notes[:8]:
            print(f"  {note}", file=sys.stderr)
        if len(notes) > 8:
            print(f"  ... and {len(notes) - 8} more", file=sys.stderr)
        print("", file=sys.stderr)
    print("What to do:", file=sys.stderr)
    print("  1. Dispatch an independent reviewer (fresh context) with only the", file=sys.stderr)
    print("     task statement and the project path, and have it write the report", file=sys.stderr)
    print("     under acceptance/.", file=sys.stderr)
    print("  2. Fix whatever it finds and re-review.", file=sys.stderr)
    print("  3. Commit again.", file=sys.stderr)
    print("", file=sys.stderr)
    print("Or, if a human is accepting this change, switch the gate to human mode:", file=sys.stderr)
    print(f"  python {GATE_SELF} --set-mode human", file=sys.stderr)
    print("In human mode the gate lists the product files and lets the commit through.", file=sys.stderr)
    print("", file=sys.stderr)
    print("If this really is a documentation-only or unreviewable change, use", file=sys.stderr)
    print("  git commit --no-verify", file=sys.stderr)
    print("and say in the commit message that the gate was skipped and why.", file=sys.stderr)
    print("", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
