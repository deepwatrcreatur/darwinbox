# R06 · Xcode and iOS development dependencies

**locally reproduced** — On 2026-12-31 the coordinator ran the authorized reference Mac probe via `rex -S`. Original native C and Swift programs printed their markers. This establishes Gate 1 of the [capability ladder](xcode.md).

**blocked/unknown** — No iOS app build, hosted execution or later gate is established. The selected developer directory is insufficient. An unselected Xcode installation remains possible.

## Reference evidence

**locally reproduced** — Sanitized transcript SHA-256 `c1048f951d5c1e0a5ba2d16d33043a624a16c691a1be16e3a75f8f25439364fc`. Below are the observed fields and both dependency listings with terminal wraps joined.

**blocked/unknown** — The capture contains no echoed commands, source files, individual exit codes or aggregate status. All original argv and numeric statuses are unknown, including for the errors. The empty ScreenCaptureKit heading provides no SDK result. The replay below is proposed separately.

```text
=== OS & CPU ===
ProductName:            macOS
ProductVersion:         26.7.4
BuildVersion:           25G429
x86_64
Intel(R) Core(TM) i7-6700 CPU @ 3.40GHz
=== DEVELOPER DIR & SDK ===
/Library/Developer/CommandLineTools
/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk
26.5
xcrun: error: SDK "iphoneos" cannot be located
xcrun: error: SDK "iphoneos" cannot be located
xcrun: error: unable to lookup item 'Path' in SDK 'iphoneos'
=== TOOLCHAIN VERSIONS ===
Apple clang version 21.0.0 (clang-2100.1.1.101)
Target: x86_64-apple-darwin25.6.0
swift-driver version: 1.148.6 Apple Swift version 6.3.3 (swiftlang-6.3.3.1.3 clang-2100.1.1.101)
Target: x86_64-apple-macosx26.0
xcode-select: error: tool 'xcodebuild' requires Xcode, but active developer directory '/Library/Developer/CommandLineTools' is a command line tools instance
xcrun: error: unable to find utility "simctl", not a developer tool or in PATH
=== COMPILE ORIGINAL HELLO WORLD (C + SWIFT) ===
darwinbox-c-ok
/tmp/dbox-r06-9qe1TT/hello-c:
        /usr/lib/libSystem.B.dylib (compatibility version 1.0.0, current version 1356.0.0)
darwinbox-swift-ok
/tmp/dbox-r06-9qe1TT/hello-swift:
        /usr/lib/libSystem.B.dylib (compatibility version 1.0.0, current version 1356.0.0)
        /System/Library/Frameworks/Foundation.framework/Versions/C/Foundation (compatibility version 300.0.0, current version 5026.5.4, weak)
        /usr/lib/swift/libswiftCore.dylib (compatibility version 0.0.0, current version 0.0.0)
        /usr/lib/swift/libswiftCoreFoundation.dylib (compatibility version 1.0.0, current version 120.100.0, weak)
        /usr/lib/swift/libswiftDispatch.dylib (compatibility version 1.0.0, current version 1542.100.32, weak)
        /usr/lib/swift/libswiftIOKit.dylib (compatibility version 1.0.0, current version 1.0.0, weak)
        /usr/lib/swift/libswiftObjectiveC.dylib (compatibility version 1.0.0, current version 951.7.0, weak)
        /usr/lib/swift/libswiftXPC.dylib (compatibility version 1.0.0, current version 128.120.2, weak)
        /usr/lib/swift/libswift_Builtin_float.dylib (compatibility version 0.0.0, current version 0.0.0, weak)
=== SIGNING TOOLING (NO KEYS/IDENTITIES PRINTED) ===
/usr/bin/codesign
/usr/bin/security
/usr/bin/lipo
/usr/bin/dyld_info
/usr/bin/ld
=== SCREENCAPTUREKIT SDK CHECK ===
```

**locally reproduced** — Both `otool -L` listings include libSystem. Swift also lists libswiftCore and weak imports. **blocked/unknown** — Weak entries do not establish that any particular service ran. Finding `codesign` and `security` proves neither Keychain access nor signing.

**upstream-reported** — Apple's [command-line tool reference](https://developer.apple.com/documentation/xcode/xcode-command-line-tool-reference.md) places `xcodebuild`, `devicectl` and `simctl` in full Xcode and requires selecting its developer directory.

## Dependency matrix

**hypothesis** — The middle columns are candidate dependencies to test per release. “None expected” concerns the smoke test only. The last column describes the reference Mac.

