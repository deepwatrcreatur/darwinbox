#!/usr/bin/env python3
"""Check relative Markdown links in the research workspace (not network URLs)."""
import re
from pathlib import Path
root = Path(__file__).resolve().parents[1]
errors = []
for doc in sorted(root.rglob("*.md")):
    if any(part in {".git", ".direnv", "work"} for part in doc.relative_to(root).parts):
        continue
    for target in re.findall(r"(?<!!)\[[^\]]+\]\(([^\s)]+)\)", doc.read_text(encoding="utf-8")):
        if re.match(r"^[a-zA-Z][a-zA-Z0-9+.-]*:", target) or target.startswith("#"):
            continue
        relative = target.split("#", 1)[0]
        if relative and not (doc.parent / relative).exists():
            errors.append(f"{doc.relative_to(root)}: broken link {target}")
if errors:
    print("\n".join(errors))
    raise SystemExit(1)
print("Relative Markdown links OK")
