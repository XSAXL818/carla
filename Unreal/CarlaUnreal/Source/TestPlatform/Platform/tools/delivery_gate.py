#!/usr/bin/env python3
"""Refuse a commit that ships product code without an acceptance report.

This runs as a git pre-commit hook. It exists because "remember to get an
independent review" is a rule that lives in a prompt, and prompts get skipped
when the implementer's own report looks convincing. A gate that answers to git
instead of to the model cannot be talked out of it.

What it enforces
----------------
1. Collect the staged paths. If none of them is product code, allow the commit.
2. If some are, require an acceptance report under ``Unreal/CarlaUnreal/acceptance/``
   that is *newer than the newest staged product file* and whose verdict is PASS.
3. Otherwise refuse, name the offending files, and say what is missing.

What it deliberately does not enforce
-------------------------------------
* Whether the reviewer was actually independent. A report can be written by the
  implementer; that is detectable by reading ``agent:`` inside it, not here.
* Whether the review was any good. This gate guarantees a review happened, not
  that it was honest.

Bypass
------
``git commit --no-verify`` skips every hook, this one included. That is the
escape hatch and it is intentional: a gate you cannot get past at 3 a.m. gets
deleted at 4 a.m. If you use it, say so in the commit message so the record
shows the difference between "reviewed" and "skipped".
"""

from __future__ import annotations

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


def main() -> int:
    # A hook runs with the repository root as cwd when git invokes it, but a
    # human running it by hand may be anywhere.
    try:
        root = git("rev-parse", "--show-toplevel").strip()
    except RuntimeError as exc:
        print(f"delivery gate: not inside a git repository ({exc})", file=sys.stderr)
        return 0
    os.chdir(root)

    product_files = staged_product_files()
    if not product_files:
        return 0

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
    print("If this really is a documentation-only or unreviewable change, use", file=sys.stderr)
    print("  git commit --no-verify", file=sys.stderr)
    print("and say in the commit message that the gate was skipped and why.", file=sys.stderr)
    print("", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
