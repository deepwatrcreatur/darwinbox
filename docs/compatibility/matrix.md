# Compatibility matrix

Initial baseline, 2026-12-30. **Unknown** means no Darwinbox experiment; not an assertion of incompatibility. Upstream reports are separate from local proof. Record OS build, kernel, hardware/GPU, revisions, commands and result before updating.

| Scenario | External evidence | Darwinbox status |
| --- | --- | --- |
| ARM64 Linux + hosted XNU | xnulinux reports macOS 27 desktop and browsers | Unknown |
| AMD Ryzen x86-64 Linux + hosted XNU | pinned FKI code is arm64-specific | Unknown; port required |
| Anathema 27.3 on x86-64 native/VM | upstream reports translated userspace and desktop; owner reports local attempt without acceleration | Unknown |
| x86 AOT + hosted XNU | separate upstream implementations; composition unproved | Unknown |
| Apple Silicon / Intel Mac reference backend | native apps on supported build; no Darwinbox bridge | Unknown |
| Linux AMD Mesa/Vulkan | host support is not proof of Darwin graphics path | Unknown |
| Linux NVIDIA/Intel Vulkan | upstream GPU bridge experiments; host-dependent | Unknown |
| Xcode CLI / iOS SDK compile | no local Xcode test | Unknown |
| Xcode GUI / signing / device deployment | not inferred from desktop boot | Unknown |
| Simulator / SwiftUI previews | additional dependencies | Unknown |
| 4K native, 125/150/175/200% mixed DPI | no bridge benchmarks | Unknown |
| Wayland individual toplevels, clipboard/audio | design only | Unknown |

References: [upstream audit](../research/upstream-audit.md), [benchmark plan](../research/benchmarks.md).
