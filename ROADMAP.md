# Roadmap

Dates and effort below are planning estimates, not promises. Research is the current phase.

| Gate | Output and acceptance | Dependencies |
| --- | --- | --- |
| G0 — bootstrap | Charter, source audit, docs checks, eight task briefs | none |
| G1 — architecture audits (2–6 engineer-weeks, parallel) | Hosted kernel/x86 boundary, AOT dependencies, graphics and window composition source maps; exact revisions and unknowns | R01–R04 |
| G2 — reference experiments (1–3 engineer-months) | One native Linux window presenting a permitted remote/reference Mac app, input/resizing and measurement; known-good baseline | R05, R08 |
| G3 — dev workflow | CLI hello-world iOS SDK build, signing/device deployment dependency inventory; safe reproducible shell/module packaging plan | R06, R07 |
| G4 — integrated hosted prototype (months, highly uncertain) | arm64 hosted app, independent window lifecycle, authenticated bridge, copy-path measurements; x86 feasibility decision | G1–G3 |
| G5 — accelerated presentation | Per-window buffer/fence lifetime, correct clipping/occlusion, 4K scaling benchmarks and regression tests | R03/R04/R08, G4 |
| G6 — Xcode | IDE, build, signing, device and Simulator independently tested, not implied by app launch | G3–G5 |

## Priorities
Run R01/R02/R03/R04/R06/R07/R08 investigation in parallel; R05 can start with a reference backend independently. Prioritize xcodebuild separately from Simulator. Do not make the x86 port a prerequisite for the window bridge; do not start it before R01/R02 evidence. Optimize only after establishing comparable baseline.

## Decision checkpoints
- Can hosted XNU boot reliably on supported arm64 in an isolated host? Can an x86 execution mechanism support required Apple ABI semantics?
- Can translated binaries run with required x86 Darwin libraries independently of Anathema's installer?
- Can a supported window API yield individual surfaces, including occluded or minimized windows? Can GPU buffers really be exported rather than copied?
- Can we build/sign a trivial iOS project? Does Simulator run without additional virtualization or private dependencies?
- Are security and licensing constraints compatible with the proposed deployment?

Stop or revise scope when any gate fails; record negative results. No production distribution until isolation and licensing are reviewed.
