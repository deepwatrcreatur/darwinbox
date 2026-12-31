# Backend strategy for Linux-first iOS development

Date: 2026-12-31. Synthesis of Gate G1–G3 research findings ([R01](../research/hosted-xnu.md), [R02](../research/anathema.md), [R03](../research/buffers.md), [R04](../research/windowserver.md), [R05](../research/seamless.md), [R06](../research/xcode-dependencies.md), [R07](../research/nixos.md)) to clarify what Xcode, Apple Silicon, Hackintosh, Anathema AOT, and hosted XNU each enable—and which backend path is practical for daily iOS work versus long-term research.

Evidence vocabulary follows [AGENTS.md](../../AGENTS.md): **source-inspected**, **upstream-reported**, **locally reproduced**, **hypothesis**, **blocked/unknown**.

---

## 1. What Xcode actually enables for iOS development

Writing Swift or Objective-C source code does not require macOS; coding agents and editors run on Linux today. **Source-inspected / upstream-reported** ([R06](../research/xcode-dependencies.md), [Xcode ladder](../research/xcode.md)) — Xcode supplies five capabilities that remain Darwin-only for shipping an iOS app:

1. **`iPhoneOS.sdk` and Apple's build pipeline (`xcodebuild`, `actool`, `ibtool`, `metal`):** compiles and links UIKit/SwiftUI apps, asset catalogs, and Metal shaders against Apple's proprietary iOS frameworks.
2. **Code signing and provisioning (`codesign`, Keychain):** required to run on physical iPhones and mandatory for App Store submission.
3. **App Store SDK compliance:** App Store Connect enforces periodic minimum Xcode / iOS SDK versions for submissions (**upstream-reported**).
4. **iOS Simulator and SwiftUI Previews (`CoreSimulator`):** runs virtual iOS runtimes and Metal-backed previews without a physical device.
5. **Physical device deployment and debugging (`devicectl`, LLDB, Instruments).**

**Locally reproduced** ([R06](../research/xcode-dependencies.md)): on a macOS 26.7.4 (`25G429`) x86-64 reference Mac with Command Line Tools only (`Apple clang 21.0.0`, `Swift 6.3.3`, `MacOSX.sdk 26.5`), native C and Swift programs compile and run (Gate 1), while `xcodebuild`, `iphoneos` SDK lookup, and `simctl` all fail without full `Xcode.app` (Gates 2–7 remain **blocked/unknown**).

---

## 2. Why Apple Silicon matters now (versus Intel x86-64)

Intel Macs built iOS apps for 15 years. **Hypothesis / upstream-reported** — Apple Silicon becomes operationally essential for iOS CI and future Xcode work because of three converging constraints:

1. **The Xcode → macOS version ratchet:** App Store submission mandates track recent Xcode releases, and recent Xcode releases track recent macOS releases. With Apple capping Intel support at macOS 26 and moving macOS 27+ to Apple Silicon (`arm64e`), Intel machines lose access to the minimum Xcode version required by App Store Connect.
2. **Native ARM64 Simulator and GPU tooling:** Real iPhones are `arm64`. Apple Silicon executes Simulator binaries and Metal/SwiftUI Previews natively without maintaining separate `x86_64` simulator slices.
3. **Hardware VideoToolbox + compile throughput:** **Hypothesis** — hardware video encoding on Apple Silicon directly addresses the uncompressed 4K copy bottleneck measured in [R05](../research/seamless.md) (9.3 fps at 3840×2160 over an uncompressed tunnel vs 60 fps locally on the Linux Wayland presenter).

---

## 3. Why Hackintosh works today—and why hosted XNU on x86-64 NixOS does not

