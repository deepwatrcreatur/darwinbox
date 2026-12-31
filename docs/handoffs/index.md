# Agent handoffs

Each completed or paused assignment records a durable handoff using [the template](template.md), named `YYYY-MM-DD-issue-topic.md`. Link new entries here.

## Gate G1 — Architecture audits (2026-12-31)

- [2026-12-31 · #1 hosted XNU & x86-64 port boundary (R01, `dbox-33a`)](2026-12-31-01-hosted-xnu.md) — audit complete; 85/85 loader tests locally reproduced; x86-64 NO-GO pending gates G0–G4 ([PR #11](https://github.com/deepwatrcreatur/darwinbox/pull/11))
- [2026-12-31 · #2 Anathema translation & runtime (R02, `dbox-jnp`)](2026-12-31-02-anathema.md) — conditional go for standalone translator experiments; 3 Rust fixup tests locally reproduced; hard-gated on R01 ABI and x86 shared-cache risk ([PR #9](https://github.com/deepwatrcreatur/darwinbox/pull/9))
- [2026-12-31 · #3 IOSurface & DMA-BUF export (R03, `dbox-qif`)](2026-12-31-03-buffers.md) — no DMA-BUF export upstream; RADV refuses file-backed `USERPTR` (`EPERM`); 54/54 synthetic DMA-BUF & Wayland probe passes ([PR #13](https://github.com/deepwatrcreatur/darwinbox/pull/13))
- [2026-12-31 · #4 WindowServer & compositor offload (R04, `dbox-1cc`)](2026-12-31-04-windowserver.md) — prototype ScreenCaptureKit per-window capture first, post-window IOSurface second; R05 occlusion falsification test defined ([PR #12](https://github.com/deepwatrcreatur/darwinbox/pull/12))
