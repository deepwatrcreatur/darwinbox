# R02 · Can m27aot stand alone?

**hypothesis** — Conditional go for an isolated translator experiment. Hold hosted execution until R01 demonstrates the ABI below. Reject the installer as a security baseline. A successful translation alone says nothing about Xcode, plugins or JIT execution.

**locally reproduced** — The supplied clean checkout matched `4cd23669865439abbe6864dbc5779a468e2086c4`. Evidence labels apply to their entire paragraph, row or following command block.

## Dependency map

| Evidence | Stage and boundary |
| --- | --- |
| **source-inspected** | [Driver](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/main.rs#L821-L852) parses Mach-O and constructs a program. [Decoder](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/decode.rs#L352-L370) classifies instruction words. [Discovery](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/cfg.rs#L1-L7) groups cross-branching functions and resolves known indirect targets. Separate [program fixes](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/progfix.rs#L1-L10) depend on specific input bytes and filesystem assumptions. Exclude those from generic coverage claims. |
| **source-inspected** | The [lifter](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/lift.rs#L1-L9) emits C per unit with explicit thread register state and local flags. [Clang](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/main.rs#L116-L151) targets x86_64-apple-macos14.0 with CX16 and constrained FP optimization. [Cranelift](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/Cargo.toml#L12-L22) is optional. |
| **source-inspected** | [Portable merge vs ld](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/main.rs#L1286-L1302) feeds a [Mach-O writer](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/link.rs#L1-L10) retaining original virtual addresses for relative metadata, adding __XTEXT/__XDATA, patching entry jumps and converting authenticated chains to 64-bit offset fixups. [Lazy binds](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/link.rs#L249-L262) need separate conversion for x86 dyld. Output still needs a Darwin loader. |
| **upstream-reported** | [A1](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/KNOWN-ISSUES.md#L15-L21) reports SIGILL on computed entries in runs of four-byte functions. Treat indirect callback coverage as a separate gate. |
| **source-inspected** | [bridge.rs](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/bridge.rs#L1-L9) selects generic scalar assembly or adapts ARM stack varargs via va_list or register moves. [Private signatures](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/bridge.rs#L271-L279) include version assumptions. [aot_abi.c](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_abi.c#L1-L9) marshals both ways from C tables and Objective-C encodings. [Large HFA returns](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_abi.c#L1664-L1674) move between ARM vector registers and x86 memory. |
| **source-inspected** | [Runtime build](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/main.rs#L154-L180) uses an SDK or SDK-free declarations plus clang and libc++ headers. [Portable mode](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/main.rs#L3-L17) accepts prepared objects and [local headers](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/main.rs#L75-L114). [Symbol checking](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/build.rs#L1-L10) checks names, without proving ABI equivalence. |
| **source-inspected** | Beyond aot_abi, [aot_rt](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_rt.c#L1-L12) maintains ARM state, [aot_x86](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_x86.s#L1-L15) enters lifted units, [aot_eh](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_eh.c#L1-L16) bridges unwinding across C frames, [aot_cxx](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_cxx.cpp#L1-L10) handles alternate string layout. [aot_spatial](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_spatial.s#L1-L10) supplies specialized Swift stand-ins, limiting what a resolved symbol proves. |
| **source-inspected** | The [export collector](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/r273/pipeline/20-exports-portable.sh#L1-L23) reads the Rosetta x86 cache and disk exports. This is system preparation, separate from the single-file driver. [Build pins](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/r273/pipeline/builds.conf#L1-L6) pair system 26C62 with KDK 26C60. |
| **upstream-reported** | [Boot path](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/ARCHITECTURE.md#L15-L18) uses UEFI xboot, Intel kernel and kext collection, APFS root, retained x86 slices and cache. [Trust limitations](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/ARCHITECTURE.md#L22-L25) include unverified entitlement claims. |
| **hypothesis** | Reuse parser through writer and matching runtime as a versioned set after review. Leave media, root assembly, kernel patches, firmware, physical drivers and trust substitutions out. R01 must independently provide execution and isolation. |

## Obsolescence risks

| Evidence | Loss | Consequence and stop condition |
| --- | --- | --- |
| **hypothesis** | Intel KDK only | New matching kernel/kext collection and patch assumptions lose their reference. Existing translator tests can continue. Require independent hosted trap and VM parity before advancing. |
| **hypothesis** | x86 cache only | Export scan loses its input and native framework calls lose providers even with a working kernel. Require authorized replacements matching symbols, layouts, initialization and callbacks. An export list alone cannot execute calls. |
| **hypothesis** | x86 dyld or version compatibility | Chains, initializers or lazy imports may fail before main or on first use. Require matched loader and library tests per build. An older cache is an unverified combination. |
| **hypothesis** | Both KDK and cache | No-go for this integration absent independently validated kernel services and library closure. Translating instructions supplies neither Mach services nor framework behavior, signing authority or entitlements. |

## Reuse review

**source-inspected** — [Root MIT terms](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/LICENSE#L1-L21) require keeping copyright and permission text in copies or substantial portions. [m27aot manifest](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/Cargo.toml#L1-L27) declares MIT and only optional direct crates. [Lock entries](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/Cargo.lock#L76-L91) and [object](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/Cargo.lock#L292-L299) pin Cranelift codegen 0.138.1 and object 0.40.0. [Crate notices](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/THIRD_PARTY_CRATES.txt#L55-L68) list Apache-2.0 WITH LLVM-exception for Cranelift and [Apache-2.0 OR MIT](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/THIRD_PARTY_CRATES.txt#L209-L213) for object. [Component notes](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/THIRD_PARTY.md#L449-L458) call for Apache text and applicable NOTICE files with that backend.

**blocked/unknown** — No distribution clearance. Review the actual feature-specific transitive graph, [decoder provenance](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/decode.rs#L1-L5), generated signature tables, SDK-free declarations, instantiated libc++ code, toolchain notices and Apple terms separately. Keep SDKs, caches, KDKs, credentials and derived images out of Git. No upstream code vendored.

## R01 acceptance matrix

| Source observation | **hypothesis** — required hosted probe |
| --- | --- |
| **source-inspected** — [Commpage](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/lift.rs#L190-L215) maps ARM 0xfffffc030 and 0xfffffc104 to x86 0x7fffffe00000 + 0x2c and +0x48. ARM 0xfffff4084 gets synthetic zero. | Reserve the fixed mapping and verify 32-bit pressure and diagnostic updates, read protections and monotonic [time](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_rt.c#L2060-L2065). Reject unexplained field accesses. |
| **source-inspected** — [SVC](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_rt.c#L2032-L2042) encodes negative x16 as Mach class 0x01000000 with magnitude, otherwise BSD 0x02000000. [Assembly](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_x86.s#L151-L169) uses syscall with six register arguments and captures carry. | Intercept before Linux dispatch. Compare RAX, carry, errno, bad descriptor and Mach port results against Darwin. Audit extra arguments and secondary returns separately. |
| **source-inspected** — [Signal handlers](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_rt.c#L729-L760) and [exception personality](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_eh.c#L3-L18) operate at different layers. | Validate Darwin signal masks, siginfo, ucontext RIP/RSP, flags, SIMD state, alternate stack and sigreturn. Check Mach fault type, thread state and resume PC independently of C++ catches. |
| **source-inspected** — [TSD](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_rt.c#L769-L800) reads GS at key × 8 and guards 4096 bytes. [Slot zero](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/rt/aot_rt.c#L825-L834) identifies pthread_self. [Link alignment](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/link.rs#L1-L10) uses 0x4000. | Preserve guest GS and restore host FS/GS across switches, signals and thread exit. Test isolated keys under migration, 4 KiB guard faults, aligned image mapping and dyld protections. Link alignment does not establish VM page size. |
| **source-inspected** — [Signer options](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/main.rs#L5-L20) include ad hoc output. | Enforce normal signature, identity, entitlement and executable mapping policy. Verify unauthorized access stays denied. Stop on any requirement to weaken enforcement. |

## Original fixture protocol

**hypothesis** — On authorized disposable Darwin references with approved local toolchains, write a small driver and separate native provider dylib from scratch. Build each architecture separately. Translate only the thin ARM driver, then pair with the x86 provider under the same install name. Keep calls external and inspect imports to rule out inlining. Use normal approved signing and verification for every image before launch. Stop if unavailable.

**hypothesis** — Example for the initial C pair, with `arch` set first to arm64 then x86_64 in separate build directories, and reviewed local runtime objects in `RT`. Run translation once from the ARM directory into a separate x86 staging directory.

```sh
clang -arch "$arch" -O0 -dynamiclib provider.c -Wl,-install_name,@loader_path/libprobe.dylib -o libprobe.dylib
clang -arch "$arch" -O0 driver.c ./libprobe.dylib -o probe
otool -L probe
m27aot --check-rt "$RT"
m27aot --portable --rt-objs "$RT" probe -o ../stage/probe
```

**hypothesis** — Add one case per build, repeating at -O2. Use clang++ for C++ and Objective-C++ and swiftc for Swift modules. Use real Objective-C encodings for aggregate methods and verify bridge selection for custom C signatures. Record unsupported imports as failures.

| Evidence | Input and oracle |
| --- | --- |
| **hypothesis** | Pass signed −7, unsigned 9 and double 0.5, expect 2.5. Reverse through a native callback and check preserved sentinels. |
| **hypothesis** | Round-trip three uint64 fields and four homogeneous doubles (1,2,4,8) by value through separate methods. Reverse fields, verify every value and adjacent canaries, excluding padding. |
| **hypothesis** | Use snprintf with eight distinct ints, a double and string, compare exact bytes, length and truncation against controls. |
| **hypothesis** | Run two pthread callbacks with distinct TLS values across a barrier and yields. Require unchanged values and one destructor per key owner after join. |
| **hypothesis** | Call an original Swift NSObject subclass through an @objc selector returning a transformed scalar, then invoke a block back into the driver. Separately test a direct Swift throwing call across modules. Record selector, callback count and caught error. |
| **hypothesis** | Throw a typed C++ exception through a callback, count one cleanup and verify catch payload. Separately catch an Objective-C exception and check read(-1,…) returns −1 with EBADF. Isolate faults in child processes. |

**hypothesis** — Compare native ARM, native x86 and AOT x86 on matched OS builds before hosted replay. Record compiler, OS, loader/cache IDs, input hashes, exit status, signals and normalized per-case output. Sort by thread ID assigned by the fixture, omit addresses, compare exact values for these representable floats. Require zero differences across 100 runs per case and optimization level. Disagreeing controls invalidate the oracle. AOT-only failures implicate translation or bridging, hosted-only failures require R01 investigation.

## Local reproduction

**locally reproduced** — NixOS 26.05, Linux 7.3.9 x86_64, Ryzen 9 7950X3D. From the worktree root with a fresh scratch directory, expected three [lazy-load tests](https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/link.rs#L1200-L1250) to pass. Cargo 1.95 offline lacked cranelift-frontend metadata. Plain rustc was absent from PATH and the first direct compile lacked CARGO_PKG_VERSION. With the installed wrapper and manifest version, 3 passed, 0 failed, 131 filtered, 13 compiler warnings. Scratch files removed.

```sh
A=../_upstream/anathema
git -C "$A" rev-parse HEAD
git -C "$A" status --short
mkdir .r02-test
cp -R "$A"/tools/m27/aot/{Cargo.toml,Cargo.lock,build.rs,src,rt} .r02-test/
cd .r02-test
export TMPDIR=$PWD CARGO_TARGET_DIR=$PWD/target
cargo test --offline --locked --bin m27aot link::
# Direct default-feature test harness after offline resolution failed
export OUT_DIR=$PWD CARGO_MANIFEST_DIR=$PWD M27AOT_SOURCE_DIR=$PWD CARGO_PKG_VERSION=0.1.0
R=$(echo /nix/store/*-rustc-wrapper-1.99.0/bin/rustc)
"$R" --edition=2021 build.rs -o gen && ./gen &&
"$R" --edition=2021 --test src/main.rs -o tests && ./tests link::
```

**blocked/unknown** — No authorized Darwin runtime pair or hosted x86 backend tested here. No SDK, installer, full Cargo build, Cranelift, translated fixture, dyld execution or security parity result. The local tests establish only synthetic fixup behavior.
