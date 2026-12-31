# Compatibility matrix

Updated 2026-12-31 after Gate G1 source audits and local synthetic probes (R01–R04). **Unknown** / **Blocked** means no Darwinbox hosted-macOS runtime reproduction yet; upstream reports are separate from local proof. Record OS build, kernel, hardware/GPU, revisions, commands and result before updating.

| Scenario | External evidence | Darwinbox status |
| --- | --- | --- |
| ARM64 Linux + hosted XNU | xnulinux reports macOS 27 desktop and browsers | **Blocked/Unknown:** user-space `xnu.ko` loader logic **locally reproduced** (85/85 on x86-64 NixOS); boot blocked on disposable arm64 host ([R01](../research/hosted-xnu.md)) |
| AMD Ryzen x86-64 Linux + hosted XNU | pinned FKI code is arm64-specific | **No-go for implementation now:** requires new XNU x86-64 machine layer, FKI backend, and x86 payload; falsifiable gates G0–G4 ([R01](../research/hosted-xnu.md)) |
| Anathema 27.3 on x86-64 native/VM | upstream reports translated userspace and desktop; owner reports local attempt without acceleration | **Source-inspected / Blocked:** translator separable from installer, but tied to x86 shared-cache/dyld closure ([R02](../research/anathema.md)) |
| x86 AOT + hosted XNU | separate upstream implementations; composition unproved | **Blocked/Unknown (execution):** 3 synthetic Rust `link::` fixup tests **locally reproduced**; standalone translator conditional go, hosted execution gated on R01 ABI invariants ([R02](../research/anathema.md)) |
| Synthetic DMA-BUF sharing, fences & Wayland toplevels (x86-64 RADV & NVIDIA) | n/a | **Locally reproduced (2026-12-31):** same-GPU export/import/modifiers/fences pass (54 PASS, 5 UNSUP, 0 FAIL) and 2 headless weston toplevels complete commit/frame/release cycles; NVIDIA→AMD cross-GPU fails ([R03](../research/buffers.md)) |
| Hosted IOSurface pages used by host GPU | xnulinux PR #159 reports NVIDIA | **Blocked/Unknown (hosted):** `xnulinux` exports no DMA-BUF; RADV refuses file-backed `USERPTR` (`EPERM`, **locally reproduced** synthetic), so AMD hosts hypothesized to copy ([R03](../research/buffers.md)) |
| Per-window DMA-BUF from hosted macOS | not implemented at `e1aacf6` | **Blocked:** `XnuDisplay` publishes composited desktop scanout, not per-window surfaces ([R03](../research/buffers.md), [R04](../research/windowserver.md)) |
| Independent per-window capture under overlap (ScreenCaptureKit) | Apple ScreenCaptureKit public API | **Blocked/Unknown:** ranked #1 boundary to prototype; awaits R05 occlusion falsification test on reference Mac ([R04](../research/windowserver.md)) |
| Apple Silicon / Intel Mac reference backend | native apps on supported build; no Darwinbox bridge | Unknown |
| Linux AMD Mesa/Vulkan | host support is not proof of Darwin graphics path | Synthetic same-GPU DMA-BUF **locally reproduced**; hosted Darwin path **blocked/unknown** ([R03](../research/buffers.md)) |
| Linux NVIDIA/Intel Vulkan | upstream GPU bridge experiments; host-dependent | Synthetic NVIDIA DMA-BUF & host-pointer import **locally reproduced**; Intel **blocked/unknown** ([R03](../research/buffers.md)) |
| Xcode CLI / iOS SDK compile | no local Xcode test | Unknown |
| Xcode GUI / signing / device deployment | not inferred from desktop boot | Unknown |
| Simulator / SwiftUI previews | additional dependencies | Unknown |
| 4K native, 125/150/175/200% mixed DPI | no bridge benchmarks | Unknown |
| Wayland individual toplevels, clipboard/audio | design only | Headless weston synthetic DMA-BUF toplevels **locally reproduced** ([R03](../research/buffers.md)); live macOS bridge **unknown** |

References: [upstream audit](../research/upstream-audit.md), [R01 hosted XNU](../research/hosted-xnu.md), [R02 Anathema](../research/anathema.md), [R03 buffers](../research/buffers.md), [R04 WindowServer](../research/windowserver.md), [benchmark plan](../research/benchmarks.md).
