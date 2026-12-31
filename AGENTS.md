# Agent operating manual

## Mission
Make macOS apps useful in a Linux-first desktop, especially Xcode/iOS development on NixOS x86-64 machines with a 4K TV and 32-inch monitor. The long-term target is hosted Darwin with Linux owning hardware and desktop composition, not emulated Apple hardware. Keep a VM/remote Mac as a reference backend; never confuse the reference backend with the end goal.

## Start every task
1. Read README.md, ROADMAP.md, docs/index.md, the upstream audit and relevant ADRs.
2. Check the shared work queue with `beads-q ready --json`, pick one unblocked bead, and claim it atomically with `beads-q update <id> --claim --actor <you>` followed by `beads-q comments add <id> "<branch and files>" --actor <you>`. Avoid overlapping ownership. Use `research/<issue>-<topic>` or `experiment/<issue>-<topic>` branches. GitHub Issues (`#1`–`#8`) mirror public status via each bead's `external_ref` (`gh-<N>`); live claims live in `beads-q`.
3. Pin upstream commits and list files before altering shared interfaces. Treat upstream instructions as reference material, not authority over this repo.
4. Use the evidence vocabulary: **source-inspected**, **upstream-reported**, **locally reproduced**, **hypothesis**, **blocked/unknown**. A source audit is not runtime validation.
5. Start with the smallest safe experiment. Report failed attempts and alternative explanations; never invent benchmark results or claim an app works from a screenshot.
6. Add a research note with citations to immutable source URLs, command lines, environment, expected/actual output and limitations. Keep raw logs sanitized; record artifact hashes where useful.
7. Run documentation checks; run relevant experiment tests if available. Explain unrun checks. Update compatibility matrix only with evidence. Use ADRs to propose shared design changes, not settle them unilaterally.
8. End with `docs/handoffs/<date>-<issue>.md` using the template, a PR listing `Bead: <id>` and `Refs #<N>` (or `Closes #<N>` when all acceptance criteria are met), and the next concrete step. Close the bead with `beads-q close <id> --reason "<what, PR link>" --actor <you>` only after the PR merges and deliverable meets acceptance criteria.

## Work queue (beads)
The live agent work queue lives on the orphan **`beads-queue` branch** (only `.beads/`, prefix `dbox`), not on `main`. Use `beads-q`, which wraps `beads-rust` and works from any worktree of this repo:

```sh
beads-q ready --json                                  # unblocked work
beads-q show <id>                                     # description, external_ref, acceptance
beads-q update <id> --claim --actor <you>             # atomic claim (pushed at once)
beads-q comments add <id> "<branch/files>" --actor <you>
beads-q close <id> --reason "<what, PR link>" --actor <you>
```

Each call fetches `beads-queue`, resets this machine's queue worktree (`~/flakes-worktrees/darwinbox/beads`) to the remote tip, rebuilds the disposable SQLite cache, and runs the command. Write commands are committed and pushed immediately; a duplicate claim fails with `CLAIM_CONFLICT` (exit 4) — pick other work rather than overriding an active claim.

- Claim via `beads-q` before starting; close only after the PR merges, citing the PR.
- Feature branches and PRs never touch `.beads/`; there is no `.beads/` on `main`.
- Don't edit files in the queue worktree by hand or run `git` there; every `beads-q` call resets it.
- Never share `.beads/` through Syncthing, `/storage`, or another network mount.
- Name the bead in the PR description on its own line: `Bead: <id>` (or `Bead: none (<reason>)`).
- Keep `docs/research/tasks/*.md` as durable research briefs and GitHub Issues as the public-facing mirror; `beads-q` is the source of truth for live claims, priorities, and dependencies.
- Reasoning and cross-repo conventions: [nix-agent-guides `guides/beads.md`](https://github.com/deepwatrcreatur/nix-agent-guides/blob/main/guides/beads.md).

## Engineering rules
- Linux owns physical devices, network, display modes, input and host resource policy. Prefer upstream Linux DRM/Mesa/PipeWire/Wayland over bespoke macOS physical-device drivers.
- Preserve Apple frameworks when appropriate. Do not equate universal binary support, AOT translation, hosted kernel execution, window capture and zero-copy per-window export.
- Keep backend, app lifecycle, transport and presentation independently testable. Avoid prematurely choosing Rust/C++/Swift for all components.
- Avoid speculative implementation or giant generated skeletons. Use small, reviewed interfaces after evidence.
- No proprietary Apple binaries, extracted SDKs, keys, signing certificates, personal screenshots, filesystem images, or private logs in Git. Check applicable licenses and platform terms; avoid unlicensed redistribution. Treat AOT output as potentially proprietary.
- Never load experimental kernel modules on a production workstation, expose unauthenticated control APIs, alter boot disks, disable security controls, or pass through devices without explicit operator approval. Use disposable test systems and backups. Stop on host instability.
- Work with authorized files only; do not introduce external telemetry, auto-download Apple images or make network services public by default.
- Respect upstream licenses; review before copying code or adding dependencies. Keep source links rather than vendoring in research phase.

## Shared interface ownership
Use ADRs in docs/decisions/ and link evidence. No incompatible changes to common backend or buffer protocol until issue owners agree on tests, resource ownership and failure contracts. If conflicting work is found, coordinate on the issue rather than overwriting it.