| Gate | Programs, services and ABI to check | Graphics and virtualization to check | Evidence |
| --- | --- | --- | --- |
| 1 Toolchain | xcrun, clang, swiftc → swift-frontend, ld, macOS SDK, host Mach-O, dyld, libSystem and Swift runtime | None expected | **locally reproduced** native x86_64 C and Swift |
| 2 CLI build | Full Xcode first launch and license setup, xcodebuild, XCBBuildService over IPC, platform plugins, SDK stubs, asset tools, host compilers emitting arm64-apple-ios for iphoneos | No live display, phone or runtime boot expected | **blocked/unknown** Xcode selection error and missing iphoneos |
| 3 Signing & Keychain | codesign, Security.framework, securityd, authorized Keychain key and certificate chain, matching app ID, profile and entitlements | Local consent UI possible, no VM expected | **blocked/unknown** tools located only |
| 4 Physical iPhone | devicectl, CoreDevice, USB multiplexing (usbmuxd), pairing and trust, Developer Mode, compatible developer support, signed device app, LLDB/debugserver | Phone renders on device, no simulated CPU | **blocked/unknown** no device test |
| 5 Xcode IDE | Xcode.app, AppKit, SourceKit, indexing, build service, LLDB, host framework and plugin slices | WindowServer, Core Animation, Metal, input routing, no VM assumed | **blocked/unknown** no IDE session |
| 6 iOS Simulator | simctl, CoreSimulator, launchd_sim, runtime dyld/cache, UIKit, iphonesimulator SDK, x86_64 or arm64 **simulator** ABI | Simulator.app, Metal, IOSurface, XPC, runtime-specific virtualization requirements unknown | **blocked/unknown** simctl lookup failed |
| 7 SwiftUI Previews | Canvas, SwiftUI, preview host, incremental build, dynamic loading or JIT and entitlement checks for selected destination | Live view updates across process boundaries, inherits destination constraints | **blocked/unknown** no preview session |

## Why a build can succeed while a preview fails

