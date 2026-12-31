# Publishing and local setup

This is a public source-only repository. For a workspace that has not yet been pushed, clone the repository with your own authorized GitHub credentials and copy the supplied files into the clean checkout **without overwriting existing work**. Review git status/diff before committing, and do not force-push. Once main is updated, run python3 scripts/create-issues.py with gh authenticated for the repository; it checks titles to avoid duplicates. The eight briefs are also available in [the research queue](research/tasks.md).

For Pages select **Settings → Pages → Build and deployment → Source: GitHub Actions**. `.github/workflows/pages.yml` builds `/docs` with Jekyll and projects the live work queue from `beads-queue:.beads/issues.jsonl` into `docs/research/queue.md` at build time without committing generated files to `main`. `.github/workflows/beads-sync.yml` validates `beads-queue` hygiene and performs one-way status/label sync from `beads-queue` to linked GitHub Issues. No repository setting is changed automatically.

Nix shell is pinned to an exact nixpkgs revision. Nix is not available in the bootstrap author environment: run nix flake lock and nix develop --command python3 scripts/check_docs.py on a Nix host; verify on both target architectures before claiming reproducibility. Commit the generated lock when verified.
