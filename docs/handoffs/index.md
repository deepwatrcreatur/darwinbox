# Agent handoffs

Each completed or paused assignment records a durable handoff using [the template](template.md), named `YYYY-MM-DD-issue-topic.md`. Link new entries here.

## Gate G1 — Architecture audits (2026-12-31)

- [2026-12-31 · #1 hosted XNU & x86-64 port boundary (R01, `dbox-33a`)](2026-12-31-01-hosted-xnu.md) — audit complete; 85/85 loader tests locally reproduced; x86-64 NO-GO pending gates G0–G4 ([PR #11](https://github.com/deepwatrcreatur/darwinbox/pull/11))
- [2026-12-31 · #2 Anathema translation & runtime (R02, `dbox-jnp`)](2026-12-31-02-anathema.md) — conditional go for standalone translator experiments; 3 Rust fixup tests locally reproduced; hard-gated on R01 ABI and x86 shared-cache risk ([PR #9](https://github.com/deepwatrcreatur/darwinbox/pull/9))
- [2026-12-31 · #3 IOSurface & DMA-BUF export (R03, `dbox-qif`)](2026-12-31-03-buffers.md) — no DMA-BUF export upstream; RADV refuses file-backed `USERPTR` (`EPERM`); 54/54 synthetic DMA-BUF & Wayland probe passes ([PR #13](https://github.com/deepwatrcreatur/darwinbox/pull/13))
- [2026-12-31 · #4 WindowServer & compositor offload (R04, `dbox-1cc`)](2026-12-31-04-windowserver.md) — prototype ScreenCaptureKit per-window capture first, post-window IOSurface second; R05 occlusion falsification test defined ([PR #12](https://github.com/deepwatrcreatur/darwinbox/pull/12))

## Gates G2–G3 — Reference experiments, packaging & benchmarks (2026-12-31)

- [2026-12-31 · #5 Seamless window prototype (R05, `dbox-6ys`)](2026-12-31-05-seamless.md) — two ScreenCaptureKit windows as independent `xdg-toplevel`s; R04 occlusion test passed (304 updates/10s covered, 0 foreign pixels); input to other apps blocked by missing permission; copied-frame baseline recorded ([PR #18](https://github.com/deepwatrcreatur/darwinbox/pull/18))
- [2026-12-31 · #6 Xcode and iOS dependencies (R06, `dbox-7x8`)](2026-12-31-06-xcode.md) — native Mac C and Swift **locally reproduced** on macOS 26.7.4 / SDK 26.5; Gates 2–7 **blocked/unknown** pending full `Xcode.app` ([PR #17](https://github.com/deepwatrcreatur/darwinbox/pull/17))
- [2026-12-31 · #7 NixOS packaging & isolation (R07, `dbox-0zb`)](2026-12-31-07-nixos.md) — `flake.lock` verified on x86_64, aarch64 evaluated only; R01 S1 `fki.ko`/`xnu.ko` cross-compile **locally reproduced**; module options proposed, not enabled ([PR #16](https://github.com/deepwatrcreatur/darwinbox/pull/16))
- [2026-12-31 · #8 4K fractional-scaling baselines (R08, `dbox-xqb`)](2026-12-31-08-benchmarks.md) — headless native baseline **locally reproduced**: exact scaling costs 4.1–4.3 ms across scales, 2× drawing adds 18–95% GPU time; physical TV, BenQ and macOS rows **blocked/unknown** ([PR #20](https://github.com/deepwatrcreatur/darwinbox/pull/20))
- [2027-01-01 · #5 signed producer app (R05, `dbox-6ys`)](2027-01-01-05-signed-producer.md) — `DarwinboxProducer.app` built, self-signed and installed on the reference Mac; grants pending; event posting to other apps not yet written