**source-inspected** — At Darling revision `1e9c3e86a47fb63fe58f64cc7d58509545d8b0df`, [mldr.c L148–162](https://github.com/darlinghq/darling/blob/1e9c3e86a47fb63fe58f64cc7d58509545d8b0df/src/startup/mldr/mldr.c#L148-L162) describes preparing the startup stack and handing control to dyld. [L411–430](https://github.com/darlinghq/darling/blob/1e9c3e86a47fb63fe58f64cc7d58509545d8b0df/src/startup/mldr/mldr.c#L411-L430) reports image, executable and platform metadata to darlingserver. [L1273–1286](https://github.com/darlinghq/darling/blob/1e9c3e86a47fb63fe58f64cc7d58509545d8b0df/src/startup/mldr/mldr.c#L1273-L1286) checks shared-region availability and explicitly discusses fixed Intel Simulator cache mappings. **blocked/unknown** — No Darling runtime was exercised.

**hypothesis** — Cross-linking a device app can finish without executing target code. Simulator must additionally discover and mount a compatible runtime disk image, contact `com.apple.CoreSimulator.CoreSimulatorService` over XPC, bootstrap processes, map the runtime cache and load the app. Check platform with `xcrun vtool -show-build` and slices with `lipo -archs`. Even matching arm64 slices for IOS and IOSSIMULATOR have different platform contracts. An arm64-only modern runtime would leave this Intel host without a native execution path. Inspect installed runtimes before choosing a destination.

**blocked/unknown** — Runtime availability, any hypervisor requirement and translation support on this combination are unmeasured. Do not infer a full hardware VM from the word Simulator.

**hypothesis** — Separate launch from first frame and interaction. Test Metal device creation, IOSurface sharing, synchronization and XPC rights if a running process draws blank. A simple view may exercise only part of that path. If Simulator works but Canvas fails, isolate preview-host loading, generated code execution policy and refresh IPC before diagnosing the GPU. Preserve security controls.

## NixOS agent and reference smoke checklist

**source-inspected** — Local `rex run --help` documents server selection with `-S`, direct execution with `--shell=none` and child status propagation with `--wait` after block creation.

**hypothesis** — Use an existing authenticated private Rex session to run a fixed, Mac-owned wrapper. An example invocation on Linux is `rex -S "$MAC_LABEL" run --wait --shell=none -- /usr/local/libexec/dbox-r06 preflight`. Record transport or block creation failure separately from child exit. The wrapper is a design, not installed here.

**hypothesis** — Share one reviewed project directory, never home. Stage an allowlisted snapshot by revision in private Mac scratch, rejecting escaping symlinks, build scripts and unreviewed plugins. Keep DerivedData, caches, logs, profiles, SDKs and all binary products on the Mac, outside the share, Git and Nix store. Keep credentials in macOS Keychain only. No secrets in Rex arguments, environment or output. Require local operator consent for signing and device use. Return only sanitized step names, versions, statuses and markers. For a future hosted worker use the same inputs and result contract, with signing unavailable until separately authorized and isolated.

**hypothesis** — Proposed replay in a private Mac shell. Record each command below and its status locally. Expect zero and both markers on a working native toolchain. Stop the affected test on failure. Use a fresh scratch directory and remove it after review.

```sh
set -eu
umask 077
work=$(mktemp -d)
step() {
  rc=0
  "$@" || rc=$?
  printf '%s exit=%s\n' "$1" "$rc"
  return "$rc"
}
step sw_vers
step uname -m
step sysctl -n machdep.cpu.brand_string
step xcode-select -p
step xcrun --sdk macosx --show-sdk-path
step xcrun --sdk macosx --show-sdk-version
step xcrun clang --version
step xcrun swift --version
printf '%s\n' '#include <stdio.h>' 'int main(void){puts("darwinbox-c-ok");return 0;}' > "$work/hello.c"
printf '%s\n' 'print("darwinbox-swift-ok")' > "$work/hello.swift"
step xcrun clang "$work/hello.c" -o "$work/hello-c"
step "$work/hello-c"
step otool -L "$work/hello-c"
step xcrun swiftc "$work/hello.swift" -o "$work/hello-swift"
step "$work/hello-swift"
step otool -L "$work/hello-swift"
for tool in codesign security lipo dyld_info ld; do step command -v "$tool"; done
```

**hypothesis** — Gate 2 after authorized installation and first launch. In the same shell, select only for this process. Run the first three checks before preparing the app. In private scratch create an iOS SwiftUI App named Smoke with shared scheme Smoke, no packages or tests. Use `Text("R06 ready")` as the sole content of ContentView. Run from the folder containing Smoke.xcodeproj. Require zero statuses, a listed scheme and an IOS product. If normal signing requires a team, record the blocker and stop for Gate 3 approval.

```sh
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
step xcodebuild -version
step xcrun --sdk iphoneos --show-sdk-path
step xcrun --sdk iphoneos --show-sdk-version
step xcodebuild -list -project Smoke.xcodeproj
step xcodebuild -project Smoke.xcodeproj -scheme Smoke -configuration Debug \
  -sdk iphoneos -destination 'generic/platform=iOS' -derivedDataPath "$work/device" build
app="$work/device/Build/Products/Debug-iphoneos/Smoke.app"
step xcrun vtool -show-build "$app/Smoke"
step lipo -archs "$app/Smoke"
```

**hypothesis** — Independent follow-ups. Use the same status recorder, require zero for each command and check the stated behavior. Keep identifiers, process output and device lists local.

- [ ] **3** With operator-approved development signing configured locally, repeat the device build. Confirm the intended profile and entitlements locally and run `step codesign --verify --strict "$app"`. Record only pass/fail.
- [ ] **4** Connect an approved phone directly to the Mac. Complete trust and Developer Mode locally. Run `step xcrun devicectl list devices`, then `step xcrun devicectl device install app --device "$PHONE" "$app"` and `step xcrun devicectl device process launch --device "$PHONE" "$BUNDLE_ID"`. Confirm the marker and a breakpoint hit with LLDB. No USB forwarding assumed.
- [ ] **5** Open Smoke.xcodeproj in Xcode, edit the marker, build, inspect diagnostics, choose Run and stop at a breakpoint on an approved destination. Score editing and debugging separately.
- [ ] **6** Run the sequence below for an approved, initially shut-down simulator selected locally as `SIM`. Expect IOSSIMULATOR, compatible architecture, successful boot and visible marker. Shut down the test instance after use, including on failure.
- [ ] **7** On a working iOS destination add `#Preview { ContentView() }`, resume Canvas, change the marker twice and verify both updates without relaunching Xcode.

```sh
step xcrun --find simctl
step xcrun simctl list runtimes
step xcrun simctl list devices available
step xcrun --sdk iphonesimulator --show-sdk-version
step xcodebuild -project Smoke.xcodeproj -scheme Smoke -configuration Debug \
  -sdk iphonesimulator -destination "platform=iOS Simulator,id=$SIM" -derivedDataPath "$work/sim" build
simapp="$work/sim/Build/Products/Debug-iphonesimulator/Smoke.app"
step xcrun vtool -show-build "$simapp/Smoke"
step lipo -archs "$simapp/Smoke"
step xcrun simctl boot "$SIM"
trap 'xcrun simctl shutdown "$SIM"' EXIT
step xcrun simctl bootstatus "$SIM" -b
step open -a Simulator
step xcrun simctl install "$SIM" "$simapp"
step xcrun simctl launch "$SIM" "$BUNDLE_ID"
# Verify the visible marker before continuing.
step xcrun simctl shutdown "$SIM"
trap - EXIT
```

## Cross-task tests

- **hypothesis** — [R01](hosted-xnu.md) should test spawn, Mach ports, thread-local storage, commpage time, VM mappings and exception delivery through clang and swift-frontend child processes. [R02](anathema.md) should inventory host slices and dyld closures separately for each compiler, plugin, xcodebuild and XCBBuildService. Compare native and translated diagnostics, Swift callbacks, unwinding and XPC build completion. Preserve the device target ABI independently of host translation.
- **hypothesis** — R05 should move two editor windows across differently scaled outputs, cover one, open a modal sheet and completion popover, then verify parentage, anchoring, focus return, keyboard shortcuts and debugger updates.
- **hypothesis** — [R07](nixos.md) should package only the client and enforce the single-project boundary. Test denial of sibling and home reads, inspect store inputs for leakage and discard private scratch after each run.