| Mechanism | Who owns ring 0 / hardware? | Current status & hard boundary |
| --- | --- | --- |
| **Hackintosh (or macOS VM)** | Apple's unmodified x86-64 XNU kernel runs **alone** (OpenCore spoofs UEFI/ACPI/SMBIOS). Linux is not sharing the kernel address space. | **Upstream-reported:** boots macOS ≤26 today. Technically capable of App Store signing while macOS 26 Xcode remains accepted, but faces Apple's Intel Xcode cliff, OS-update fragility, and macOS EULA restrictions (not legal advice). |
| **Anathema AOT on Intel (`m27aot`)** | Retained Intel x86-64 kernel/KDK (`26C60`) + retained Rosetta x86-64 dyld shared cache + statically recompiled `arm64`/`arm64e` Mach-O userspace. | **Source-inspected / locally reproduced (fixups only)** ([R02](../research/anathema.md)): translator is separable from its installer and macOS 27.3 desktop boots on some Intel hosts without GPU acceleration (**upstream-reported**). For Xcode, CLI compilation is **blocked/unknown**, while plugins/Swift Macros/LLDB JIT, Metal-backed Simulator/Previews, relaxed code-signing/entitlements, and eventual removal of Apple's Rosetta x86 shared cache pose severe blockers. |
| **Hosted XNU on ARM64 Linux (`xnulinux`)** | Linux and patched XNU (`fki.ko` + `xnu.ko`) coexist at EL1 via ARM64 split page tables (`TTBR0`/`TTBR1`), `VBAR_EL1`, and `PAC` state switching. | **Source-inspected / locally reproduced (compile only)** ([R01](../research/hosted-xnu.md), [R07](../research/nixos.md)): user-space loader tests pass (85/85) and `fki.ko`/`xnu.ko` cross-compile for aarch64 Linux 6.18.71; runtime boot is **blocked/unknown** awaiting a disposable ARM64 host. No isolation from the host kernel (VM is the tenant boundary). No DMA-BUF export upstream ([R03](../research/buffers.md)). |
| **Hosted XNU on x86-64 NixOS** | Would require Linux and XNU to coexist under a single `CR3`, single `IDT`/`LSTAR`/`%gs`, with no modern x86-64 Apple kext payload. | **NO-GO for implementation now** ([R01](../research/hosted-xnu.md)): requires a new XNU x86-64 machine layer, new FKI x86 backend, and lawful x86 payload (falsifiable gates G0–G4). |

---

## 4. Practical topology: Linux NixOS fleet + one genuine Apple Silicon Mac

**Hypothesis** — For near-term Linux-first iOS development, pair a NixOS desktop/agent fleet with **one genuine Apple Silicon Mac (e.g., an M4 Mac mini)** rather than a Hackintosh or waiting on an x86-64 hosted kernel:

```mermaid
flowchart LR
    subgraph Linux["Linux NixOS Fleet (1..N workstations)"]
        A["Coding agents, editors, pure SwiftPM logic tests, docs, Nix/build caches"]
        W["Wayland compositor (4K fractional scaling, native xdg-toplevels)"]
    end
    subgraph Mac["1× Apple Silicon Mac (e.g. M4 Mac mini)"]
        X["Headless xcodebuild, iPhoneOS SDK, Keychain signing, devicectl, Simulator"]
        S["ScreenCaptureKit per-window producer + VideoToolbox (planned)"]
    end
    A -->|"Single project tree + queued CI/build jobs"| X
    S -->|"Authenticated tunnel (copied frames today; compressed/damage next)"| W
    W -->|"Input / resize / opt-in clipboard (Accessibility-gated for unmodified apps)"| S
```

### Role split (and honest compute-load boundary)
- **Linux NixOS fleet owns:** 4K desktop composition and fractional scaling, all AI coding agents, static analysis, backend/API/pure-SwiftPM unit tests, build/artifact caches, and orchestration.
- **Apple Silicon Mac owns:** all Darwin-only compilation (`xcodebuild` against `iPhoneOS.sdk`), asset/Metal compilation, Keychain signing, physical iPhone deployment, iOS Simulator, and on-demand per-window GUI capture for Xcode/Simulator/macOS apps.
- **Compute reality:** The Mac node is **not** zero-load during builds—iOS compilation and linking still execute on the Mac. However, in agent-heavy workflows where most wall-clock time is code reading, reasoning, editing, and fast Linux-side verification, one fast Apple Silicon Mac fed by a shared cache can back many Linux agent workstations.
- **Bonus for hosted-XNU research:** An Apple Silicon Mac can also host a disposable ARM64 Linux VM (`krunkit`/`tart`) to unblock R01 Step S2–S8 experiments without touching a production Linux workstation.

---

## 5. Progress snapshot and next highest-leverage steps

- **Research phase (G0–G3):** G1 audits (R01–R04), R05 live Mac↔Wayland prototype (49/49 Mac E2E tests + R04 occlusion test passed), R06 Gate 1 probe, and R07 flake/S1 cross-compile are **locally reproduced** and merged; R08 4K scaling benchmarks are in progress.
- **Distance to goals:**
  - *Hosted XNU + Xcode natively on x86-64 NixOS:* **early research (~3–5%)** — multi-year kernel/ABI/GPU hurdles remain (**blocked/unknown / NO-GO** on x86-64).
  - *Daily-driver Linux-first macOS/Xcode window bridge backed by a real Mac:* **prototype-proven (~30–35%)** — concrete next steps are:
    1. Grant Accessibility to a signed producer on an authorized Mac and validate unmodified Apple apps (TextEdit → Xcode).
    2. Upgrade the R05 transport from uncompressed frames (9.3 fps at 4K) to damage-only + hardware-compressed frames at 60 Hz.
    3. Install full `Xcode.app` + `iPhoneOS.sdk` on an authorized Apple Silicon Mac and execute R06 Gates 2–7.

See also: [Architecture overview](overview.md) · [Decisions](../decisions/index.md) · [Compatibility matrix](../compatibility/matrix.md).
