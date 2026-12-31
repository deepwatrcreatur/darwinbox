#!/usr/bin/env python3
"""Validate beads-queue hygiene and one-way sync beads -> GitHub Issues.

Single source of truth: `beads-queue:.beads/issues.jsonl`.
Never writes back to `beads-queue` or `main`.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

GH_REF_RE = re.compile(r"^gh-(\d+)$")

STATUS_LABEL_MAP = {
    "open": "status:open",
    "in_progress": "status:in-progress",
    "blocked": "status:blocked",
    "deferred": "status:deferred",
    "closed": "status:closed",
}

MANAGED_LABEL_SPECS = {
    "status:open": ("0e8a16", "Unclaimed bead on beads-queue"),
    "status:in-progress": ("fbca04", "Claimed and active on beads-queue"),
    "status:blocked": ("d93f0b", "Blocked on beads-queue"),
    "status:deferred": ("cfd3d7", "Deferred on beads-queue"),
    "status:closed": ("6f42c1", "Closed on beads-queue"),
}
GATE_COLOR = "1d76db"


def load_beads(jsonl_path: Path) -> list[dict[str, Any]]:
    beads: list[dict[str, Any]] = []
    for lineno, raw in enumerate(jsonl_path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if not line:
            continue
        try:
            obj = json.loads(line)
        except json.JSONDecodeError as exc:
            raise SystemExit(f"{jsonl_path}:{lineno}: invalid JSON: {exc}") from exc
        if not isinstance(obj, dict) or not obj.get("id"):
            raise SystemExit(f"{jsonl_path}:{lineno}: missing bead id")
        beads.append(obj)
    return beads


def validate_hygiene(beads: list[dict[str, Any]]) -> list[str]:
    errors: list[str] = []
    seen: set[str] = set()
    for b in beads:
        bid = str(b["id"])
        if bid in seen:
            errors.append(f"duplicate bead id: {bid}")
        seen.add(bid)

    adj: dict[str, list[str]] = {bid: [] for bid in seen}
    for b in beads:
        bid = str(b["id"])
        for dep in b.get("dependencies") or []:
            target = str(dep.get("depends_on_id") or "")
            if not target:
                continue
            if target not in seen:
                errors.append(f"dangling dependency: {bid} -> {target}")
            elif dep.get("type", "blocks") in ("blocks", "parent-child"):
                adj[bid].append(target)

    # Detect dependency cycles via 3-color DFS
    color: dict[str, int] = {}

    def dfs(node: str, stack: list[str]) -> None:
        color[node] = 1
        stack.append(node)
        for nxt in adj.get(node, []):
            st = color.get(nxt, 0)
            if st == 1:
                cycle = " -> ".join(stack[stack.index(nxt) :] + [nxt])
                errors.append(f"dependency cycle: {cycle}")
            elif st == 0:
                dfs(nxt, stack)
        stack.pop()
        color[node] = 2

    for bid in sorted(seen):
        if color.get(bid, 0) == 0:
            dfs(bid, [])

    return errors


class GitHubClient:
    def __init__(self, repo: str, token: str, dry_run: bool = False):
        self.repo = repo
        self.token = token
        self.dry_run = dry_run
        self.base = f"https://api.github.com/repos/{repo}"

    def request(self, method: str, path: str, payload: dict[str, Any] | None = None) -> Any:
        url = path if path.startswith("https://") else f"{self.base}{path}"
        headers = {
            "Accept": "application/vnd.github+json",
            "User-Agent": "darwinbox-beads-sync",
            "X-GitHub-Api-Version": "2022-11-28",
        }
        if self.token:
            headers["Authorization"] = f"Bearer {self.token}"
        data = None
        if payload is not None:
            data = json.dumps(payload).encode("utf-8")
            headers["Content-Type"] = "application/json"
        req = urllib.request.Request(url, data=data, headers=headers, method=method)
        try:
            with urllib.request.urlopen(req, timeout=20) as resp:
                body = resp.read().decode("utf-8")
                return json.loads(body) if body else None
        except urllib.error.HTTPError as exc:
            detail = exc.read().decode("utf-8", errors="replace")
            raise RuntimeError(f"GitHub API {method} {url} failed ({exc.code}): {detail}") from exc

    def paginate(self, path: str) -> list[dict[str, Any]]:
        results: list[dict[str, Any]] = []
        page = 1
        sep = "&" if "?" in path else "?"
        while True:
            batch = self.request("GET", f"{path}{sep}per_page=100&page={page}")
            if not batch:
                break
            results.extend(batch)
            if len(batch) < 100:
                break
            page += 1
        return results

    def ensure_label(self, existing: set[str], name: str, color: str, desc: str) -> None:
        if name in existing:
            return
        if self.dry_run:
            print(f"[dry-run] create label {name!r} (#{color})")
            existing.add(name)
            return
        self.request("POST", "/labels", {"name": name, "color": color, "description": desc})
        existing.add(name)
        print(f"Created label {name!r}")


def desired_managed_labels(bead: dict[str, Any]) -> set[str]:
    status = str(bead.get("status", "open"))
    labels: set[str] = set()
    if status in STATUS_LABEL_MAP:
        labels.add(STATUS_LABEL_MAP[status])
    for lbl in bead.get("labels") or []:
        if isinstance(lbl, str) and lbl.startswith("gate:"):
            labels.add(lbl)
    return labels


def is_managed_label(name: str) -> bool:
    return name in MANAGED_LABEL_SPECS or name.startswith("gate:")


def sync_issues(beads: list[dict[str, Any]], gh: GitHubClient) -> int:
    existing_labels = {lbl["name"] for lbl in gh.paginate("/labels")}
    raw_issues = gh.paginate("/issues?state=all")
    issues_by_num = {
        int(iss["number"]): iss for iss in raw_issues if "pull_request" not in iss
    }

    changes = 0
    for bead in beads:
        bid = str(bead["id"])
        ext = str(bead.get("external_ref") or "")
        m = GH_REF_RE.match(ext)
        if not m:
            continue
        num = int(m.group(1))
        issue = issues_by_num.get(num)
        if not issue:
            print(f"WARNING: bead {bid} references missing GitHub issue #{num}", file=sys.stderr)
            continue

        want_managed = desired_managed_labels(bead)
        for lbl in sorted(want_managed):
            if lbl in MANAGED_LABEL_SPECS:
                color, desc = MANAGED_LABEL_SPECS[lbl]
            else:
                color, desc = GATE_COLOR, f"Roadmap gate label mirrored from beads-queue ({lbl})"
            gh.ensure_label(existing_labels, lbl, color, desc)

        current_labels = {lbl["name"] for lbl in issue.get("labels") or []}
        preserved = {lbl for lbl in current_labels if not is_managed_label(lbl)}
        target_labels = preserved | want_managed

        want_state = "closed" if bead.get("status") == "closed" else "open"
        current_state = str(issue.get("state", "open"))

        patch: dict[str, Any] = {}
        if target_labels != current_labels:
            patch["labels"] = sorted(target_labels)
        if want_state != current_state:
            patch["state"] = want_state

        if not patch:
            continue

        changes += 1
        if gh.dry_run:
            print(f"[dry-run] issue #{num} ({bid}): PATCH {json.dumps(patch)}")
        else:
            gh.request("PATCH", f"/issues/{num}", patch)
            print(f"Updated issue #{num} ({bid}): {json.dumps(patch)}")

        if want_state != current_state:
            if want_state == "closed":
                reason = bead.get("close_reason") or "Closed in beads-queue"
                msg = f"Synced from `beads-queue` (`{bid}`): closed — {reason}"
            else:
                assignee = bead.get("assignee") or "unassigned"
                msg = f"Synced from `beads-queue` (`{bid}`): reopened (`status={bead.get('status')}`, assignee `{assignee}`)"
            if gh.dry_run:
                print(f"[dry-run] issue #{num} ({bid}): COMMENT {msg}")
            else:
                gh.request("POST", f"/issues/{num}/comments", {"body": msg})
                print(f"Commented on issue #{num} ({bid})")

    print(f"Reconciliation complete: {changes} issue update(s)")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jsonl", type=Path, required=True, help="Path to .beads/issues.jsonl")
    parser.add_argument("--repo", default=os.environ.get("GITHUB_REPOSITORY", "deepwatrcreatur/darwinbox"))
    parser.add_argument("--check-only", action="store_true", help="Only validate beads-queue hygiene")
    parser.add_argument("--dry-run", action="store_true", help="Compute GitHub Issue updates without applying them")
    args = parser.parse_args()

    beads = load_beads(args.jsonl)
    errors = validate_hygiene(beads)
    if errors:
        print("beads-queue hygiene check FAILED:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1
    print(f"beads-queue hygiene OK ({len(beads)} beads, 0 duplicate IDs, 0 dangling deps, 0 cycles)")

    if args.check_only:
        return 0

    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN") or ""
    if not token and not args.dry_run:
        print("ERROR: GITHUB_TOKEN is required when not using --dry-run/--check-only", file=sys.stderr)
        return 2
    gh = GitHubClient(args.repo, token, dry_run=args.dry_run)
    return sync_issues(beads, gh)


if __name__ == "__main__":
    raise SystemExit(main())
