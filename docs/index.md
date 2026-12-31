---
title: Darwinbox research handbook
---
# Darwinbox research handbook

Research into making macOS applications first-class Linux applications. This site is the persistent project memory, not a working product announcement.

- [Architecture and graphics paths](architecture/overview.md)
- [Backend strategy for Linux-first iOS development](architecture/ios-backend-strategy.md) — Xcode, Apple Silicon, Hackintosh, Anathema, and hosted XNU trade-offs
- [Pinned upstream source audit](research/upstream-audit.md)
- [Live research work queue](research/queue.md) — auto-projected from `beads-queue` at Pages build time
- [Research tasks](research/tasks.md)
- Gate G1 audits: [R01 Hosted XNU & x86-64 boundary](research/hosted-xnu.md) · [R02 Anathema AOT](research/anathema.md) · [R03 IOSurface & DMA-BUF](research/buffers.md) · [R04 WindowServer & offload](research/windowserver.md)
- Gates G2–G3 experiments & baselines: [R05 Seamless window prototype](research/seamless.md) · [R06 Xcode & iOS dependencies](research/xcode-dependencies.md) · [R07 NixOS packaging & isolation](research/nixos.md) · [R08 Fractional-scaling baselines](research/benchmark-results.md)
- [Publishing and local setup](publishing.md)
- [4K scaling and measurement plan](research/benchmarks.md)
- [Xcode capability ladder](research/xcode.md)
- [Compatibility matrix](compatibility/matrix.md)
- [Decisions](decisions/index.md)
- [Agent handoffs](handoffs/index.md)

[Repository](https://github.com/deepwatrcreatur/darwinbox) · [Issue tracker](https://github.com/deepwatrcreatur/darwinbox/issues) · [Roadmap on GitHub](https://github.com/deepwatrcreatur/darwinbox/blob/main/ROADMAP.md)

Evidence labels and research standards are described in [the audit](research/upstream-audit.md). GitHub Pages: use Settings → Pages → Deploy from a branch, select main and /docs after the first commit. This requires a repository administrator; configuration is not assumed to be active. Only public research notes belong here.
