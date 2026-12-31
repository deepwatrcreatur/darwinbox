# Darwinbox

**Research project — no application runner is implemented yet.**

Darwinbox explores running macOS applications as first-class Linux desktop applications, with Linux responsible for hardware, storage, networking, audio, desktop composition and display scaling. The motivating workload is Xcode and iOS development on NixOS, especially on x86-64 Ryzen desktops with 4K displays.

The long-term goal is to avoid virtual Mac hardware, not to recreate the macOS desktop. Preserve Apple application frameworks where viable. A VM or remote Mac is a useful reference and temporary backend, not the end goal.

## Start here

- [Research handbook](docs/index.md) — project knowledge base and Pages entry point.
- [AGENTS.md](AGENTS.md) — contributor/agent operating rules.
- [Roadmap](ROADMAP.md) — research gates, not delivery promises.
- [Architecture](docs/architecture/overview.md) — candidate backends and graphics boundaries.
- [Upstream source audit](docs/research/upstream-audit.md) — pinned source evidence, limitations and research links.
- [Compatibility matrix](docs/compatibility/matrix.md) — explicit unknowns.
- [Research tasks](docs/research/tasks.md) — eight independent workstreams (live agent queue in `beads-queue` via `beads-q`).
- [Issues](https://github.com/deepwatrcreatur/darwinbox/issues) — public mirror of research workstreams; agents claim work atomically via `beads-q` (see [AGENTS.md](AGENTS.md)).

## Development

Use `nix develop` (Nix with flakes enabled) for research tooling; it does not install Darwin, modify the running kernel, or fetch Apple binaries. The shells are pinned by `flake.lock` and verified on x86_64-linux; on aarch64-linux they are evaluated but not yet run ([R07](docs/research/nixos.md)). `nix develop .#kmod-aarch64` cross-compiles kernel modules (compile only) and `nix develop .#qemu-lab` provides QEMU. Run `python3 scripts/check_docs.py` to check local Markdown links. See [experiments](experiments/README.md) for isolated test rules.

## Boundaries

Experimental integration only; no claimed Xcode compatibility, zero-copy Wayland implementation, or safe production kernel isolation. Do not redistribute proprietary Apple material, credentials, personal data or unreviewed binary artifacts. Use lawfully obtained software and hardware; review applicable terms before experiments. Upstream licenses differ; no blanket relicensing of upstream code is implied.

