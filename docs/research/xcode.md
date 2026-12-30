# Xcode capability ladder

A hosted desktop or translated app launch does not demonstrate iOS tooling. Record exact Xcode, SDK, Darwin build and host/guest CPU. Use a minimal original hello-world source tree and permitted installed SDK; do not commit Xcode or SDKs.

| Gate | Acceptance test | Additional questions |
| --- | --- | --- |
| Toolchain | clang / swift --version, compile small native program | dyld, SDK availability, plugins, translated binaries |
| CLI build | xcodebuild -version and -list; build trivial app with authorized iPhoneOS SDK | Xcode licensing/first launch, xcrun, build daemon, frameworks |
| Signing | controlled test identity signs a local artifact, verification succeeds | keychain isolation, entitlements, provisioning; no keys logged |
| Physical iPhone | approved device deploy/debug using supported tooling | USB forwarding, pairing, Developer Mode, signing |
| IDE | open project, editor, build output, run menu, debugger basics | app lifecycle, AppKit/CoreAnimation, GPU, focus, menus |
| Simulator | list installed runtimes, boot approved runtime, run test app | CPU ABI, simulator services, runtime frameworks, GPU, virtualization assumptions |
| SwiftUI previews | simple preview draws and updates | additional service/graphics compatibility |

Separate device vs Simulator binaries. Begin on legitimate Mac reference, test command and error on each new backend. Never bypass signing/entitlement checks or embed provisioning materials. Document blocked steps and version pin. No runtime experiment performed by this bootstrap.
