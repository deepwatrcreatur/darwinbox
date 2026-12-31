#!/usr/bin/env python3
"""Mirror missing bootstrap research briefs to public GitHub Issues.

Note: Live agent task claiming, priorities, and dependencies live on the
`beads-queue` branch accessed via `beads-q` (see AGENTS.md). This script only
creates public GitHub Issue mirrors for `docs/research/tasks/NN.md`.
"""
import json
import subprocess
from pathlib import Path

root = Path(__file__).resolve().parents[1]
repo = "deepwatrcreatur/darwinbox"

def gh(*args):
    return subprocess.check_output(["gh", *args], text=True)

# Paginate to avoid duplicates, including previously closed issues.
existing = gh("api", "--paginate", f"repos/{repo}/issues?state=all&per_page=100", "--jq", ".[].title").splitlines()
for task in sorted((root / "docs/research/tasks").glob("[0-9][0-9].md")):
    title, body = task.read_text().split("\n", 1)
    title = title.removeprefix("# ")
    if title in existing:
        print(f"Already present: {title}")
        continue
    with subprocess.Popen(["gh", "issue", "create", "--repo", repo, "--title", title, "--body-file", "-"], stdin=subprocess.PIPE, text=True) as p:
        p.communicate(body.strip())
        if p.returncode:
            raise SystemExit(p.returncode)
    existing.append(title)
