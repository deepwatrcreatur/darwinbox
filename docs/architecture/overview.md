# Candidate architecture

Status: **hypothesis**, not implemented.

```mermaid
flowchart TD
    A[Linux app launcher / CLI] --> B[Backend lifecycle & app discovery]
    B --> C[Reference Mac or VM]
    B --> D[Hosted XNU arm64]
    B --> E[Hosted x86 Darwin + AOT - research]
    C --> F[Darwin app / original frameworks]
    D --> F
    E --> F
    F --> G[Window discovery / capture / surface export]
    G --> H[Authenticated transport / metadata / buffer lifetime]
    H --> I[Independent Wayland toplevels]
    I --> J[KWin or other Wayland compositor]
    J --> K[Linux DRM / display / 4K monitors]
    I --> L[Input / clipboard / resize feedback]
    L --> G
```

## Responsibility boundary
- Host: physical GPU/display/network/audio/storage/input, desktop composition, output scaling, final window placement, lifecycle supervision.
- Darwin: application and framework ABI, launchd services, Mach IPC, AppKit/CoreAnimation, frameworks, build tools.
- Bridge: stable window identity, logical/pixel sizes, focus, geometry feedback, lifecycle, menus/dialogs, clipboard and input; buffer transport and synchronization.
- Backends: remote/reference Mac or VM with isolated graphics; hosted XNU on arm64; possible x86-64 hosted kernel plus translated applications. These are not interchangeable at kernel level.

## Graphics options
1. **Capture** — use public macOS capture APIs on a reference backend. Copy pixels, create one Linux xdg-toplevel per guest window; establish behavior under overlap, resize, modal dialogs and permissions. Do not confuse captured whole desktop with independent window export.
2. **Post-window render sharing** — identify actual window-level IOSurface and host GPU-backed allocation; investigate DMA-BUF FD export/import and fences. Explicitly separate aliasing of pages, render node resource handles, and a valid Wayland linux-dmabuf buffer. Verify modifier/stride/format, device identity, lifetime, damage, alpha, colorspace and synchronization.
3. **Compositor offload** — retain Apple's app-facing services but replace final composition where technically feasible. Investigate WindowServer dependencies, CoreAnimation layers, occlusion/visibility and input. Windows may consist of multiple surfaces; display scanout is not equivalent to a window buffer. No claim that replacing WindowServer is straightforward.
4. **API reimplementation** — Darling-inspired alternatives for selected components. Rebuilding Apple's entire private stack is not our initial goal.

## Proposed protocol requirements (not frozen)
Control messages: backend session, app bundle ID, opaque stable window ID, parent/modal relation, logical size, pixel size, scale, title, visibility/focus and damage. Data plane: copied frames initially; optional shared handle plus synchronization/fence with negotiated format/modifier; explicit acquire/release, invalidation on disconnect and bounded queues. On remote backend, handles cannot directly cross machines; use coded/copy transport. Host compositor owns placement; focus/text input must route only to intended guest window. Negotiate version and capabilities, authenticate endpoints and constrain privileges.

## Non-goals
No complete Mac desktop recreation, macOS kernel driver ecosystem duplication, hardware emulation as final product, proprietary redistribution, or production-ready isolation assertions. No automatic claim that Anathema's x86 kernel can be hosted by xnulinux; that is R01/R02.

See [decisions](../decisions/index.md) and [source audit](../research/upstream-audit.md).
