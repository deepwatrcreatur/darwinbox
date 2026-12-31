# R04 — Where can Linux take over window composition?

**hypothesis** — Keep WindowServer and CoreAnimation intact. First test whether a permitted reference Mac can supply a complete window independently of its desktop position. Let Linux arrange those finished windows. Investigate an earlier hosted handoff only if it preserves those semantics.

**blocked/unknown** — No earliest reliable internal handoff has been established. This [R04 audit](tasks/04.md) has no Darwin execution, private implementation trace or performance result.

## Interception points

**hypothesis** — Conceptual alternatives. Arrows show data dependencies, not a claim about where Apple implements capture. The dashed paths need a producer.

```mermaid
flowchart LR
    A[AppKit and CA layer trees] --> W[WindowServer and guest rendering]
    W --> C[1 ScreenCaptureKit selected window]
    C --> B[Authenticated copied frames and metadata]
    B --> L[Wayland independent windows]
    W -.-> S[2 Complete post-window IOSurface if available]
    S -.-> L
    W --> D[3 XnuDisplay desktop swap]
    D --> F[One full-display view only]
    A -.-> T[4 Delegate layer composition and transactions]
    T -.-> L
    L --> I[Focus and geometry feedback]
    I --> W
```

## What the pin establishes

- **source-inspected** — [XnuDisplay publication](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L704-L722) checks BGRA layout and exact display dimensions. [Swap handling](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L1264-L1272) can publish a surface or call copySurface, including for an underlay. [BGRA rows](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L1778-L1790) go into scanout. Neither branch exports independently identified windows. An extra display plane supplies no window hierarchy.
- **upstream-reported** — [Display modes and readers](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/display.md#L15-L33) distinguish 2× density, display replug, dump and page publication. [VT presentation and input](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/display.md#L41-L61) describe a host GPU copy, VT-wide XnuInput routing and separate cursor. [GPU composition](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/production.md#L46-L55) still involves WindowServer.
- **source-inspected** — [XnuDrm doSurfaceMap](https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L488-L516) retains a task mapping and returns address, length and offset. These outputs establish neither window ownership nor a DMA-BUF FD.
- **blocked/unknown** — Whether a complete pre-desktop image exists for every frame, which layers it includes, and when a Linux reader can safely release it remain open. Cropping scanout cannot recover pixels replaced by an opaque foreground window.

## Ranked decision matrix

**hypothesis** — Rank by value for testing independent windows, then by how little guest behavior must change. Rank 3 is a useful control only.

| Rank and boundary | Evidence | Decision and disqualifier |
| --- | --- | --- |
| 1 · public capture | **upstream-reported** — Apple documents a [single-window filter](https://developer.apple.com/documentation/screencapturekit/sccontentfilter/init%28desktopindependentwindow%3A%29?language=objc). | **hypothesis** — Copy on the reference backend first. Reject independence if overlap leaks another window or breaks live content. |
| 2 · post-window export | **source-inspected** — XnuDrm maps memory as above. **blocked/unknown** — Complete window association and synchronization. | **hypothesis** — Earliest candidate that retains guest layer rendering. Require R03 identity and release evidence before promotion. |
| 3 · final scanout | **source-inspected** — Display dimensions and swap fallback above. | **hypothesis** — Keep as R08 desktop control. Exclude from seamless candidates even if direct publication is fast. |
| 4 · deeper delegation | **blocked/unknown** — No supported transaction, effect or hit-test contract identified in these paths. | **hypothesis** — Defer. Reconsider only with a supported interface and parity tests for animation, clipping, ordering and input. |

## Responsibility matrix

**hypothesis** — Each row proposes ownership and a test oracle. **blocked/unknown** — Availability of the corresponding guest signals on each target build.

| Concern | Guest authority | Bridge and Linux acceptance test |
| --- | --- | --- |
| **hypothesis** · Identity | Confirm live owner and window lifetime | Assign an opaque session ID per window lifetime. Keep across hide, resize and buffer rotation. Never key by title, surface address or recycled native ID. Retire on ambiguous reuse. |
| **hypothesis** · Layer tree | Resolve CA transactions, transforms, masks, video and animations | Animate two independently changing regions and clipped text. Require both regions in the right stacking order at a coherent revision before treating any surface as complete. |
| **hypothesis** · Visibility | Distinguish covered, hidden, minimized and destroyed | Test guest and host occlusion separately. Track freshness while covered. Suspend hidden/minimized delivery, revoke focus and demand a fresh full frame on restore. Silence alone cannot signal close. |
| **hypothesis** · Transients | Report parent, modality, anchor and dismissal | Use parented toplevels for dialogs and sheets, block the affected parent until dismissal. Use positioned popups for menus with valid grab serials when needed. Keep tooltips noninteractive. Reject orphan children and report missing global menus. |
| **hypothesis** · Appearance | Identify content bounds, alpha convention, shadow and color space | Compare translucent edges on light/dark backgrounds. Draw one shadow, exclude padding from input, flag baked desktop pixels or unresolved backdrop effects. |
| **hypothesis** · Interactive resize | Return accepted points, backing pixels, crop and frame revision | Coalesce requests, discard superseded frames, apply size and transform together. Convert damage outward to buffer pixels, repaint fully after gaps, scale changes or uncertain damage. |
| **hypothesis** · Lifecycle | Confirm creation, close veto, destruction and process exit | Map after configure and first valid frame. Treat close as a request. On confirmed exit or disconnect invalidate IDs, cancel input, drain releases and destroy children first. Reconnect with a new session. |

## Feedback and version gates

**upstream-reported** — [xdg-shell](https://wayland.app/protocols/xdg-shell) describes configure serials and popup positioning. [fractional-scale-v1](https://wayland.app/protocols/fractional-scale-v1) expresses preferred scale in 120ths. [viewporter](https://wayland.app/protocols/viewporter) maps a source rectangle to a surface destination. [Core Wayland](https://wayland.app/protocols/wayland) distinguishes pointer and keyboard focus.

- **hypothesis** — Linux owns placement. For an xdg-toplevel, initially commit without a buffer, choose a client size for unspecified dimensions, acknowledge the applicable configure before its buffer commit and correlate guest resize replies by generation. Avoid echoing unchanged guest geometry. Keep display mode fixed.
- **hypothesis** — At preferred scale 150/120, target 1000×750 pixels for 800×600 logical units with buffer scale 1 and viewport destination 800×600. Record actual backing separately. If the guest sends 1600×1200, map that source once. Without both extensions use integer scaling and mark fractional tests unsupported.
- **hypothesis** — For pointer coordinate x in a surface-local content interval [a,a+w), compute u=(x−a)/w. Map to crop pixel x₀+u·pixelWidth and guest point X₀+u·pointWidth using corresponding rectangles. Repeat for y, inverting only for opposite axis conventions. Apply inverse rotation first, reject padding and stale generations, round only at injection. Add guest origin only for a verified guest-global API. Test center and inset corners after monitor moves.
- **hypothesis** — Track pointer enter/leave, drag grab, scroll units and keyboard enter/leave per seat. Require matching live target, permission, guest activation acknowledgement and modal eligibility before forwarding keys. Never infer keyboard focus from hover. Cancel repeats, pressed state and grabs on revocation or loss. Test modifier translation, cursor duplication and IME separately. Disable input if targeting is ambiguous.
- **blocked/unknown** — Capture permission gives no evidence of authorized activation, resize or targeted input. Record OS build, SDK, consent state, protocol versions and compositor for every run. Recheck child enumeration, frame metadata and visibility transitions after updates. Private WindowServer identifiers, CA layouts and undocumented selectors carry high version risk. Fail closed on missing capabilities or protected content.

## Smallest falsification and stop rules

**hypothesis** — [R05](tasks/05.md) should use an authorized disposable reference session, authenticated transport and synthetic fixtures only. Capture A with a counter and corner targets into one titled toplevel, queue at most two pending frames and drop oldest on overflow. Establish ten visible counter changes. Cover A completely on the guest with distinct patterned B for ten more producer-confirmed changes. Keep host A visible. Compare counter progression and B contamination against the producer log. Repeat uncovered.

**hypothesis** — Stop the independence claim on any foreign pixel or no new A counter during the covered interval despite continuing production and healthy delivery. If the producer pauses or transport stalls, isolate with guest-side capture timestamps and mark inconclusive. Never substitute a desktop crop. Stop immediately on consent loss, wrong-target input, runaway resources or instability.

**hypothesis** — If that passes, expose B independently, alternate clicks and keys with recipient logs, resize A, hide/minimize and restore, open a sheet and menu, veto then accept close, interrupt transport and reconnect. Require correct recipients, stable live IDs, no stale replay and bounded cleanup. Record unsupported cases separately. Keep clipboard disabled without separate consent.

**hypothesis** — [R08](tasks/08.md) can baseline native Linux and full desktop independently. Admit the copy bridge only after R05 correctness, shared buffers only after R03. Follow the [benchmark plan](benchmarks.md) at 3840×2160, 60 Hz, 100/125/150/175/200%, then mixed outputs. Hold workload and logical content constant, log actual pixels and refresh, warm 30 s and repeat 60 s three times. Correlate input, capture, transfer, commit and presentation by frame ID. Report p50/p95/p99, drops, per-thread CPU, GPU, bandwidth, copies and fence waits.

**hypothesis** — Stop a run on wrong geometry, unbounded queue, thermal throttling or unstable refresh. With unsynchronized clocks or absent presentation feedback withhold end-to-end latency and report valid stage timings only. Separate mismatched resolutions. At 60 Hz flag missed 16.67 ms deadlines and added bridge p95 ≥5 ms for stage analysis before promotion. These are targets.

## Proposed ADR outline for coordinator review

**hypothesis** — Extend [ADR-0003](../decisions/0003-graphics.md) after review. Context is independent Linux placement while retaining guest semantics. Choose copied public capture provisionally, retain scanout as control and defer delegation. Accept copy cost and separate consent. Reopen on reproducible R05 failure or R08 cost attribution. Require [R03](tasks/03.md) to correlate window generation to allocation, planes, format, modifier, stride, device, acquire and release fences, reuse and teardown with copy instrumentation. Fall back to authorized capture on import failure.

## Reproduction

**locally reproduced** — NixOS x86-64, Linux 7.3.9, read-only source inspection. Expected the assigned pin and display versus mapping paths. Observed the exact pin, clean tracked upstream files and branches described above. No modules or guest launched.

```sh
u=../_upstream/xnulinux
git -C "$u" rev-parse HEAD
git -C "$u" status --short -uno
nl -ba "$u/kexts/XnuDisplay/XnuDisplay.cpp" | sed -n '704,722p;1264,1272p;1778,1790p'
nl -ba "$u/kexts/XnuDrm/XnuDrm.cpp" | sed -n '488,516p'
nl -ba "$u/docs/display.md" | head -61
nl -ba "$u/docs/production.md" | sed -n '46,55p'
```
