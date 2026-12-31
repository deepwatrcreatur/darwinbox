#!/usr/bin/env python3
"""Render a live Markdown queue view from a beads-queue .beads/issues.jsonl file.

Designed for Actions-built GitHub Pages: merges `beads-queue` state into the
static site at build time without committing generated churn back to `main`.
"""
from __future__ import annotations

import argparse
import datetime as dt
import json
import re
from pathlib import Path
from typing import Any

PR_BEAD_RE = re.compile(r"(?m)^\s*Bead:\s*(.+?)\s*$")
GH_REF_RE = re.compile(r"^gh-(\d+)$")
TASK_NUM_RE = re.compile(r"^R(\d{2})\b")

STATUS_ORDER = {"in_progress": 0, "open": 1, "blocked": 2, "deferred": 3, "closed": 4}
STATUS_BADGE = {
    "in_progress": "In Progress",
    "open": "Open",
    "blocked": "Blocked",
    "deferred": "Deferred",
    "closed": "Closed",
}


def load_jsonl(path: Path) -> list[dict[str, Any]]:
    records: list[dict[str, Any]] = []
    if not path.exists():
        return records
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if not line:
            continue
        try:
            records.append(json.loads(line))
        except json.JSONDecodeError as exc:
            raise SystemExit(f"{path}:{lineno}: invalid JSON: {exc}") from exc
    return records


def load_prs(path: Path | None) -> dict[str, list[dict[str, Any]]]:
    by_bead: dict[str, list[dict[str, Any]]] = {}
    if not path or not path.exists():
        return by_bead
    prs = json.loads(path.read_text(encoding="utf-8"))
    for pr in prs:
        body = pr.get("body") or ""
        for match in PR_BEAD_RE.finditer(body):
            tokens = re.findall(r"[A-Za-z0-9]+-[A-Za-z0-9.-]+", match.group(1))
            for bead_id in tokens:
                by_bead.setdefault(bead_id, []).append(pr)
    return by_bead


def md_escape(text: str) -> str:
    return text.replace("|", "\\|").replace("\n", " ").strip()


def gate_from_labels(labels: list[str]) -> str:
    gates = sorted(lbl.split(":", 1)[1] for lbl in labels if lbl.startswith("gate:"))
    return ", ".join(gates) if gates else "-"


def brief_link(title: str) -> str | None:
    m = TASK_NUM_RE.match(title)
    if not m:
        return None
    return f"tasks/{m.group(1)}.md"


def format_pr_links(bead_id: str, prs_by_bead: dict[str, list[dict[str, Any]]]) -> str:
    prs = prs_by_bead.get(bead_id, [])
    if not prs:
        return "-"
    parts = []
    for pr in sorted(prs, key=lambda p: p.get("number", 0)):
        num = pr.get("number")
        url = pr.get("html_url") or pr.get("url")
        state = pr.get("state", "").lower()
        merged = bool(pr.get("merged_at")) or state == "merged"
        tag = "merged" if merged else state or "open"
        parts.append(f"[#{num}]({url}) ({tag})")
    return ", ".join(parts)


def latest_note(bead: dict[str, Any]) -> str:
    if bead.get("status") == "closed" and bead.get("close_reason"):
        return md_escape(str(bead["close_reason"]))[:110]
    comments = bead.get("comments") or []
    if not comments:
        return "-"
    text = md_escape(str(comments[-1].get("text", "")))
    return text if len(text) <= 110 else text[:107] + "..."


def render_markdown(
    beads: list[dict[str, Any]],
    prs_by_bead: dict[str, list[dict[str, Any]]],
    repo: str,
    queue_sha: str | None,
) -> str:
    now = dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%d %H:%M UTC")
    counts = {k: 0 for k in ("in_progress", "open", "blocked", "deferred", "closed")}
    for b in beads:
        st = str(b.get("status", "open"))
        counts[st] = counts.get(st, 0) + 1

    def sort_key(b: dict[str, Any]):
        st = str(b.get("status", "open"))
        prio = int(b.get("priority", 2))
        title = str(b.get("title", ""))
        return (STATUS_ORDER.get(st, 9), prio, title)

    lines: list[str] = [
        "---",
        "title: Live research work queue",
        "---",
        "# Live research work queue",
        "",
        "Projected one-way at Pages build time from the orphan `beads-queue` branch (`.beads/issues.jsonl`) — no generated commits on `main`.",
        "",
        f"- **Updated:** {now}"
        + (f" · **Queue commit:** `{queue_sha[:12]}`" if queue_sha else ""),
        f"- **Totals:** {len(beads)} total · {counts['in_progress']} in progress · {counts['open']} open · {counts['blocked']} blocked · {counts['closed']} closed",
        "- **Agent workflow:** claim work atomically with `beads-q ready --json` and `beads-q update <id> --claim --actor <you>`. See [AGENTS.md](https://github.com/"
        + repo
        + "/blob/main/AGENTS.md) and [static research briefs](tasks.md).",
        "",
        "| Bead | Task | Gate | Priority | Status | Assignee | Issue | PRs | Latest note |",
        "| --- | --- | --- | --- | --- | --- | --- | --- | --- |",
    ]

    for b in sorted(beads, key=sort_key):
        bid = str(b.get("id", "?"))
        title = md_escape(str(b.get("title", "")))
        blink = brief_link(title)
        title_cell = f"[{title}]({blink})" if blink else title
        gate = gate_from_labels(b.get("labels") or [])
        prio = f"P{b.get('priority', 2)}"
        st_raw = str(b.get("status", "open"))
        st = STATUS_BADGE.get(st_raw, st_raw)
        assignee = md_escape(str(b.get("assignee") or "-"))
        ext = str(b.get("external_ref") or "")
        m = GH_REF_RE.match(ext)
        if m:
            num = m.group(1)
            issue_cell = f"[#{num}](https://github.com/{repo}/issues/{num})"
        else:
            issue_cell = md_escape(ext) if ext else "-"
        pr_cell = format_pr_links(bid, prs_by_bead)
        note_cell = latest_note(b)
        lines.append(
            f"| `{bid}` | {title_cell} | {gate} | {prio} | {st} | {assignee} | {issue_cell} | {pr_cell} | {note_cell} |"
        )

    lines.extend(
        [
            "",
            "---",
            "",
            "This page is generated automatically from `beads-queue` by `scripts/render_queue.py`. "
            "Compatibility claims remain evidence-gated in [the compatibility matrix](../compatibility/matrix.md).",
            "",
        ]
    )
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jsonl", type=Path, required=True, help="Path to .beads/issues.jsonl")
    parser.add_argument("--out", type=Path, required=True, help="Output Markdown path")
    parser.add_argument("--prs-json", type=Path, default=None, help="Optional JSON array of GitHub PRs")
    parser.add_argument("--repo", default="deepwatrcreatur/darwinbox", help="GitHub owner/repo")
    parser.add_argument("--queue-sha", default=None, help="Commit SHA of beads-queue")
    args = parser.parse_args()

    beads = load_jsonl(args.jsonl)
    prs_by_bead = load_prs(args.prs_json)
    content = render_markdown(beads, prs_by_bead, args.repo, args.queue_sha)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(content, encoding="utf-8")
    print(f"Rendered {len(beads)} beads to {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
