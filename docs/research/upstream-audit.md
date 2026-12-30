# Initial upstream audit

Date: 2026-12-30. Scope: read repository trees, individual source files at the revisions below, and selected upstream discussion; no builds, execution or independent runtime reproduction. This is a targeted audit, not a comprehensive code/security review. Re-check source on updates.

Evidence vocabulary: **source-inspected** (a code path/build declaration was read); **upstream-reported** (maintainer documentation or PR test result); **locally reproduced** (Darwinbox experiment, none yet); **hypothesis** (candidate design); **unknown/blocked** (evidence insufficient).

## xnulinux — hosted kernel and Linux GPU integration

Pinned [revision e1aacf6ce3018139ac3457b0e540056818fd3af1](https://github.com/AFK-surf/xnulinux/commit/e1aacf6ce3018139ac3457b0e540056818fd3af1).

| Claim | Evidence and limitation |
| --- | --- |
| Hosted XNU is currently ARM64-oriented, not a general x86-64 runtime. **Source-inspected** | [fki_arm64.c L1–50](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L1-L50) uses ARM execution capabilities including PAC; [linux64_abi.h L20–110](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L20-L110) defines the host ABI for the ARM machine layer. [xnu_main.c L69–205](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L69-L205) shows EL0 mode, PAC state and hosted framebuffer management. Port inventory is still needed. |
| macOS userspace boots alongside Linux through hosted XNU and FKI. **Upstream-reported; source consistent** | [README](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/README.md) reports macOS 27 desktop, browsers and ARM64 hosts. Source module/ABI boundaries above support the stated design; we have not booted it. |
| GPU user clients forward operations to Linux, not physical macOS device drivers. **Source-inspected** | [XnuDrm.cpp L2–65](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L2-L65) links user clients, host calls, mapped pages and xnudrmd. [production.md L46–75](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/production.md#L46-L75) documents a Mesa/Venus/virglrenderer path and reports compute and WindowServer composition tests; not a performance guarantee. |
| IOSurface-backed sharing is more advanced than a full copy-only path. **Source-inspected + reported** | [XnuDrm.cpp L488–562](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L488-L562) shows surface mapping and method dispatch. [Merged PR #159](https://github.com/AFK-surf/xnulinux/pull/159) describes and changes foreign-page mapping, guest-blob wiring, host-pointer Vulkan imports and copy fallback, with NVIDIA tests reported by author. An anonymous mmap FD is NOT necessarily a DMA-BUF export or a Wayland-ready buffer. |
| Existing XnuDisplay still deals with display-level scanout. **Source-inspected** | [XnuDisplay.cpp L3–28](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L3-L28) describes framebuffer swap/copy path. [IOSurface bench L23–92](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/test/test_iosurface_bench.mm#L23-L92) creates IOSurface textures and measures copy-related operations. Older production doc's 2–5 ms copy observation is context-specific and may predate PR #159; retest rather than generalize. |

Open: actual supported kernels, aarch64 host/guest page sizes, injection and security boundaries, x86 execution backend, per-window export/modifier/fence ownership and performance. Other developer discussion: [remote rendering PR #113](https://github.com/AFK-surf/xnulinux/pull/113) (follow-up source to inspect), [release history](https://github.com/AFK-surf/xnulinux/releases).

## Anathema — x86-64 macOS 27 and AOT

Pinned [revision 4cd23669865439abbe6864dbc5779a468e2086c4](https://github.com/summythq/anathema/commit/4cd23669865439abbe6864dbc5779a468e2086c4).

| Claim | Evidence and limitation |
| --- | --- |
| Recompiles arm64/arm64e Mach-O into x86-64. **Source-inspected** | [m27aot main.rs L1–38](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/main.rs#L1-L38), [decode.rs](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/decode.rs), [lift.rs L1–44](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/lift.rs#L1-L44). Decoder/lifter and output builder support a real AOT implementation, not a general Linux app loader. |
| Translated code needs Darwin ABI compatibility including native x86 libraries and runtime support. **Source-inspected** | [bridge.rs L1–155](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/bridge.rs#L1-L155) maps calling conventions, structs and variadics; [lift.rs L190–215](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/lift.rs#L190-L215) maps commpage assumptions; [main.rs L116–154](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/main.rs#L116-L154) builds runtime objects. |
| Native x86 kernel/KDK artifacts and x86 shared cache are reused, not translated out of existence. **Upstream-reported; source consistent** | [architecture guide](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/ARCHITECTURE.md) and [Linux pipeline guide](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/docs/m27-linux.md). This bootloader/installer is not a hosted kernel; combining requires new work. |
| Version 27.3 desktop works in some environments; acceleration support experimental. **Upstream-reported** | [README](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/README.md), [project progress](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/PROGRESS.md), [issues](https://github.com/summythq/anathema/issues). Owner separately reports trying 27.3 on desktop without GPU acceleration. No universal app compatibility or Xcode claim. |

Open: whether standalone translator and runtime are reusable/licensable, ABI correctness tests for mixed translated/native code, SDK requirements, dependence on dwindling x86 components, app updates/JIT/plugins/entitlements. A future ARM-only kernel or libraries could invalidate assumptions. Do not fetch or redistribute Apple's binary inputs.

## Darling — user-space compatibility alternative

Pinned [revision 1e9c3e86a47fb63fe58f64cc7d58509545d8b0df](https://github.com/darlinghq/darling/commit/1e9c3e86a47fb63fe58f64cc7d58509545d8b0df).

- **Source-inspected:** [mldr.c L148–162](https://github.com/darlinghq/darling/blob/1e9c3e86a47fb63fe58f64cc7d58509545d8b0df/src/startup/mldr/mldr.c#L148-L162) explains and implements the Mach-O/dyld loader boundary; [mldr build](https://github.com/darlinghq/darling/blob/1e9c3e86a47fb63fe58f64cc7d58509545d8b0df/src/startup/mldr/CMakeLists.txt#L9-L22) builds darlingserver RPC integration.
- **Source-inspected:** [.gitmodules](https://github.com/darlinghq/darling/blob/1e9c3e86a47fb63fe58f64cc7d58509545d8b0df/.gitmodules) lists Cocotron (L244–246), darlingserver (L376–378), dyld (L388–390) and Metal (L448–450); [src/CMakeLists.txt L333–343](https://github.com/darlinghq/darling/blob/1e9c3e86a47fb63fe58f64cc7d58509545d8b0df/src/CMakeLists.txt#L333-L343) builds server. This evidence supports a loader/server/reimplementation approach, not native execution of every Apple framework.
- **Upstream-reported:** [README](https://github.com/darlinghq/darling/blob/1e9c3e86a47fb63fe58f64cc7d58509545d8b0df/README.md) describes Mach IPC/Darwin syscall services, AppKit reimplementation and initial Metal/Vulkan backend. Submodule implementations were not exhaustively audited. No Xcode compatibility implied. See [developer issues](https://github.com/darlinghq/darling/issues).

## Waydroid — Linux desktop integration analogy

Pinned [revision c75abd082a028ab58d0cba1d450ebe919dde8dc0](https://github.com/waydroid/waydroid/commit/c75abd082a028ab58d0cba1d450ebe919dde8dc0).

- **Source-inspected:** [session_manager.py L51–66](https://github.com/waydroid/waydroid/blob/c75abd082a028ab58d0cba1d450ebe919dde8dc0/tools/actions/session_manager.py#L51-L66) discovers the host Wayland socket; [lxc.py L40–81](https://github.com/waydroid/waydroid/blob/c75abd082a028ab58d0cba1d450ebe919dde8dc0/tools/helpers/lxc.py#L40-L81) configures devices including Binder for an Android LXC environment.
- **Source-inspected:** [app_manager.py L62–90](https://github.com/waydroid/waydroid/blob/c75abd082a028ab58d0cba1d450ebe919dde8dc0/tools/actions/app_manager.py#L62-L90) handles session/app launch and reads multiwindow property. Do not infer perfect per-toplevel behavior: [issue #234](https://github.com/waydroid/waydroid/issues/234) discusses limitations. It is a lifecycle/desktop-integration reference, not a Darwin implementation.
- Compare [Distrobox](https://github.com/89luca89/distrobox), [WSLg](https://github.com/microsoft/wslg), [Qubes GUI](https://github.com/QubesOS/qubes-gui-daemon), [WinApps](https://github.com/winapps-org/winapps), [Looking Glass](https://github.com/gnif/LookingGlass). These are follow-up references, not audited compatibility claims.

## Protocols and platform references (follow-up)
- [Wayland protocols](https://gitlab.freedesktop.org/wayland/wayland-protocols): xdg-shell, fractional-scale-v1, viewporter, linux-dmabuf, linux-drm-syncobj; validate compositor support and protocol versions.
- [Linux DMA-BUF](https://docs.kernel.org/driver-api/dma-buf.html), [Vulkan external memory](https://registry.khronos.org/vulkan/specs/latest/man/html/VK_EXT_external_memory_host.html).
- [Apple ScreenCaptureKit](https://developer.apple.com/documentation/screencapturekit), [IOSurface](https://developer.apple.com/documentation/iosurface), [XNU](https://github.com/apple-oss-distributions/xnu), [Xcode](https://developer.apple.com/xcode/).
- Review Apple's applicable software license terms and upstream/component licenses before distribution; this audit is not legal advice.

## Key falsifiable hypotheses
H1: a reference Mac can export individually identified, interactive windows to a Wayland compositor. H2: hosted XNU can reuse Linux GPU drivers without full-desktop pixel copying. H3: GPU page sharing can be extended to per-window export with correct synchronization. H4: x86 hosted execution plus AOT can satisfy required macOS ABI on Ryzen. H5: Xcode build tooling is viable before Simulator/IDE. No hypothesis is established by the above audit.
