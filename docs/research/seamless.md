# R05: Seamless macOS windows on Wayland with a reference backend

- Issue: [#5](https://github.com/deepwatrcreatur/darwinbox/issues/5) · Bead `dbox-6ys` · Brief: [tasks/05.md](tasks/05.md) · Branch: `research/05-seamless-window`
- Date: 2026-12-31. Author: R05 research worker (Claude Code agent).
- Experiment: [experiments/05-seamless-window](../../experiments/05-seamless-window/README.md), with the wire protocol, commands and logs.
- Builds on [R04](windowserver.md) (what to test), [R03](buffers.md) (why frames are copied) and [R07](nixos.md#43-bridge-service) (service rules).

Labels are those of [AGENTS.md](../../AGENTS.md): **source-inspected**, **upstream-reported**, **locally reproduced**, **hypothesis**, **blocked/unknown**. A label at the start of a section, paragraph, list item or table covers all of it unless another label appears.

## Summary

1. **Two Mac windows run as two independent Linux windows (locally reproduced).** Each has its own title, ID, size, focus and lifetime. Frames come from ScreenCaptureKit on a reference Mac and are copied over an authenticated tunnel.
2. **R04's occlusion test passes (locally reproduced).** With window A fully covered on the Mac, its Linux window kept updating and showed no pixel of the covering window.
3. **Input works only with our own test app.** The reference Mac grants Screen Recording but not Accessibility or event posting. Controlling other applications is **blocked/unknown**.
4. **Raw copying carries one 1920×1080 window at the Mac's full 30 Hz, but one 4K window at only 9 frames per second (locally reproduced).** See [§5](#5-copied-frame-baseline).
5. **Public capture says what a window looks like, not what it is.** Sheets arrive without their parent, and a closed window can look the same as a hidden one ([§4](#4-unsupported-and-ambiguous-cases)).

**Verdict: application-level presentation is demonstrated for capture and window lifecycle, using a test app.** It is not yet a way to use real Mac applications.

## 1. Setup and permissions

### 1.1 Environment

**Locally reproduced:**

| | Linux host | Reference Mac |
| --- | --- | --- |
| System | NixOS x86_64, Linux 7.3.9 | macOS 26.7.4 (25G429) x86_64, System Integrity Protection on |
| Hardware | Ryzen 9 7950X3D | Core i7-6700, Radeon RX 460/560 4 GB |
| Display | Private headless sway 1.12, 3840×2160 at 60 Hz; weston 16.0 for a smoke test | One 3840×2160 display, 1× scale, **30 Hz** |
| Build | gcc from the pinned nixpkgs, `-Wall -Wextra -Werror` | Swift 6.3.3, Command Line Tools only |

**The Mac's display runs at 30 Hz, although `CGDisplayMode` reports 60.** `NSScreen.maximumFramesPerSecond` is 30, and a display link without any capture ticked at 30.0 per second (**locally reproduced**). No result here can exceed 30 new frames per second.

### 1.2 Control channel

**Locally reproduced**, as built and tested:

- **Path.** The producer listens on a Unix socket in a private directory. `rex forward` connects it to a Unix socket on the Linux host. No TCP port is opened on either machine.
- **Who may connect.** Only the same user (socket mode and a peer user ID check), and only with the token. Both sides prove knowledge of a fresh 32-byte token with HMAC-SHA256; the token is not sent over the bridge.
- **Tested refusals.** A wrong token ends the connection and maps nothing. A token file that others can read is refused.
- **Encryption** comes from the tunnel. The bridge protocol has none, so it must not run over a plain network connection.

This satisfies R07's rules on local sockets, peer checks, no session bus and no launcher files. Socket activation is not implemented.

### 1.3 Consent

**Locally reproduced.** Each capability needs an option on both sides and is off by default. The producer enforces it: a test client that sent keys without the grant was refused.

| Capability | Boundary |
| --- | --- |
| Capture | The macOS Screen Recording permission, and only windows of the process the producer started |
| Input, resize, close | `--allow-input` and `--input` |
| Clipboard | `--allow-clipboard` and `--clipboard`; text only, 64 KiB; can be revoked while running |

- Host text is sent only when the user presses Ctrl+V in a guest window. Focus alone sends nothing.
- After revocation or disconnect, guest text is no longer offered on the host.
- The Mac side uses a private pasteboard. Integration with the user's real pasteboard was deliberately not tested.

### 1.4 macOS permission state

**Locally reproduced** with the preflight calls, which do not prompt:

```text
screenCapture=true postEvent=false accessibility=false
RESULT authorized: SCShareableContent returned 40 windows, 1 displays
```

The process inherits this state from the tool that started it. Another Mac, or another way of starting the producer, can differ. If Screen Recording is missing, the producer exits with `blocked: Screen Recording is not granted` (**source-inspected**; not seen, because it was granted). No permission was requested, changed or bypassed.

## 2. Occlusion falsification test

[R04](windowserver.md#smallest-falsification-and-stop-rules) asks us to reject the independence claim if a covered window stops updating or shows another window's pixels. Window A draws a counter on a plain background. Window B has magenta and green stripes, which never occur in A.

**Locally reproduced.** The figures are from the [recorded run](../../experiments/05-seamless-window/results/2026-12-31-mac-e2e.txt):

| Phase | On the Mac's desktop, A's area shows | New counter values received | Pixels in B's colours | Other wrong pixels |
| --- | --- | --- | --- | --- |
| Uncovered, 5 s | 91.3% A, 0% B | 155 | 0 | 0 |
| **Covered by B, 10 s** | 98.9% B, 0% A | **304** | **0** | **0** |
| Uncovered again, 5 s | 91.3% A, 0% B | 154 | 0 | 0 |

- **Controls.** The second column is a separate composite of A and B on the Mac, so B really was painted over A. B's own frames contain over 600,000 pixels in its colours, so the detector works.
- **What "wrong pixels" covers.** B's colours are searched in the whole frame. Any other deviation is searched in A's plain area, which excludes the title bar, a 32-pixel margin and the counter strip.
- **The app kept drawing while covered.** A's display link continued at 30 Hz although AppKit reported the window as not visible. Whether real applications also continue, and whether capture is the reason, is **blocked/unknown**. An application that pauses when covered would show a still picture.

**Conclusion:** the independence claim was not falsified on this macOS build, GPU and app. ScreenCaptureKit remains the first choice, as R04 ranked it.

## 3. Window behaviour

**Locally reproduced** by 49 checks against the Mac; five consecutive runs passed before the final recorded one. sway supplied real Wayland focus, keyboard and pointer events from virtual devices.

| Behaviour | Result |
| --- | --- |
| Identity | Random ID per window and session. Kept across resize, title change, hide and minimize |
| Two windows | Separate toplevels, streams and queues. Resizing or closing one leaves the other alone |
| Resize from Linux | Guest answers with its real size; the old picture is scaled until the new one arrives, typically about 90 to 140 ms |
| Guest refuses or changes size | Linux follows the guest: a request for 300×200 gives 640×432 |
| Keyboard | Text reaches only the focused window |
| Pointer | Clicks at three points per window arrived within 1.5 pixels, also after resizing. Drag and scroll arrive |
| Close | Treated as a request. The guest can refuse, and the window stays |
| Hide or minimize in the guest | The Linux window disappears and returns with the same ID |
| Disconnect or tunnel loss | Both windows are removed at once. The presenter reconnects by itself, with new IDs |
| Held button at disconnect | Released by the producer |
| Slow client | At most 2 frames wait and 2 are in flight per window; the oldest are dropped |
| Window not visible on Linux | Transfer stops after 2 frames |
| Cleanup | After each `run.sh mac`: no process left on the Mac and its directory removed. No descriptor growth in the presenter after reconnecting |

**Input path.** The test app creates `NSEvent`s in its own process and delivers them to its own window. This tests our routing, coordinates and focus rules. It does not test macOS event injection.

**Activation.** The app never became active or key when asked to take focus from the background: `isKey=false` every time. Keys still arrived because they were delivered directly. macOS restricting background activation is the likely reason (**hypothesis**).

**Malformed input.** With address and undefined-behaviour sanitizers, 52 malformed or random streams ended the session cleanly, with no report and no window left.

### 3.1 Problems found while testing

**Locally reproduced**, now fixed and covered by checks. They matter to any later backend:

- **Resize feedback loop.** When the guest resized itself, the presenter took the older host size as a new request, and the two sides alternated. Only a new configure event may trigger a request, and a guest's own change must be accepted.
- **Stale window list.** Just after a resize, the polled list could still report the old size and undo it.
- **Closed windows linger.** "Missing from the window list" does not detect a close, see §4.
- **Clipboard outlived consent.** The guest's text stayed on offer after revocation.

**Not ours:** in rapid scripted resizing, sway sometimes repeated the client's previous size instead of sending the last one. A protocol trace showed that the final size was never sent to the client.

## 4. Unsupported and ambiguous cases

**Locally reproduced** unless marked:

| Case | What happens | Missing |
| --- | --- | --- |
| Sheet | Appears as an extra, unrelated toplevel. The parent's picture dims. It is not modal on Linux | Parent and modality are not in the window list we use |
| Context menu | Reported (window layer 101), **not shown** | Position relative to the parent, and a Wayland popup with a grab |
| Close, hide, minimize | All look like "not on screen". An app may keep a closed window, and then it is never reported as gone | Accessibility information or help from the app |
| Restoring a minimized window from Linux | Not possible, because its Linux window is gone | A separate way to list and restore such windows |
| Menu bar | Not shown. The test app has none | A design for global menus |
| Dialogs, popovers, tooltips, drag and drop | **Blocked/unknown**, not tested | |
| Title bar | The Mac's title bar is part of the picture. The presenter asks for no second one | Dragging it does not move the Linux window |
| Rounded corners, shadow | Corners are opaque; the shadow is left out | An agreed alpha convention |
| Retina, fractional scale, mixed monitors | **Blocked/unknown**. The code assumes 1× | A 2× display |
| Key repeat, input methods, hover, other buttons, horizontal scroll | Not implemented | |
| Protected content | **Blocked/unknown** | |

**Input to other applications** is **blocked/unknown** on this Mac: event posting and Accessibility are both denied. The bridge does not contain an injection path yet, so granting the permission is not enough.

## 5. Copied-frame baseline

**Locally reproduced.** Three runs of 60 s per row after a 30 s warm-up, one window measured, frames always full size and uncompressed. Each figure is the median of the three runs; all runs and stage times are in the [CSV](../../experiments/05-seamless-window/results/2026-12-31-metrics.csv), in [R08's format](benchmarks.md#result-format).

| Source, picture size | Shown per second | Interval between shown frames, p50 / p95 / p99 | Bridge time p95 | Dropped in 60 s | Data rate |
| --- | --- | --- | --- | --- | --- |
| Mac, 800×592 | 30.0 of 30 | 33.4 / 40.9 / 44.4 ms | 12.9 ms | 0 | 0.46 Gbit/s |
| Mac, 1920×1080 | 29.9 of 30 | 32.8 / 38.8 / 48.0 ms | 54 ms | 6 | 2.0 Gbit/s |
| **Mac, 3840×2160** | **9.3 of 30** | 107 / 118 / 142 ms | 185 ms | 1244 | 2.4 Gbit/s |
| Mac, 3840×2160, second 4K window also captured | 2.0 of 28 | 493 / 514 / 544 ms | 566 ms | 1560 | 0.54 Gbit/s |
| Local control, 800×592 | 60 of 60 | 16.7 / 16.8 / 17.1 ms | 0.6 ms | 0 | 0.9 Gbit/s |
| Local control, 1920×1080 | 60 of 60 | 16.7 / 17.0 / 17.5 ms | 2.2 ms | 0 | 4.0 Gbit/s |
| Local control, 3840×2160 | 60 of 60 | 16.6 / 17.3 / 18.1 ms | 8.4 ms | 0 | 15.9 Gbit/s |

**How to read it:**

- **Bridge time** runs from the capture callback on the Mac to the Wayland commit. It excludes the time macOS needs to capture. Guest times are converted with the fastest ping, so they can be wrong by up to 0.25 ms (small) to 9 ms (4K).
- **Local control** uses generated pictures and a local socket on the Linux host. It shows what the presenter can do without a Mac or a network. It is not macOS performance.
- **Copies.** Our code makes one copy per frame on Linux: socket to `wl_shm`. The producer writes directly from the capture surface. Copies inside macOS, the tunnel, the kernels and the compositor are not counted.
- GPU load, power and copies inside the compositor are recorded as `null`.

**What limits each case:**

- **The presenter is not the limit.** It handles 4K at 60 frames per second locally, using about 26% of one core.
- **One 4K window: the transfer.** Writing one 33 MB frame into the tunnel takes 103 ms; reading it from the capture surface takes 6 ms. Whether the link or the tunnel software sets this speed is **blocked/unknown**.
- **Two captured 4K windows: reading pixels back.** A separate 10 s profile showed 221 ms per frame for the pixel-buffer lock, and 6.5 ms with the second window closed. A shorter capture queue (3 instead of 8 buffers) also cut it, to 9 ms. Memory pressure on the 4 GB GPU is a plausible cause (**hypothesis**).
- So **a producer should stop capturing windows that Linux does not show.** Ours stops only the transfer.

**R08's target of 5 ms added at p95 is missed** at every size over the tunnel. The local control meets it up to 1920×1080.

**Input to visible change**, from sending a click on Linux to the presented frame that shows it, on one clock, 100 clicks at 1000×760: p50 63 ms, p95 84 ms, p99 104 ms. The local control gives 27, 34 and 35 ms. The Mac's 33 ms refresh is part of its figure.

**Not measured (blocked/unknown):** a 60 Hz guest, scaled output (125 to 200%), mixed monitors, a physical display, and a full-desktop capture for comparison.

The second-window rows were recorded with an earlier revision of the code, `b03f30d`, which was later amended and is not in the branch history. It differs in timing counters and in the measurement script, not in how frames are handled.

## 6. Consequences and next steps

**Hypothesis**, for review:

- **R04 / ADR-0003.** "Capture before deeper interception" holds. Keep public capture as the reference for how a window should look.
- **R08.** Use the CSV rows as the copied baseline. The next useful comparisons are damage-only transfer and compression, a 60 Hz guest display, and a physical Linux output.
- **Bridge protocol.** Four rules proved necessary and belong in a shared interface: an ID per window lifetime, a serial on every resize, a separate on-screen state, and acknowledgement at commit. This experiment's format is not a proposal for that interface; it needs an ADR.
- **Next smallest step.** The operator decides whether to grant Accessibility to a dedicated, signed producer. That single permission would allow a test of input, parent relations and close detection with a second app that does not cooperate.
- **Signed producer (2027-01-01), locally reproduced.** `DarwinboxProducer.app` is built, signed with a local self-signed certificate and installed on the reference Mac ([experiment README](../../experiments/05-seamless-window/README.md#signed-producer-app-reference-mac)). Its designated requirement names the identifier and the certificate leaf, so grants survive rebuilds. Started by LaunchServices it reports `screenCapture=false postEvent=false accessibility=false`: it inherits nothing, so both Screen Recording and Accessibility must be granted to it. `DBX_PRODUCER=app run.sh mac` stops at that check; the default mode still passes 49/49. The event-posting path for other applications is not written yet.

## 7. Limitations

- One Mac, one GPU, one macOS build, one display at 30 Hz, and one test app that we wrote.
- Linux tests used headless compositors. No physical monitor, KWin session or real input device was involved.
- The test app's picture is simple. It says nothing about text sharpness or colour accuracy.
- The capture pipeline inside macOS may copy frames. We count only the copies in our own code.
