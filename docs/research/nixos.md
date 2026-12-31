# R07: Reproducible NixOS packaging and isolation

- Issue: [#7](https://github.com/deepwatrcreatur/darwinbox/issues/7) · Bead `dbox-0zb` · Brief: [tasks/07.md](tasks/07.md) · Branch: `research/07-nixos`
- Date: 2026-12-31. Author: R07 research worker (Claude Code agent).
- Upstream: [AFK-surf/xnulinux @ e1aacf6][rev], read-only. nixpkgs: [`0a961f2`][nixpkgs]. Linux 6.18.71 and QEMU 11.1.2 were read from the source tarballs that nixpkgs revision pins.
- Builds on [R01 §3 and §5](hosted-xnu.md#3-isolation-and-failure-modes).

Labels are those of [AGENTS.md](../../AGENTS.md): **source-inspected**, **upstream-reported**, **locally reproduced**, **hypothesis**, **blocked/unknown**. A label at the start of a section, paragraph, list item or table covers all of it unless another label appears.

**Nothing here is enabled anywhere.** No module was loaded, no guest was booted, no host configuration changed and no Apple file was fetched.

## Summary

1. **The dev shell works on x86_64-linux, and `flake.lock` is committed (locally reproduced).** For aarch64-linux all shells evaluate, but none was built or run: this host has no aarch64 builder.
2. **R01's step S1 compiles (locally reproduced).** `nix develop .#kmod-aarch64` cross-compiles the unmodified upstream `fki.ko` and `xnu.ko` against the pinned aarch64 NixOS kernel, 6.18.71. This proves compilation only.
3. **A wrong-layout module would load without complaint.** Our first kernel tree lost one config option that adds a field to `task_struct`, yet its modules had the same `vermagic` as correct ones (**locally reproduced**). This kernel has no symbol checksums to catch that (**source-inspected**). The flake now fails to build if the config drifts.
4. **QEMU's `-cpu max` should be refused by `fki.ko` (hypothesis, from source).** It implements a feature that `fki.ko` rejects. `-cpu neoverse-v1` looks suitable instead. This corrects R01's T3 host plan.
5. **Proposed module options evaluate and refuse unsafe settings (locally reproduced, evaluation only).** The bridge is a sandboxed user service. Hosted XNU is limited to disposable arm64 guests and is never autoloaded.

## 1. Dev shell and flake verification

### 1.1 Environment and pins

**Locally reproduced:**

| Item | Value |
| --- | --- |
| Host | NixOS 26.05, Linux 7.3.9 x86_64, Ryzen 9 7950X3D |
| Nix | `nix (Nix) 2.34.9`, `sandbox = true`, no remote builders, no aarch64 in `extra-platforms` |
| `flake.lock` input | `nixpkgs` `0a961f2ba865a8881a7689536f72d7a37a9b0c9b`, `sha256-cFFBlN1oB3vUYCTO5xXnLITRXejvLt/Nu7qx63hJFRs=` (the only input) |
| Compilers in the shells | clang 23.1.7, gcc 16.2.0, `aarch64-unknown-linux-gnu-gcc` 16.2.0 |
| Kernel for modules | aarch64 `linuxPackages.kernel`, 6.18.71 |
| QEMU | 11.1.2 |

The unmodified flake was tested first. It locked, evaluated on both systems, and ran `check_docs.py` with exit 0. No package failed.

### 1.2 Shells

| Shell | For | Closure on x86_64 | Added in this task |
| --- | --- | --- | --- |
| `default` | Docs, source audit, R01's loader test, R03's probe | 2.6 GiB, same as before | `wayland-scanner`, `vulkan-loader` |
| `kmod-aarch64` | Compiling aarch64 modules (S1) | 2.5 GiB, of which the kernel tree is 2.1 GiB | New |
| `qemu-lab` | Disposable guests | 2.4 GiB | New |

Sizes are **locally reproduced**. The last two are separate so that a documentation check does not download QEMU or prepare a kernel.

`nix flake check` now also runs the documentation link check in the build sandbox.

### 1.3 Results

| Command | x86_64-linux | aarch64-linux |
| --- | --- | --- |
| `nix flake check` | Pass, **locally reproduced** | Not covered by this command |
| `nix flake check --all-systems --no-build` | Pass, **locally reproduced** | **Evaluated only**, **locally reproduced** |
| `nix develop --command python3 scripts/check_docs.py` | Exit 0, **locally reproduced** | **Blocked/unknown** |
| `nix build .#devShells.<system>.default` | Built, **locally reproduced** | **Blocked:** `platform mismatch`, needs an aarch64 builder |
| `kmod-aarch64`, `qemu-lab` | Built and used, **locally reproduced** | **Evaluated only** |

A dry run shows that on aarch64 only the small shell derivations themselves need building; all packages come from a binary cache (**locally reproduced**). To close the gap, run the third command on any aarch64 Linux machine. Enabling `binfmt` emulation on this workstation would also work, but it changes the host configuration and needs operator approval.

### 1.4 The clang failure in R01 was Homebrew's

**Locally reproduced:**

- Outside the shell, `clang` is Homebrew's 23.1.7, which finds no libc headers on NixOS. That is why R01's S0b failed.
- Inside `nix develop`, `clang` is the Nix wrapper of the same version, and upstream's loader test passes: 85 `ok`, 0 `not ok`, with clang and with gcc.
- Inside the shell `cc` is clang, but `$CC` is `gcc`. Name the compiler explicitly in recorded commands.
- `nix develop` keeps the host's `PATH` behind its own. A tool missing from the shell can silently come from the host. Use `nix develop --ignore-environment` when recording evidence.

R03's probe now also compiles and links in the default shell (**locally reproduced**; it was not run, because one case makes the amdgpu driver log errors). Its `run.sh` still fetches its own pinned packages, including weston.

## 2. Compiling the kernel modules (R01 step S1)

### 2.1 How the kernel tree is made

- The aarch64 kernel's development output is in the public cache, but its helper programs are aarch64 binaries and cannot run here. A cross-built kernel is not cached (**locally reproduced**).
- `flake.nix` therefore unpacks the same kernel source, takes `.config` and `Module.symvers` from the aarch64 output, and runs `modules_prepare` with a cross compiler. Preparing it took under a minute (**locally reproduced**).

### 2.2 Result

**Locally reproduced**, with an unmodified `git archive` of the pinned commit, outside the upstream checkout:

| | `fki.ko` | `xnu.ko` |
| --- | --- | --- |
| Builds | Yes, no warnings | Yes, one warning ([xnu_main.c L446][xnu-warn], call through a non-compatible function type) |
| `license` | GPL | Proprietary |
| `depends` | none | `fki` |
| `vermagic` | `6.18.71 SMP preempt mod_unload aarch64` | same |
| sha256 (built in one directory) | `dc147425a0b14c226b80ffefe8c16869c9cdc503e1ad2c05a795a154eb4f0915` | `91af2d55e179653ede29a4442a0304b6a5d60010f9166e361799c555b6bda994` |

- **Reproducibility.** Rebuilding in the same directory gave identical files. In another directory the files differ, but are identical once debug information and the build ID are removed. The hashes above therefore depend on the build path. Building inside a Nix derivation would fix the path (**hypothesis**).
- **R01's S1 criterion needs a correction.** It expects `modinfo` to show `FKI_VERSION 6`. Neither module has a version field, so the number is visible only in the source ([fki.h L13][fki-ver]) or at load.
- **Not shown:** that the modules load or work. Upstream tests with Ubuntu kernels ([README L107–L117][readme-req], **upstream-reported**); whether 6.18.71 behaves the same is **blocked/unknown**.

### 2.3 The config drift hazard

- Without the `pahole` tool, `olddefconfig` turned off `CONFIG_DEBUG_INFO_BTF` and with it `CONFIG_SCHED_CLASS_EXT` (**locally reproduced**).
- `CONFIG_SCHED_CLASS_EXT` adds `struct sched_ext_entity scx` in the middle of `task_struct` (`include/linux/sched.h` L873–L875). Code compiled without it can use wrong offsets for later fields (**source-inspected**).
- `CONFIG_MODVERSIONS` and `CONFIG_MODULE_SRCVERSION_ALL` are off in this kernel, and both builds had the same `vermagic` (**locally reproduced**). So the kernel's usual checks would accept the bad module (**hypothesis**, not tested by loading).
- The flake now includes `pahole` and stops if any option differs, apart from compiler identity and Rust-dependent options (**locally reproduced**: the same comparison flags the first tree and passes the current one). The Rust exceptions are assumed not to change C structures (**hypothesis**).

**Consequence:** for anything that will be loaded, build the modules in the same evaluation as the guest's own kernel. Use the cross tree for compile checks.

## 3. Kernel compatibility and isolation inventory

### 3.1 Components

| | `fki.ko` | `xnu.ko` |
| --- | --- | --- |
| License | GPL-2.0-only. **Source-inspected** ([L616][fki-lic]) | APSL-2.0, declared `Proprietary`, taints the kernel. **Source-inspected** ([L2782][xnu-lic]) |
| Distribution | Source or built, under GPL terms. **Hypothesis**, not legal advice | Ship source only and build on the host. **Upstream-reported** ([hosted-service.md L29][hs-xnu]) |
| Build input | Exact kernel headers. **Source-inspected** ([modules.yml L16–L27][ci]) | Same, plus `fki.ko`'s `Module.symvers` |
| Calls into Linux | Kernel API, plus unexported symbols found through a kprobe. **Source-inspected** ([L74–L104][fki-resolve]) | Only `fki_*` and a few compiler and parameter helpers. **Locally reproduced** (`nm -u`) |

### 3.2 Version pins

All **source-inspected**:

- `FKI_VERSION` is **6** ([fki.h L13][fki-ver]). `xnu.ko` refuses any other value with `-22` and no message ([L2690–L2691][xnu-vercheck]).
- `LINUX64_ABI_VERSION` is **9** ([L26][abi-ver]). A mismatch is logged and refused ([L2355–L2368][xnu-abicheck]).
- **The tree has a second, older FKI.** The in-kernel driver's header says version **5** ([linux/include/linux/fki.h L13][fki-v5]). Do not build that driver into a lab kernel: upstream's boot script uses a built-in FKI if it finds one ([L80–L90][boot-builtin]), and `xnu.ko` then refuses it.
- Pin `fki.ko`, `xnu.ko`, the XNU build and the kernel collection to one xnulinux commit, and the modules to one kernel build.
- Kernel APIs vary: `fki_hostcall.c` switches at Linux 6.12 ([L214–L233][fki-612]). Treat every kernel update as a new compatibility test.

### 3.3 Boot-time and host requirements

| Requirement | Why | Evidence | NixOS kernel 6.18.71 |
| --- | --- | --- | --- |
| `mem=` | Keeps Linux out of the hosted kernel's memory | **Source-inspected** ([L381–L385][fki-carve]) | Set in the lab guest only |
| `nokaslr` | Keeps the kernel image out of that memory | **Source-inspected** ([L371–L379][fki-carve]) | Set in the lab guest only |
| 48-bit addresses | 52-bit page tables are refused | **Source-inspected** ([L809–L812][fki-arch]) | Built for 52-bit with LPA2, so `arm64.nolva` is needed where the CPU has LPA2 (**source-inspected** config) |
| `FEAT_S1PIE` off | Changes the meaning of page permissions | **Source-inspected** ([L813–L817][fki-arch]) | Turned on whenever the CPU has it. No boot option to disable it was found in `idreg-override.c` (**source-inspected**) |
| Linux at EL1 | The hosted kernel is built for EL1 | **Source-inspected** ([L818–L821][fki-arch]) | Guests are at EL1; bare metal needs `kvm-arm.mode=nvhe` |
| `FEAT_PAuth` | Entry switches the keys | **Source-inspected** ([L822–L825][fki-arch]) | Enabled in the config |
| kprobes | Symbol lookup and fault handling | **Source-inspected** ([L74–L104][fki-resolve]) | `CONFIG_KPROBES=y` |
| Secure Boot off | Lockdown refuses unsigned modules and kprobes | **Upstream-reported** ([dgx-spark README][dgx]) | Lab machine only; never relax it on a workstation |

### 3.4 CPU choice for a QEMU lab guest

- **`-cpu max`** has `FEAT_S1PIE` and `FEAT_TCR2` (`target/arm/tcg/cpu64.c` L1353–L1361, **source-inspected**). Linux then enables PIE (`arch/arm64/mm/proc.S` L562–L577, **source-inspected**), and `fki.ko` should refuse to load (**hypothesis**). QEMU's `pauth` and `lpa2` properties do not help.
- **`-cpu neoverse-v1`** has pointer authentication, 48-bit addresses and no `ID_AA64MMFR3` features (L733–L775, **source-inspected**). It should pass the checks (**hypothesis**).
- **NixOS chooses `-cpu max`** for aarch64 guests ([qemu-common.nix L44][nix-cpu], **source-inspected**). Adding a second `-cpu neoverse-v1` overrides it (**locally reproduced** with a paused, empty machine).
- Emulation is slow and only useful for functional tests.

### 3.5 Why experimental modules must not autoload

- Hosted XNU runs inside the Linux kernel with no isolation; upstream says the tenant boundary is the VM or the machine (**upstream-reported**, [L110–L112][hs-iso]).
- Upstream's installer does load `fki.ko` early in every boot, before `sysinit.target`, and restarts the hosted system on failure ([L32–L48][up-fki-unit], [L45–L66][up-svc], **source-inspected**). **We deliberately do not copy this.** If the module crashes the kernel, loading it at boot can make each boot crash.
- Upstream's service also expects a user with unrestricted passwordless `sudo` ([L19–L26][up-sudo], **source-inspected**). We do not copy that either.
- After a kernel update, an old `fki.ko` fails to load, and upstream rebuilds at start ([L42–L44][up-svc], **source-inspected**). In NixOS the kernel and modules change together, so this case should not arise (**hypothesis**).

A blacklist alone is weak: it stops alias-based loading but not `modprobe fki` or `insmod`. The proposal combines four measures (**locally reproduced** by evaluation):

1. The modules are not in `boot.extraModulePackages`, so `modprobe` cannot find them.
2. Evaluation fails if `fki` or `xnu` appears in a boot-time module list.
3. The unit that loads `fki.ko` has no `wantedBy`; only an explicit start runs it.
4. Both names are blacklisted.

### 3.6 Device nodes

**Source-inspected:** `/dev/xnu-hostcall` ([L539–L544][dev-hc]), `/dev/xnu-shm` ([L168–L173][dev-shm]) and `/dev/xnu-chan*` ([L482–L487][dev-chan]) are root-only, mode `0600`.

Do not widen them with a udev rule: `/dev/xnu-hostcall` can translate and pin memory ([R01 §3.1](hosted-xnu.md#31-privilege-boundary-and-blast-radius)). A desktop user inside a lab guest needs a small root broker that offers only specific operations. That broker is **not designed**, and whether it can be made safe is **blocked/unknown**.

### 3.7 Disposable lab guest and rollback

| Method | Use | Assessment |
| --- | --- | --- |
| Separate guest built with `qemu-vm.nix` | Hosted XNU tests | **Preferred.** Its kernel parameters and modules never touch the host. Rollback is stopping it |
| `nixos-rebuild build-vm` | Testing the *bridge* on a copy of a configuration | Useful, but it shares a writable directory with the host by default ([L1246–L1250][nix-shared], **source-inspected**) |
| `specialisation` | A dedicated lab machine with a separate boot entry | Only on a **disposable** machine. Selecting the old entry does not undo damage to disks |
| `specialisation` or modules on the workstation | none | **Forbidden** by [AGENTS.md](../../AGENTS.md) |

Settings for the preferred guest (**source-inspected** options in [qemu-vm.nix][nix-vm]):

```nix
virtualisation = {
  host.pkgs = import nixpkgs { system = "x86_64-linux"; };  # only when emulating
  memorySize = 16384;
  graphics = false;                       # serial console, captured by the host
  diskImage = null;                       # root on tmpfs: every run starts clean
  restrictNetwork = true;                 # no route to the host or outside
  mountHostNixStore = false;
  useNixStoreImage = true;                # store as an image, not a host mount
  useHostCerts = false;
  sharedDirectories = lib.mkForce { };    # no writable directory shared with the host
  qemu.options = [ "-cpu neoverse-v1" ];
};
```

This guest **evaluates** (**locally reproduced**). It was not built: 239 of its 244 derivations need an aarch64 builder (**blocked**). Upstream's memory layout for a 16 GB guest is `mem=7G`, `carve_base=0x200000000`, `carve_mb=8156` ([L3–L13][up-mem], **source-inspected**); whether it suits this QEMU machine is a **hypothesis**.

The stop conditions of [R01 §3.3](hosted-xnu.md#33-stop-conditions-explicit) apply unchanged.

## 4. Proposed module options and service lifecycle

The proposal is [proposed-module.nix](../../experiments/07-nixos/proposed-module.nix). It is a design, not exported by the flake. Runtime behaviour is **hypothesis** unless marked.

### 4.1 Two separate halves

| | Bridge (R05) | Hosted XNU lab |
| --- | --- | --- |
| Option | `services.darwinbox.bridge` | `darwinbox.lab.hostedXnu` |
| Runs as | The logged-in user, no root | Root, inside a disposable arm64 guest |
| Starts | Socket activation or graphical session | By hand only |
| Kernel changes | None | Boot parameters and two modules, in the guest |
| Default | Off; has no default package | Off; has no default package |

They share no options, so enabling the bridge can never bring in a kernel module.

### 4.2 Options

| Option | Type and default | Refused when |
| --- | --- | --- |
| `bridge.enable` | bool, `false` | `package` is unset |
| `bridge.package` | package, **no default** | |
| `bridge.remote` | string or null, `null` | |
| `bridge.credentialFile` | absolute path string or null | Inside the Nix store, or a Nix path literal |
| `bridge.projectDirs` | list of paths below `$HOME`, `[ ]` | Absolute path, or contains `..` |
| `bridge.waylandSocket` | string, `wayland-0` | Contains `/` |
| `hostedXnu.enable` | bool, `false` | Not aarch64 |
| `hostedXnu.disposable` | bool, `false` | Not set to `true` |
| `hostedXnu.modules` | package, **no default** | Built for another kernel, or not versions 6 and 9 |
| `hostedXnu.linuxMemory`, `carveBase`, `carveMiB` | `7G`, `0x200000000`, `8156` | |
| `hostedXnu.kernelCollection` | absolute path string | Inside the Nix store, or a Nix path literal |

**Locally reproduced (evaluation only):** [eval-tests.nix](../../experiments/07-nixos/eval-tests.nix) passes 16 tests on these rules. Weakening three of the rules made the three matching tests fail. `disposable` is only the operator's statement; Nix cannot verify it.

### 4.3 Bridge service

- **Lifecycle.** A user socket starts the service on demand. It stops with the graphical session, restarts on failure after 5 s, and has a memory limit.
- **Local IPC.** One Unix socket, `$XDG_RUNTIME_DIR/darwinbox/bridge.sock`, mode `0600` in a `0700` directory. The bridge must still check the peer's user ID.
- **Network.** With `remote = null` the service cannot open IP sockets. With a remote it makes outbound connections only; no firewall port is opened. R05 must provide mutual authentication and encryption.
- **Files.** `$HOME` is hidden except for the listed project directories, which are writable. The nested case (R06's shared source tree) should share one project, never the whole home directory.
- **Credentials.** Passed with `LoadCredential`, so they appear in neither the store nor the command line. Signing keys stay in the Mac's keychain (R06).

**Sandbox check (locally reproduced)** with transient user units on systemd 260 and a stand-in script:

| Check | Result |
| --- | --- |
| `~/.ssh` | Hidden |
| Listed project directory | Visible and writable |
| `/etc` | Read-only |
| IP sockets with `AF_UNIX` only | Refused |
| Wayland socket | **Hidden by `ProtectHome`**, so it must be added back by name |
| Session D-Bus socket | Hidden, and kept hidden: through it a compromised bridge could start unsandboxed units |
| `StateDirectory` | Writable |

GPU access, socket activation, credentials and portals were not tested (**blocked/unknown**). Hiding the session bus also blocks notifications and portals; a filtered bus proxy may be needed (**hypothesis**).

### 4.4 Desktop entries

- **The bridge must not write launchers itself.** An entry's `Exec` line runs outside the sandbox, so a compromised bridge could plant commands.
- **Proposal.** The bridge writes a plain list (bundle ID, name, icon) to its state directory. A separate small tool, run by the user, creates `~/.local/share/applications/darwinbox-<id>.desktop`.
- **Rules for that tool.** The `Exec` line is a fixed template, `darwinbox-launch <id>`. The ID must match `[A-Za-z0-9.-]+`. Names have control characters and newlines removed. Icons are size-limited and re-encoded.
- **Cleanup.** The tool removes only `darwinbox-*` entries that are no longer listed. Icons and names from Apple apps stay on the user's machine and are never committed.

A static entry for the bridge itself can come from the Nix package.

### 4.5 Garbage collection and caches

- **What to expect.** The three shells hold 2.4–2.6 GiB each, with some overlap (**locally reproduced**). They are not protected from garbage collection unless a profile or `result` link refers to them.
- **Keep a shell:** `nix develop .#kmod-aarch64 --profile <dir>/kmod`. Delete the profile links to release it.
- **Old lab guests** are `result` links; remove the link, then collect.
- **Not covered by Nix:** disk images, logs and kernel collections under `/var/lib/darwinbox-lab`. Delete them by hand.
- **Do not upload `xnu.ko`.** A future module package should set `allowSubstitutes = false` and `preferLocalBuild = true`. Neither stops an upload tool: hosts that push every store path to a cache (a `post-build-hook` or a store watcher) need an exclusion. This workstation has no `post-build-hook`, but it does run a binary-cache service; whether that uploads automatically was not checked (**blocked/unknown**).

## 5. Proprietary inputs, dry run and rollback

### 5.1 What goes where

**Anything in `/nix/store` is readable by every local user and may be copied to other machines or caches.** So proprietary files never enter it.

| Input or output | Location | In Git | In the Nix store |
| --- | --- | --- | --- |
| Research tools, kernel tree, `fki.ko` | Nix store | Expressions only | Yes |
| `xnu.ko` | Built locally from source | No | Local only, never uploaded |
| PureDarwin `kc-free.bin`, upstream-reported to be free of Apple binaries ([L50][hs-free]) | `/var/lib/darwinbox-lab` | No | Only after a license review; not proposed now |
| Apple kernelcache, `kc-apple.bin`, trust cache, system disk, IPSW | Operator's lab machine, root-only | **Never** | **Never** |
| SDKs, KDKs, Xcode | Operator's Mac | **Never** | **Never** |
| Signing keys, credentials | Keychain, or a root- or user-only file | **Never** | **Never** |

**Patterns to reject in review** (**hypothesis**, project policy):

- `requireFile`, `fetchurl` or `builtins.path` for any Apple file: all copy into the store.
- A path literal such as `./kc.bin`, or a `types.path` option: it can be copied when interpolated.
- An untracked Apple file in this repository: a `path:` flake reference copies the whole directory, ignoring `.gitignore`.
- **Upstream's `link.sh`** in any derivation, shell hook or unit: it downloads from Apple ([L120–L130][hs-link], **upstream-reported**). Only the operator may run it, by hand.

**How the kernel finds the file.** `xnu.ko` loads its image by name through the firmware loader ([L2743][xnu-image], [fki_common.c L54–L57][fki-blob], **source-inspected**). NixOS points that loader at a store path, but Linux still falls back to `/lib/firmware` (`drivers/base/firmware_loader/main.c` L472–L478, **source-inspected**). In the guest, a link from `/lib/firmware/xnu` to `/var/lib/darwinbox-lab` should therefore work without using the store (**hypothesis**). `kernelCollection` is not yet connected to it.

### 5.2 Dry run

These change neither the running system nor the boot menu. Run them from the repository root.

```sh
# Flake: evaluate everything, then show what would be built or downloaded
nix flake check --all-systems --no-build
nix build --dry-run .#devShells.x86_64-linux.kmod-aarch64
nix flake lock --no-update-lock-file

# Proposed options
nix eval --raw --impure --expr \
  'import ./experiments/07-nixos/eval-tests.nix { nixpkgs = (builtins.getFlake (toString ./.)).inputs.nixpkgs; }'

# Preview garbage collection
nix-store --gc --print-dead
```

For a **future** bridge test, on a configuration the operator owns (not run here):

```sh
nixos-rebuild dry-build --flake .#<host>     # evaluate and list builds
nixos-rebuild build --flake .#<host>         # build, do not activate
nix store diff-closures /run/current-system ./result
nixos-rebuild build-vm --flake .#<host>      # try it in a guest
```

`nixos-rebuild test` and `dry-activate` are not in this list. `test` activates the configuration, and `dry-activate` runs parts of the activation logic; both need operator approval.

### 5.3 Rollback

| Change | Rollback |
| --- | --- |
| Flake or lock update | `git revert <commit>`, then `nix flake check` |
| Bridge, this session | `systemctl --user stop darwinbox-bridge.socket darwinbox-bridge.service` |
| Bridge, system configuration | Set `enable = false` and rebuild, or the operator runs `nixos-rebuild switch --rollback` |
| Bridge data | Remove `~/.local/state/darwinbox` and `~/.local/share/applications/darwinbox-*.desktop` |
| Lab guest | Stop QEMU. With `diskImage = null` nothing remains |
| Lab guest that hangs | Kill QEMU from the host. Do not debug it live |
| `fki.ko` in a guest | `systemctl stop darwinbox-lab-fki`. It can hang while pages are held ([L839–L854][fki-exit], **source-inspected**); then discard the guest |

A NixOS rollback restores configuration, not data. Anything hosted XNU wrote to a disk stays written.

## 6. Test plan

| ID | Test | Pass criterion | Status |
| --- | --- | --- | --- |
| N1 | Flake checks and docs check, x86_64 | Exit 0 | **Locally reproduced** |
| N2 | Loader test with Nix clang and gcc | 85 `ok` each | **Locally reproduced** |
| N3 | Cross-compile both modules | Both link; stripped output identical in two directories | **Locally reproduced** |
| N4 | Option evaluation tests | `ok: 16 tests` | **Locally reproduced** |
| N5 | `nix develop --command python3 scripts/check_docs.py` on aarch64 | Exit 0 | **Blocked:** no aarch64 host |
| N6 | Build modules natively in the guest's own configuration, compare with N3 | Same config; differences explained | **Blocked:** no aarch64 builder |
| N7 | Build and boot the empty lab guest, without modules | Shell on the serial console; `/proc/cmdline` correct; no trace after shutdown | **Blocked:** builder and operator approval |
| N8 | Start `darwinbox-lab-fki` in that guest | R01 S2 criteria. Also confirm that `-cpu max` is refused | **Blocked:** operator approval |
| N9 | Bridge unit with R05's real program | Window appears; the §4.3 checks still hold | **Blocked:** needs R05 |

## 7. Limitations

- Nothing in this note was tested on aarch64 hardware or in a guest.
- The kernel tree is for compile checks. It has not been compared with a native module build.
- Only one kernel version was compiled. Newer and older kernels are **blocked/unknown**.
- The license statements summarize SPDX headers and upstream documents. They are not legal advice.
- The feature readings of QEMU and Linux in §3.4 come from reading source, not from a boot.

[rev]: https://github.com/AFK-surf/xnulinux/tree/e1aacf6ce3018139ac3457b0e540056818fd3af1
[nixpkgs]: https://github.com/NixOS/nixpkgs/tree/0a961f2ba865a8881a7689536f72d7a37a9b0c9b
[nix-cpu]: https://github.com/NixOS/nixpkgs/blob/0a961f2ba865a8881a7689536f72d7a37a9b0c9b/nixos/lib/qemu-common.nix#L44
[nix-vm]: https://github.com/NixOS/nixpkgs/blob/0a961f2ba865a8881a7689536f72d7a37a9b0c9b/nixos/modules/virtualisation/qemu-vm.nix#L436-L910
[nix-shared]: https://github.com/NixOS/nixpkgs/blob/0a961f2ba865a8881a7689536f72d7a37a9b0c9b/nixos/modules/virtualisation/qemu-vm.nix#L1233-L1255
[readme-req]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/README.md#L107-L117
[ci]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/.github/workflows/modules.yml#L16-L27
[fki-ver]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L13
[fki-v5]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/linux/include/linux/fki.h#L13
[abi-ver]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L26
[fki-resolve]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L74-L104
[fki-carve]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L348-L392
[fki-arch]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L788-L837
[fki-exit]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L839-L854
[fki-blob]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_common.c#L54-L57
[fki-lic]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_common.c#L616
[fki-612]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L214-L233
[dev-hc]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L539-L544
[dev-shm]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_shm.c#L168-L173
[dev-chan]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_chan.c#L482-L487
[xnu-warn]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L446
[xnu-abicheck]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2355-L2368
[xnu-vercheck]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2690-L2691
[xnu-image]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2743
[xnu-lic]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2782
[boot-builtin]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/scripts/xnulinux-boot.sh#L80-L90
[up-mem]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/scripts/vm-install-fki-service.sh#L3-L13
[up-fki-unit]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/scripts/vm-install-fki-service.sh#L32-L48
[up-sudo]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/scripts/install-service.sh#L19-L26
[up-svc]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/scripts/install-service.sh#L42-L66
[dgx]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/tools/dgx-spark/README.md#L8-L10
[hs-xnu]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/hosted-service.md#L29
[hs-free]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/hosted-service.md#L50
[hs-iso]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/hosted-service.md#L110-L112
[hs-link]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/hosted-service.md#L120-L130
