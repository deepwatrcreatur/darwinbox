# Experiment 05: seamless macOS windows on Wayland

Evidence for [docs/research/seamless.md](../../docs/research/seamless.md) (issue #5, Bead `dbox-6ys`). Each window of an authorized macOS app becomes its own `xdg_toplevel` on Linux. Frames are **copied**, not shared.

This is a prototype with a test app that we wrote. It does not run or control arbitrary Mac applications.

## Architecture

```mermaid
flowchart LR
    subgraph Mac[Reference Mac]
        F[fixture process: windows A and B] -->|ScreenCaptureKit, one stream per window| P[producer]
        P -->|input as JSON lines on stdin| F
    end
    P <-->|Unix socket, mode 0600| T[rex forward tunnel]
    T <-->|Unix socket, mode 0600| L
    subgraph Linux
        L[presenter] -->|one xdg_toplevel per window, wl_shm| C[Wayland compositor]
        C -->|focus, keys, pointer, resize, close| L
    end
```

| File | Role |
| --- | --- |
| `mac/main.swift` | Permission check, private socket, token, starts and stops the fixture |
| `mac/Session.swift` | Window discovery, capture streams, bounded queues, input routing |
| `mac/Fixture.swift` | Test app: two titled windows that draw a counter as black and white cells |
| `mac/Wire.swift` | Framing and authentication |
| `linux/presenter.c` | Wayland client |
| `test/` | Behaviour tests, malformed-input tests, measurements, and a synthetic producer for use without a Mac |

## Safety and consent

- **No TCP listener anywhere.** Both ends are Unix sockets that only the owner can open. Each side also checks the peer's user ID.
- **Authentication.** A new 32-byte token is made for each producer start and copied through the tunnel tool's own file copy, never on a command line. Both sides prove they know it (below); the token itself is not sent over the bridge socket. The producer deletes its copy after reading it.
- **Consent is separate for each capability, off by default, and needed on both sides.** The producer enforces it, whatever the client claims.

| Capability | Producer option | Presenter option | Without it |
| --- | --- | --- | --- |
| Capture | macOS Screen Recording permission | always asked for | Producer refuses to start |
| Input, resize, close | `--allow-input` | `--input` | Dropped by the producer; closing only hides the window locally |
| Clipboard text | `--allow-clipboard` | `--clipboard` | Refused; can also be revoked while running |
| Test operations | `--test-ops` | `--test-ops` | Ignored |

- **Capture scope.** The producer captures only windows of the fixture process it started. Other applications' windows are filtered out by process ID first, and their titles are never printed or sent.
- **Clipboard scope.** The Mac side uses a private pasteboard. The user's general pasteboard is neither read nor written. Host text is sent only on Ctrl+V, never on focus.
- **macOS permissions are read, not requested.** The producer only makes the "preflight" calls.

## Build and run

`run.sh` gets its tools from the nixpkgs revision pinned in `flake.nix`. The presenter also builds in the default dev shell.

```bash
bash experiments/05-seamless-window/run.sh                  # behaviour tests, no Mac needed
bash experiments/05-seamless-window/run.sh hostile          # malformed input, ASan and UBSan build
bash experiments/05-seamless-window/run.sh weston           # smoke test in a second compositor
bash experiments/05-seamless-window/run.sh measure 1920x1080

# Against a reference Mac that you are authorized to use, with Command Line Tools and Screen Recording granted
export DBX_REX_SERVER=<rex host label>
bash experiments/05-seamless-window/run.sh mac
bash experiments/05-seamless-window/run.sh mac measure 800x560 1920x1048 3840x2128

nix develop --command bash experiments/05-seamless-window/linux/build.sh /tmp/dbx-build   # presenter only
```

`mac measure` sizes are content sizes; the title bar adds 32 points. `DBX_SECOND=1` keeps the second window captured. `DBX_WARM`, `DBX_SECONDS` and `DBX_RUNS` change the default of 30 s, 60 s and 3 runs.

Tests run in a private headless sway or weston. They never touch the user's own desktop session. On the Mac, two test windows appear for a few minutes.

**Cleanup.** The script stops every process it started on both machines and deletes the files it created on the Mac, by name. The local work directory stays in `/tmp` for inspection, without the token. The producer stops by itself after 30 minutes, and the fixture exits when the producer does. After a `SIGKILL` of `run.sh`, close the `dbox-r05-*` rex session by hand.

## Signed producer app (reference Mac)

A producer compiled and run from a shell inherits the macOS permissions of
whatever started it (on the reference Mac, the Rex server). Granting that
process Accessibility would hand it to every command run through Rex. The
signed app in `mac/app/` is a dedicated process to grant instead.

| File | Runs on | What it does |
| --- | --- | --- |
| `mac/app/identity.sh create\|show\|sha1\|delete` | Mac | A self-signed code-signing certificate, "darwinbox local signing", in its own keychain `~/Library/Keychains/darwinbox-signing.keychain-db` (empty password, mode 0600). Not on the search list, not trusted system-wide. |
| `mac/app/bundle.sh` | Mac | Builds `DarwinboxProducer.app` from `mac/*.swift`, signs it (hardened runtime, identifier `io.github.deepwatrcreatur.darwinbox.producer`), installs it at `~/Applications/DarwinboxProducer.app`, and runs `check` through LaunchServices. |
| `DBX_PRODUCER=app run.sh mac` | Linux | The usual tests, with the installed app started by `open` in place of a freshly compiled binary. Stops before serving if `check` is not authorized. |

```sh
# From Linux, with the experiment directory copied to a private directory on the Mac:
zsh mac/app/identity.sh create   # once
zsh mac/app/bundle.sh            # after each change to mac/*.swift
```

- **Grants survive rebuilds.** The designated requirement is
  `identifier "io.github.deepwatrcreatur.darwinbox.producer" and certificate leaf = H"<SHA-1>"`,
  so a rebuilt app signed with the same certificate keeps its grants.
  An ad-hoc signature would pin the code hash and lose them on every build.
- **Grants the app needs.** Started by LaunchServices, the app is its own
  responsible process and inherits nothing: it needs Screen Recording
  (System Settings → Privacy & Security → Screen & System Audio Recording)
  before it can capture, and Accessibility before input to other
  applications can be tested. Add `~/Applications/DarwinboxProducer.app`
  in each list.
- **The certificate is untrusted on purpose.** `security find-identity`
  reports `CSSMERR_TP_NOT_TRUSTED`; codesign signs with it by SHA-1 and the
  grants match the requirement, so no trust setting is changed.
- **GOTCHA: the keychain search list.** codesign finds an identity only in a
  keychain on the user's search list, even with `--keychain`. `bundle.sh`
  adds the signing keychain just for the signing step and restores the list
  on every exit, then checks it. It refuses to start if it cannot read the
  list cleanly.
- **Security.** The key is protected only by the account's file
  permissions: anything that can read it can sign code that gets the app's
  grants. When R05 is done, remove the app from both permission lists, then
  run `identity.sh delete` and delete `~/Applications/DarwinboxProducer.app`.
- **Not yet done.** Granting Accessibility enables nothing by itself: the
  producer still has no code that posts events to other applications. That
  is the next change.

## Wire protocol

Version 1, little endian. Every message starts with 24 bytes: `u32` magic `DBX1`, `u16` type, `u16` zero, `u64` window ID, `u32` body length, `u32` zero. Bodies are at most 64 KiB, except frames.

| Type | Direction | Body |
| --- | --- | --- |
| 1 HELLO | M→L | `u32` version, `u32` offered capabilities, 32-byte nonce |
| 2 AUTH | L→M | `u32` requested capabilities, 32-byte nonce, 32-byte proof |
| 3 WELCOME | M→L | `u32` granted capabilities, 32-byte proof |
| 4 WINDOW_ADD | M→L | `u32` width, `u32` height, UTF-8 title |
| 5 WINDOW_REMOVE | M→L | `u32` reason: 1 gone, 2 capture stopped |
| 6 TITLE | M→L | UTF-8 title |
| 7 FRAME | M→L | `u64` frame ID, shown, handled and sent times; `u32` width, height, stride, resize serial, dropped and captured totals; BGRA rows |
| 8 FRAME_ACK | L→M | `u64` frame ID |
| 9 RESIZE | L→M | `u32` width, height, serial |
| 10 FOCUS | L→M | `u32` 1 or 0 |
| 11 KEY | L→M | `u32` evdev code, down, modifiers (1 shift, 2 control, 4 alt, 8 super); UTF-8 text |
| 12 POINTER | L→M | `u32` kind (0 motion, 1 left button, 2 vertical scroll); `i32` x, y, value; positions in 1/256 pixel |
| 13 CLOSE_REQUEST | L→M | empty |
| 14 CLIPBOARD | both | UTF-8 text |
| 15 PING, 16 PONG | L→M, M→L | `u64` client time; PONG adds `u64` producer time |
| 17 NOTE | M→L | JSON for logs |
| 18 TEST_OP | L→M | JSON |
| 19 VISIBILITY | M→L | `u32` 1 on the guest's screen, 0 not |

- **Proofs** are HMAC-SHA256 with the token over a label (`dbx1-client` or `dbx1-server`), version, offered and requested capabilities, and both nonces. A stolen socket path therefore reveals nothing, and capabilities cannot be changed in transit.
- **After the handshake, messages are not signed or encrypted one by one.** Confidentiality and integrity between machines come from the tunnel. Do not run this protocol over a plain network connection.
- **Window IDs** are random, valid for one session, and never derived from a title or a native ID. They survive resize, title change, hide and minimize. A new connection gets new IDs.
- **Flow control.** The producer keeps at most 2 waiting frames per window and drops the oldest, and has at most 2 unacknowledged. The presenter acknowledges when it commits, so a window the compositor is not drawing stops its own transfer.
- **Limits checked by the presenter:** 16 windows, 8192 pixels per side, exact frame length, valid UTF-8 titles. Any violation ends the session and removes every window.

## Results on 2026-12-31

All **locally reproduced**. Linux: NixOS x86_64, Linux 7.3.9, Ryzen 9 7950X3D, headless sway 1.12 at 3840×2160. Reference Mac: macOS 26.7.4 (25G429) x86_64, Core i7-6700, Radeon RX 460/560, Swift 6.3.3, one 3840×2160 display at 1× that refreshes at **30 Hz**.

| Log | Command | Result |
| --- | --- | --- |
| [2026-12-31-mac-e2e.txt](results/2026-12-31-mac-e2e.txt) | `run.sh mac` | 49 passed, 0 failed; five runs in a row |
| [2026-12-31-synthetic-e2e.txt](results/2026-12-31-synthetic-e2e.txt) | `run.sh` | 37 passed, 0 failed |
| [2026-12-31-hostile.txt](results/2026-12-31-hostile.txt) | `run.sh hostile` | 52 passed, 0 failed, no sanitizer report |
| [2026-12-31-weston.txt](results/2026-12-31-weston.txt) | `run.sh weston` | Two toplevels, both updating |
| [2026-12-31-metrics.csv](results/2026-12-31-metrics.csv) | `run.sh mac measure`, `run.sh measure` | [Measurements](../../docs/research/seamless.md#5-copied-frame-baseline) |

`DATA` and `INFO` lines are observations, not checks.

## Limits

- **Input is cooperative.** The fixture turns messages into `NSEvent`s inside its own process. Controlling other applications needs the Accessibility or event-posting permission, which was not granted and is not implemented here.
- Not presented: menus (reported only). Presented without their relation to the parent: sheets.
- One test app, one display, 1× backing scale. Retina, fractional scaling and mixed monitors are untested.
- Left button and vertical scroll only. No hover, key repeat, input method or native key codes.
- Socket activation, as [R07](../../docs/research/nixos.md#43-bridge-service) proposes, is not implemented.
