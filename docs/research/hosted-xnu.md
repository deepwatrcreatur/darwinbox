# R01: Hosted XNU execution model and the x86-64 port boundary

- Issue: [#1](https://github.com/deepwatrcreatur/darwinbox/issues/1) · Brief: [tasks/01.md](tasks/01.md) · Branch: `research/01-hosted-xnu`
- Date: 2026-12-31. Author: R01 research worker (Claude Code agent).
- Upstream: [AFK-surf/xnulinux @ e1aacf6ce3018139ac3457b0e540056818fd3af1][rev] (commit dated 2026-12-25, "fix(xnu-patches): reject EL1 register sysctls when XNU runs at EL0 (#236)"). Every `xnulinux` link below is an immutable blob URL at that SHA. The XNU base it patches is `xnu-12377.121.6` ([README L119–L124][readme-build]). That XNU tree itself was **not** fetched or inspected here.

## Evidence vocabulary

This note uses [AGENTS.md](../../AGENTS.md) and [ADR-0004](../decisions/0004-evidence.md) labels on every claim:

| Label | Meaning here |
| --- | --- |
| **source-inspected** | I read the cited lines at the pinned SHA. This is a code reading only: the code may not behave this way at runtime. |
| **upstream-reported** | Upstream docs, README or commit text say so. Darwinbox has not reproduced it. |
| **locally reproduced** | I ran it on this workstation (see [§7](#7-local-experiment-and-environment)). |
| **hypothesis** | My inference or a proposed design. It needs a test. |
| **blocked/unknown** | Evidence is missing or not obtainable under the safety rules. |

No kernel module was loaded and no Apple binary was fetched. Boot configuration was not touched. The only thing executed was upstream's user-space loader test ([§7](#7-local-experiment-and-environment)).

## Summary

1. **Execution model (source-inspected).** In the shipped arm64 backend, hosted XNU is not a container and not a VM.
   - It is the XNU kernel running **at EL1, inside the Linux kernel's own address space**. It is entered from `insmod xnu.ko` on a Linux task stack, with Linux interrupts and preemption off and XNU's PAC keys loaded ([world.S L51–L117][world-call], [fki_arm64.c L175–L194][fki-enter]).
   - Linux keeps the hardware. XNU sees it only through ~40 numbered upcalls (`linux64_abi.h`), which `xnu.ko` maps onto the semantic FKI API exported by GPL `fki.ko`.
2. **Isolation (upstream-reported + source-inspected).** There is no isolation boundary between hosted XNU and the Linux kernel. Upstream states the tenant boundary is "the VM (or the machine), never the Linux" ([hosted-service.md L110–L112][hs-iso]).
   - Crash containment is best effort: kprobes on `__do_kernel_fault` and `die` turn most XNU faults into an aborted run instead of a host oops ([fki_arm64.c L216–L314][fki-faults], [xnu_main.c L467–L536][xnu-fault]).
3. **x86-64 boundary (source-inspected + hypothesis).** The arm64 dependency is not confined to `fki_arm64.c`. It runs through every layer:
   - the world switch (`world.S`);
   - the 12,416-line XNU machine-layer patch (`0001`), including XNU's EL0 vectors, `sleh` entry, pmap/TTBR sharing, `TPIDR*`/`MPIDR`/`CNTVCT` use and the PAC signing of thread state;
   - the **shared ABI header**, which carries arm64 register names (ESR, PSTATE, TPIDRRO, MPIDR slots, a 520-byte NEON block, PAC key ops);
   - the payload: macOS 27 kernel collection, Apple kexts such as APFS, and userland, all arm64/arm64e.
4. **x86-64 verdict: NO-GO for implementation now. GO for three narrow, falsifiable research spikes** ([§6](#6-x86-64-feasibility-gate-and-gono-go)). An x86 port means a new XNU machine layer and a new FKI backend. It also needs an answer, owned by R02, to "what x86-64 Darwin userland and kexts run on it". The window bridge (R05) must not wait for it.
5. **Local result (locally reproduced).** Upstream's `xnu.ko` loader test (Mach-O load, fixups, boot args and ADT, run in user space under ASan/UBSan) passes 85/85 on this x86-64 NixOS host with gcc 15.3.0. This shows the loader logic is architecture-neutral. It says nothing about hosted execution.

---

## 1. Pinned source map

### 1.1 Component and license layout

| Path | Role | License | Evidence |
| --- | --- | --- | --- |
| `fki-ko/` | `fki.ko`, the GPL side: CPUs, memory carve-out, faults, IPIs, files, net, host calls, channels, shm | GPL-2.0-only | **source-inspected** [README L162–L185][readme-layout] |
| `xnu-ko/` | `xnu.ko`, the APSL side: loads the kernel collection, world switch, upcall dispatcher. Calls Linux only through `fki_*` | APSL-2.0, `MODULE_LICENSE("Proprietary")` (taints the kernel) | **source-inspected** [xnu_main.c L1–L17][xnu-head], [L2780–L2783][xnu-modlic] |
| `xnu-patches/` | 27 patches to XNU: `LINUX64` machine layer, host devices, boot without iBoot, macOS 27 userland fixes, and more. Shared header `linux64_abi.h` | APSL-2.0 | **source-inspected** (file list below) |
| `kexts/` | hosted-side drivers (CPU, disk, display, input, net, DRM bridge, shm, USB, channels, keystore) | APSL-2.0 / BSD-2-Clause-Patent | **source-inspected** [README L162–L185][readme-layout] |
| `linux/drivers/fki` | minimal in-tree FKI **v0 subset**. `xnu.ko` does not run on it | GPL-2.0-only | **upstream-reported** [upstream AGENTS.md L15–L16][up-agents] |

Upstream's own rule is that a host-specific integration "lives in that host's own project and meets xnulinux at `fki.h`" (**upstream-reported**, [upstream AGENTS.md L24–L29][up-agents-host]). That makes `fki.h` the natural x86 seam ([§2.3](#23-the-fki_cap_el0-contract-is-the-only-non-el1-seam-and-it-is-unimplemented-here)).

### 1.2 Boot and module initialization sequence

| # | Step | Where | Evidence |
| --- | --- | --- | --- |
| 0 | The operator reserves XNU's "DRAM" by kernel command line: `mem=`, `nokaslr`, a fixed `carve_base`/`carve_mb`, with the carve-out outside Linux's RAM. Linux must be at EL1 (`kvm-arm.mode=nvhe` on VHE bare metal), with 4K pages, 48-bit VA, no LPA2, no S1PIE | [hosted-service.md L32–L39][hs-host], [production.md L31][prod-carve], [README L107–L117][readme-req] | **upstream-reported** |
| 1 | `insmod fki.ko` runs `fki_init`: `fki_arch_init` first refuses LPA2, S1PIE, VHE/EL2 and missing PAC, then allocates per-CPU alternate stacks and an optional CMA reservation. Then byte channels, `/dev/xnu-shm`, `/dev/xnu-hostcall` and netdev `xnu0` | [fki_common.c L555–L598][fki-init], [fki_arm64.c L788–L837][fki-archinit] | **source-inspected** |
| 2 | `fki.ko` resolves unexported kernel symbols (`set_memory_x`, `alloc_contig_pages`, `cma_alloc`, `swapper_pg_dir`, `__pud_alloc`, `efi_mem_type`, …) by registering a kprobe on `kallsyms_lookup_name` | [fki_arm64.c L52–L104][fki-resolve] | **source-inspected** |
| 3 | `insmod xnu.ko` runs `xnu_init`. It checks `fki_version()`, `ram_mb` and the UUIDs. It reads `FKI_CAP_EL0`, waits for Linux's RNG, loads the RAM disk and trust-cache blobs and opens the console channel and the host files (keystore, disk). It loads the image from the firmware path (`macho_load`) and draws random XNU kernel and user PAC keys | [xnu_main.c L2684–L2773][xnu-init] | **source-inspected** |
| 4 | Mode dispatch. `mode=1` is a smoke test: rebase, then call XNU's own `strlen` and `crc32` inside the XNU world. `mode=2` runs a bare kernel in a vmalloc region with synthetic physical addresses. `mode=3` runs a kernel collection, through `run_m2b` (EL1) or `run_m2b_el0` | [xnu_main.c L263–L286][xnu-m1], [L2521–L2636][xnu-m2b] | **source-inspected** |
| 5 | `run_m2b` allocates physically contiguous DRAM (carve-out, then reservation, then CMA, then `alloc_contig_pages`). It builds one bootstrap L2 of 2 MiB blocks and asks `fki_window_l1` for Linux's TTBR1 L1 table under L0[511]. It plugs the L2 into a free L1 slot and copies the Mach-O there | [xnu_main.c L2536–L2588][xnu-m2b-el1], [fki_arm64.c L457–L641][fki-contig] | **source-inspected** |
| 6 | `build_boot` binds the task to Linux CPU 0 and maps each Linux CPU's MPIDR to a slot. It writes `boot_args` v2, an ADT (`/chosen`, `/cpus`, model and identity properties), a random seed and a framebuffer | [xnu_main.c L1349–L1420][xnu-buildboot] | **source-inspected** |
| 7 | `enter_arm_init` resolves and validates XNU symbols (`_arm_init`, `_linux64_hook`, `_linux64_abi_version`, …) and enforces `LINUX64_ABI_VERSION == 9`. It writes the upcall address into `linux64_hook`, registers the fault hook for `[0xffffffe000000000, 0xfffffffc00000000)` and records Linux's TCR/TTBR0 for the XNU world. It starts helper threads for the secondaries, then calls `arm_init` through `xnu_world_call` | [xnu_main.c L2321–L2496][xnu-enter] | **source-inspected** |
| 8 | Inside XNU, `arm_vm_init` builds XNU's own kernel tables and calls `LINUX64_CALL_KERNEL_TABLES`. The host copies XNU's L1 entries 384–495 into Linux's shared L1 page | [0001 L4195–L4225][p1-kt], [xnu_main.c L1156–L1185][xnu-kt], [L131–L132][xnu-l1] | **source-inspected** |
| 9 | Secondary CPUs: XNU's `cpu_start` issues `LINUX64_CALL_CPU_START(mpidr, cpu_data)`. The pre-created Linux kthread bound to that CPU then enters `linux64_cpu_entry` | [0001 L4690–L4745][p1-cpu], [xnu_main.c L538–L580][xnu-cpufn], [L1253–L1274][xnu-cpustart] | **source-inspected** |
| 10 | The run ends on a halt or restart upcall, a panic, a fatal assert, `stop_run`, or a fatal signal to the insmod task. `insmod` returns, other CPUs are kicked out, channels and shm are withdrawn and the fault hook is unregistered. `rmmod` cleans up the window slots | [xnu_main.c L745–L802][xnu-hook], [L2497–L2519][xnu-runend], [L2638–L2682][xnu-cleanup] | **source-inspected** |

The macOS 27 path (**upstream-reported**) links Apple's kexts from the macOS 27.3 kernelcache into `kc-apple.bin` on the user's machine. The kit is pinned to one macOS build. The default PureDarwin collection `kc-free.bin` contains no Apple binaries ([hosted-service.md L9–L67][hs-ship]). The kept Apple kexts include `com.apple.filesystems.apfs` and `com.apple.security.sandbox` (**source-inspected**, [keep.txt L1–L56][keep]).

### 1.3 Host calls and ABI (`linux64_abi.h` and its callers/callees)

**Calling convention (source-inspected)** ([linux64_abi.h L10–L22][abi-conv]):
- XNU calls host functions with `blr linux64_hook`: x0 = call number, x1 and x2 = arguments. A nonzero return ends the run.
- Request structs live in XNU memory, because both sides share the kernel address space.
- The version is `LINUX64_ABI_VERSION 9` ([L26][abi-ver]), checked in both directions at boot ([xnu_main.c L2355–L2368][xnu-abicheck]).

Chain: XNU `linux64_call()` → `xnu_world_upcall` (world.S: save XNU callee-saved and d8–d15, save TPIDR/TPIDRRO, switch TTBR0/TCR back to Linux's, swap PAC keys to Linux's) → `xnu_hook` (per-CPU accounting, stop and fatal-signal checks) → `xnu_hook_body` → `fki_*` → Linux. The return path reverses each step ([world.S L129–L190][world-upcall], [xnu_main.c L745–L802][xnu-hook]).

| Class | Calls ([linux64_abi.h L28–L74][abi-calls]) | `xnu.ko` handler | FKI callee | Evidence |
| --- | --- | --- | --- | --- |
| Boot/MMU (EL1 host) | 210 `KERNEL_TABLES` | [L1156–L1185][xnu-kt] | `fki_window_set` (TLBI VMALLE1IS) | **source-inspected** |
| MMU (EL0 host only) | 211–214 `KMAP/KUNMAP/KFLUSH/KMAP_TXN`, 220–224 `AS_*`, 229 `ICACHE_FLUSH` | [L1006–L1033][xnu-as], [L1283–L1335][xnu-kmap] | `fki_high_*`, `fki_as_*`: **stubs returning `-EOPNOTSUPP`** on arm64 ([fki_arm64.c L699–L773][fki-el0stub]) | **source-inspected** |
| User contexts (EL0 host only) | 226–228, 231 `UTCB_*`, 230 `USER_PAC_OP` | [L851–L1005][xnu-utcb] | `fki_utcb_*`: stubs | **source-inspected** |
| Scheduling/time | 810 `IDLE` (ns to next timer, pending-IPI word), 811 `PREEMPTED`, 812 `WALLCLOCK`, 840 `CPU_START`, 841 `IPI` | [L1186–L1202][xnu-idle], [L1253–L1280][xnu-cpustart] | `fki_idle_until`, `fki_yield`, `fki_realtime`, `fki_thread_wake`, `fki_kick_cpu` ([fki_common.c L208–L291][fki-idle]) | **source-inspected** |
| Devices | 816/817 net, 818 input, 819 keystore, 820/821/823 disk, 822 random, 824 chan, 825 shm, 830 hostcall, 993–996 console/ramdisk | [L1034–L1155][xnu-dev] | `fki_net_*`, `fki_file_*`, `fki_random`, `fki_chan_*`, `fki_shm_publish`, `fki_hostcall` | **source-inspected** |
| Lifecycle/diagnostics | 992 `HALT`, 997 `ASSERT`, 998 `KPRINTF`, 999 `PANIC`, 9100 `USER_ENTER` | [L1203–L1252][xnu-panic] | `fki_log`, `fki_log_alert` | **source-inspected** |

Arm64-shaped fields baked into the **shared** ABI (source-inspected). An x86 port would have to version all of these:
- `LINUX64_CPU_SLOT(mpidr)`, packing MPIDR Aff0–Aff2 into 4096 slots ([L257–L271][abi-slot]);
- `linux64_utcb_req` with `x[31]`, `pstate`, `tpidr`, `tpidrro`, `esr` and a 520-byte `neon_ptr` ([L119–L144][abi-utcb]);
- PAC key enums IA/DA ([L146–L161][abi-pac]);
- the EL0 aperture VA `0xffffffe000000000` ([L81–L92][abi-aper]).

FKI itself ([fki.h][fki-h], version 6) mixes generic semantic calls (files, net, channels, threads, events) with arm64-only ones: `fki_pac_keys` with an `SCTLR_EL1` field ([L42–L46][fkih-pac]), `fki_utcb_regs` ([L48–L64][fkih-utcb]) and `fki_window_l1`, described in TTBR1 L0/L1 terms ([L96–L103][fkih-window]). **Hypothesis:** about half of `fki.h` (files, net, chan, shm, events, threads, time, random, hostcall) could be reused on x86 unchanged. The CPU, memory and fault half could not.

### 1.4 Scheduling, thread and process lifecycle

| Topic | Mechanism | Evidence |
| --- | --- | --- |
| Hosted CPUs | Each XNU CPU is a Linux task pinned to one Linux CPU: the insmod task is CPU 0, the others are kthreads from `fki_thread_start`. XNU runs there with Linux IRQs and preemption off until it makes an upcall | **source-inspected** [xnu_main.c L538–L580][xnu-cpufn]; [README L60–L62][readme-how] |
| Giving Linux time | `IDLE` sleeps in `schedule_hrtimeout_range` (≤20 ms, because XNU's devices are polled from its timers). `PREEMPTED` and `fki_yield` run `cond_resched` with IRQs on. XNU re-enabling its virtual interrupts lets Linux in every 2 ms, or on a pending ISR_EL1 at EL1 | **source-inspected** [xnu_main.c L1186–L1202][xnu-idle], [fki_common.c L208–L263][fki-idle], [0019 L1–L20][p19] |
| Linux running on XNU's stack | `fki_arch_linux_runs` switches to a per-CPU alternate stack when not on the task stack, and restores DAIF | **source-inspected** [fki_arm64.c L643–L680][fki-altstack] |
| XNU threads | XNU's own scheduler and `thread_invoke` run unchanged inside the hosted CPUs. Linux sees no XNU threads, only the pinned CPU tasks | **source-inspected** (inferred from the absence of Linux task creation per XNU thread and the counters in [linux64_abi.h L289–L305][abi-ctr]); the older plan in [m2.md L61][m2-threads] of "one kthread per XNU thread" is **not** what the pinned code does |
| IPIs | `IOCPU::signalCPU` → `LINUX64_CALL_IPI` → `fki_kick_cpu`: wake the idle task, or `smp_call_function_single_async` with an atomic claim. XNU takes the pending IPI when it re-enables interrupts, returns to user space or idles | **source-inspected** [fki_common.c L265–L291][fki-kick], [0001 L2400–L2460][p1-ipi]; **upstream-reported** [smp.md L33–L44][smp-ipi] |
| Spinlocks | Paravirtual ticket locks: waiters sleep in the host and are kicked. Spinning periodically relaxes to the host | **source-inspected** [0005 L1–L8][p5], [0022][p22] |
| TLB coherence | XNU uses broadcast `TLBI …IS` on its own ASIDs, so no TLB-shootdown IPIs are needed. Every world switch drops the local TLB | **upstream-reported** [smp.md L43–L44][smp-ipi]; **source-inspected** [world.S L17–L49][world-mm] |
| Limits | ≤32 CPUs (`LINUX64_MAX_CPUS`). Tested to 16 | **source-inspected** [linux64_abi.h L273–L278][abi-maxcpu]; **upstream-reported** [smp.md L79–L83][smp-steps] |
| Process lifecycle | fork, exec and exit are stock XNU BSD code, with small macOS 27 fixes: `pipe2`, `dup3`, vfork as fork, and a log line for `nosys` | **source-inspected** [0004 L1–L20][p4] |

### 1.5 Exception and syscall dispatch

| Path | Mechanism | Evidence |
| --- | --- | --- |
| XNU **kernel** faults (EL1) | Linux's `VBAR_EL1` stays in place. A kprobe on `__do_kernel_fault` (and best effort on `die`) offers faults whose FAR or PC is in XNU's window to `xnu_fault`. This does not resolve them inside the probe: it rewrites the PC to `xnu_fault_tramp`, which saves all GPRs and Q registers, sets PAN and calls XNU's `vm_fault` in XNU's context (`xnu_fault_deferred`), then `eret`s to retry, recover or abort. x18 (Linux SCS) is fixed up if the thread migrated | **source-inspected** [fki_arm64.c L216–L314][fki-faults], [xnu_main.c L386–L465][xnu-deferred], [world.S L192–L293][world-tramp] |
| Unresolvable kernel fault | Logged with the FP chain. It returns to `xnu_world_fault_abort`, which restores Linux keys and MM and ends the run (it does not oops Linux). If the `die` probe fails to register, "foreign non-abort exceptions oops" | **source-inspected** [xnu_main.c L483–L536][xnu-fault], [fki_arm64.c L289–L291][fki-die] |
| User-mode entry | `linux64_el0_run(ss)` saves Linux's `SP_EL0`, `VBAR_EL1`, x18 and `SCTLR_EL1` at the top of the XNU kernel stack. It **installs `linux64_el0_vectors` in `VBAR_EL1`**, loads the user state and NEON registers, sets the TSD in `TPIDRRO_EL0` and `eret`s to EL0. User code runs with IRQs unmasked and FIQ masked | **source-inspected** [0001 L4834–L4905][p1-el0run]. This refines the earlier plan, "Linux keeps the vectors" ([m2.md L19][m2-vbar]): in user mode the vectors are XNU's |
| User exception (SVC, abort) | The vector saves a frame, restores Linux's `SP_EL0`, `VBAR`, x18 and `SCTLR` and XNU's `TPIDR_EL0`, then calls `linux64_el0_exception` → stock `sleh_synchronous`. Stock XNU then dispatches the SVC by `x16` (Mach trap negative, BSD syscall positive) | **source-inspected** [0001 L4945–L4960][p1-vec], [L5000–L5050][p1-el0exc], [L6286–L6334][p1-sleh] |
| Host IRQ during user code | It arrives on XNU's EL0 vector with `esr = ~0`. XNU masks its virtual interrupts, calls `PREEMPTED` (Linux handles the IRQ), then delivers XNU's due timer or pending IPI as `sleh_irq`/`sleh_fiq` would | **source-inspected** [0001 L6288–L6311][p1-sleh] |
| `mach_absolute_time` fast path | Answered in the EL0 vector from `CNTVCT_EL0` scaled, without a full exception | **source-inspected** [0020 L1–L30][p20] |
| User PAC | Per-process keys derived from XNU's random user keys XORed with `jop_pid`/`rop_pid`. arm64 (non-e) processes run with EnIA/IB/DA/DB cleared. Thread state is signed once per entry | **source-inspected** [xnu_main.c L804–L849][xnu-upac], [0001 L6139–L6175][p1-tbr]; **upstream-reported** [production.md L93][prod-perf] |

### 1.6 Address spaces, page tables and memory mapping

| Topic | Mechanism | Evidence |
| --- | --- | --- |
| Kernel half | Linux's TTBR1 4-level, 4K table. XNU's kernel VA `0xffffffe000000000–0xfffffffbffffffff` lies inside Linux's L0[511]. XNU owns L1 entries 384–495, which Linux leaves empty, and the hardware walks XNU's own L2/L3 tables. XNU never writes TTBR1, TCR, MAIR or SCTLR (except SCTLR's PAC enables around EL0) | **source-inspected** [xnu_main.c L131–L132][xnu-l1], [L374–L385][xnu-va], [fki_arm64.c L548–L641][fki-window]; **upstream-reported** [m2.md L64–L76][m2-vm] |
| User half | XNU's user pmaps are installed in TTBR0 with XNU's own ASIDs and T0SZ. `TO_XNU_MM`/`TO_LINUX_MM` swap TTBR0/TCR and flush the local TLB on every world switch. TCR.A1 is cleared in XNU's world because ASID-in-TTBR0 differs from Linux's A1=1 | **source-inspected** [world.S L17–L49][world-mm], [xnu_main.c L2459–L2475][xnu-tcr] |
| Physical memory | One physically contiguous, 2 MiB-aligned region with real PAs (carve-out outside Linux RAM, checked against the EFI map, kernel image and iomem), so XNU's tables use real PAs | **source-inspected** [fki_arm64.c L326–L544][fki-carve] |
| Memory attributes | XNU's attribute indices are matched to Linux's MAIR (WB=0, nGnRnE=3). WRITECOMB and WRITETHRU are remapped | **upstream-reported** [m2.md L76][m2-vm]; patch [0006][p6] **not inspected in detail** |
| Page size | The hardware granule is the host's 4 KiB. The XNU VM page is 4 KiB, or 16 KiB over 4 KiB with `linux64_vm16k=1` (PAGE_RATIO 4), which upstream makes the default. The commpage reports the kernel's `PAGE_SHIFT` to 64-bit user space. The user VA span is 47 bits | **source-inspected** [0001 L2070–L2095][p1-vm16k], [L2124–L2140][p1-commpage], [L7321–L7345][p1-vmparam]; **upstream-reported** [production.md L105][prod-vm16k] (memory-bound code up to 1.6× slower than native) |
| Host frames in 16K VM pages | "Alias pages" let a 16 KiB VM page stand for four arbitrary 4 KiB host frames (GPU buffers) | **source-inspected** [0023 L1–L10][p23] |
| Sharing with Linux processes | `/dev/xnu-shm` (≤1 MiB of XNU memory, mmapped by a host process); `XNU_HOSTCALL_FOREIGN` (host service maps carve-out pages by PA); `XNU_HOSTCALL_XLATE`/`PIN` (host service pages → PAs XNU maps) | **source-inspected** [fki.h L263–L281][fkih-shm], [fki_hostcall.c L1–L55][fki-hc] |

### 1.7 Mach IPC and the userspace boundary

- **source-inspected:** none of the 27 patches touches `osfmk/ipc/`. Mach IPC, ports, the Mach trap table and the BSD syscall table run as stock XNU code inside the hosted kernel. Only machine-dependent entry and exit (above) and a few BSD syscalls change ([0004][p4]; file lists in [0001][p1]).
- **source-inspected:** the only paths between **hosted Mach/BSD user space and Linux user space** are host devices:
  - byte channels: `/dev/xnu-chan0` (console input), `chan1` (one process each side, `/dev/xnuchan1` in macOS, mode 0600, uid 501) and `chan2` (USB) ([fki.h L226–L262][fkih-chan], [XnuChan L1–L14][k-chan]);
  - `/dev/xnu-shm` ([XnuShm L1–L7][k-shm]);
  - the host-call channel to `xnudrmd` ([fki_hostcall.c L1–L19][fki-hc]);
  - the `xnu0` netdev (TCP/IP; SSH works across it per upstream).

  No Mach port crosses to Linux, and no Linux process can send a Mach message.
- **hypothesis:** a per-window bridge (R04/R05) must either run as a hosted macOS process that talks over a channel or `xnu0`, or add a new host-call class. Neither exists for windows today.
- **source-inspected:** Linux device nodes are root-only (`0600`) for `/dev/xnu-hostcall`, `/dev/xnu-shm` and `/dev/xnu-chan*` ([fki_hostcall.c L539–L543][fki-hcdev], [fki_shm.c L168–L172][fki-shmdev], [fki_chan.c L484–L486][fki-chandev]).

### 1.8 Hardware delegation

| Device | Hosted side | Linux side | Copy/zero-copy | Evidence |
| --- | --- | --- | --- | --- |
| CPU | `XnuCPU` registers IOCPUs; start and IPIs go through the host | pinned kthreads | n/a | **source-inspected** [XnuCPU L1–L9][k-cpu] |
| Block/FS | `XnuDisk`, an IOBlockStorageDevice over a whole GPT/APFS image file. Synchronous I/O through a bounce buffer; flush is `fsync` | `fki_file_rw`/`sync` (`vfs` in Linux context) | copy (bounce) | **source-inspected** [XnuDisk L1–L10][k-disk], [fki.h L205–L220][fkih-file] |
| Network | `XnuEthernet` en0 polls 1–10 ms | netdev `xnu0`; Linux routes, NATs, DHCP | copy per frame | **source-inspected** [XnuEthernet L1–L8][k-eth], [fki_common.c L324–L430][fki-net] |
| Display | `XnuDisplay` (IOMobileFramebufferLegacy) over a framebuffer in XNU boot data; virtio-gpu stage stubbed out | Linux reads the framebuffer (dumps, `xnu-vt`, WebRTC); mode via `fb_mode` param | whole-desktop scanout, not per window | **source-inspected** [XnuDisplay L1–L5][k-disp]; **upstream-reported** [display.md L1–L20][d-display] |
| GPU | `XnuDrm` user client: Mesa Venus in the macOS process → host call → `xnudrmd` → Linux render node. BOs are Linux pages mapped into the task. Metal via metal2vulkan | `xnudrmd` (virtio-gpu Venus, or virglrenderer) | BO zero-copy; `newBufferWithBytesNoCopy` and IOSurface copies remain | **source-inspected** [XnuDrm L1–L14][k-drm]; **upstream-reported** [production.md L42–L75][prod-gpu]. Detail belongs to R03 |
| Audio | `XnuShm` 64 KiB + AudioServerPlugIn ring | `xnu-sound-play` reads `/dev/xnu-shm` | shared memory, no copy through either kernel | **source-inspected** [XnuShm L1–L7][k-shm]; **upstream-reported** [sound.md L1–L12][d-sound] |
| Input | `XnuInput` HID keyboard and tablet from evdev records | `tools/hosted/xnu-input.py` appends to the `input_in` file | polled file | **source-inspected** [XnuInput L1–L9][k-input] |
| USB | `XnuUsb` transport under Apple's AppleUSBVHCI | process on channel 2 holding the real device | message copies | **source-inspected** [XnuUsb L1–L4][k-usb] |
| Keystore/SEP stand-in | `XnuEAN` redirects AppleNVMeEAN entry points to a host file | keystore file | n/a; fresh each boot | **source-inspected** [XnuEAN L1–L14][k-ean]; **upstream-reported** [hosted-service.md L160][hs-gaps] |

---

## 2. ARM64 assumption inventory and x86-64 gap table

### 2.1 Gap table

"Equivalent" means an x86-64 facility could fill the same role. It does not mean a drop-in replacement.

| Area | arm64 assumption (pinned source) | x86-64 equivalent | Gap / hard blocker | Labels |
| --- | --- | --- | --- | --- |
| **Execution levels** | Linux non-VHE at EL1; XNU kernel at **the same EL1**; user at EL0. `fki.ko` refuses EL2/VHE ([fki_arm64.c L795–L821][fki-archinit]) | Linux and XNU at CPL0 in the same kernel; user at CPL3 | Feasible in principle. XNU's x86 kernel uses `%gs`-relative per-CPU data, which conflicts with Linux's GS base the same way `TPIDR_EL1` did on arm64 (moved to `TPIDR_EL0` on arm64: [world.S L1–L8][world-head], [smp.md L12][smp-table]). On x86, every entry, upcall and forwarded fault would need `swapgs`/GS-base and FS-base discipline | arm64: **source-inspected**; x86: **hypothesis** |
| **Exceptions/traps** | Kernel faults reach XNU through kprobes on arm64 `__do_kernel_fault`/`die` plus an `eret` trampoline; user mode swaps `VBAR_EL1` ([0001 L4834–L4905][p1-el0run]) | Kernel: a kprobe or hook on `exc_page_fault` → fixup paths. User: swap the IDT (`lidt`) during the user run, or hook Linux's entry | **Hard.** Linux x86 entry code is `noinstr` (kprobes refused on much of it). NMI, MCE, #DB, #DF and IST stacks must stay Linux's while XNU's IDT is live. FRED changes entry on newer CPUs (FRED absent on this host: [§7](#7-local-experiment-and-environment)). No upstream code exists | arm64: **source-inspected**; x86: **hypothesis**, **blocked/unknown** (no prototype) |
| **Syscall entry** | `svc` → XNU's own EL0 vector → `sleh_synchronous` ([0001 L6286–L6334][p1-sleh]) | `syscall` → `MSR_LSTAR`. XNU x86 BSD/Mach class in `rax` (`0x2000000`/`0x1000000`) | Swap `LSTAR` (and `STAR`/`SFMASK`) per CPU on each user run, or intercept in Linux entry. The cost per world switch has not been measured | **hypothesis** |
| **Page tables** | TTBR0/TTBR1 split: XNU owns L1[384–495] under Linux's L0[511] and swaps only TTBR0/TCR ([world.S L17–L49][world-mm]) | A single CR3 covers both halves | **Hard.** No independent user-half swap: each XNU user pmap's PML4 must carry Linux's kernel entries (256–511) **and** XNU's, kept in sync. The ASID trick becomes PCID-vs-PCID coexistence (Linux allocates PCIDs dynamically; PCID **not** reported by `/proc/cpuinfo` here). KPTI is usually off on AMD; if on, it doubles the problem | **hypothesis** |
| **Kernel VA layout** | XNU 4K arm64 kernel window inside Linux's top L0 slot | XNU x86_64's kernel window is believed to start at `0xffffff8000000000`, which is Linux's PML4[511] (Linux text, modules, fixmap at its top) | XNU would have to use only PDPT entries Linux leaves empty in PML4[511], or be relinked elsewhere. Not checked against XNU or Linux source at a pinned rev | **hypothesis** / **blocked/unknown** |
| **Page size** | 4 KiB host granule; XNU VM 4K or 16K-over-4K (`vm16k`); commpage reports the kernel `PAGE_SHIFT` ([0001 L2070–L2140][p1-vm16k]) | Native 4 KiB. x86_64 macOS userland expects 4 KiB | No hardware 16 KiB granule on x86. Translated arm64 binaries built for 16 KiB alignment need the `vm16k`-style PAGE_RATIO 4 design. R02 must say which page size AOT output assumes | arm64: **source-inspected**; x86: **hypothesis** |
| **PAC / pointer auth** | **Mandatory**: kernel and user keys swapped on every world switch; per-process user keys; arm64e userland, kexts and thread-state signing ([fki_arm64.c L139–L202][fki-keys], [xnu_main.c L804–L849][xnu-upac]) | None. CET shadow stack (user `user_shstk` reported here) is not pointer signing; IBT is Intel-only | **Hard for arm64e payloads.** An x86 XNU kernel has no PAC; arm64e userland must be translated with PAC stripped or emulated (R02). Signed `thread_state` and PAC-dependent ABIs must be defined away | arm64: **source-inspected**; x86: **hypothesis** |
| **SMP / CPU identity** | MPIDR-based slots (`LINUX64_CPU_SLOT`) in the shared ABI; IPIs as host kicks; **no TLB-shootdown IPIs** thanks to broadcast `TLBI IS` ([smp.md L43–L44][smp-ipi]) | APIC IDs for identity; host kicks for IPIs | **Hard.** x86 XNU pmap shoots down TLBs by IPI. Target CPUs run XNU with IRQs masked, so a shootdown becomes kick-and-wait through the host (latency and deadlock risk). AMD `INVLPGB` broadcast invalidation could avoid IPIs, but it is **not** reported here | arm64: **source-inspected**; x86: **hypothesis** |
| **Atomics / memory ordering** | Weakly ordered arm64 with explicit `dsb/isb/tlbi`; per-CPU counters avoid out-of-line atomics ([xnu_main.c L591–L597][xnu-acct]); host/XNU shared words use atomic or/xchg ([linux64_abi.h L234–L242][abi-events]) | TSO, `lock`-prefixed RMW, `mfence` | Kernel side: low risk (x86 is stronger). The risk is in **translated** arm64 user code (LL/SC and LSE → `cmpxchg`; acquire/release mapping), which is R02's scope | **hypothesis** |
| **System registers / commpage** | Kernel thread pointer in `TPIDR_EL0`, user TSD in `TPIDRRO_EL0`, timebase `CNTVCT_EL0`, CPU features from ID registers (with EL0 patching of corecrypto `mrs`), arm64 commpage feature bits ([0001 L2230–L2250][p1-tpidr], [0021][p21], [xnu_main.c L102–L111][xnu-fips]) | FS/GS base (x86 Darwin TSD), TSC/`rdtsc` with commpage nanotime scale, CPUID; x86_64 commpage at a different address and layout | **Contract needed.** Translated arm64 code expects the **arm64** commpage address, layout, TSD register and timebase; native x86 code expects x86's. The kernel must present the one the payload was built or translated for ([R02 audit: lift.rs L190–L215 maps commpage][anathema-lift]) | **hypothesis** |
| **FP/SIMD state** | NEON q0–q31 + FPSR/FPCR (528 bytes in the tramp, 520 in the ABI) ([world.S L200–L227][world-tramp], [linux64_abi.h L123–L128][abi-utcb]) | XSAVE area of variable size (AVX-512 present here, several KiB) | ABI field sizes are arm64-literal and must be versioned; `kernel_fpu_begin/end` discipline replaces `kernel_neon_begin` | **source-inspected** / **hypothesis** |
| **Timers / interrupts** | Generic timer left alone; deadlines via `IDLE` ([0007][p7]); IRQ preemption via vector | Linux owns the LAPIC timer and TSC-deadline | XNU x86 `rtclock`/`lapic` code must be replaced by host deadlines, like the arm64 layer | **hypothesis** |
| **Shadow call stack / BTI** | x18 follows the CPU; `hint #34` (BTI) landing pads ([world.S L1–L8][world-head], [smp.md L46–L54][smp-x18]) | Kernel IBT (Intel only, n/a on AMD); Linux kernel does not use CET shadow stacks | Lower risk on AMD; IBT needs `endbr64` at XNU entry points on Intel | **hypothesis** |
| **Mach-O / dyld / kexts** | arm64e kernel collection (MH_FILESET), chained fixups, Apple arm64e kexts from macOS 27.3, including APFS and Sandbox ([keep.txt][keep]) | x86_64 kernel collection; x86_64 kexts | **Hard blocker for "macOS 27 on x86 hosted":** the Apple kexts the macOS path keeps are Apple arm64e binaries. An x86 kernel needs x86_64 builds of them, which exist only in older x86 macOS releases. PureDarwin (`kc-free`, HFS+, source-built) is the only lawful all-source payload. The XNU source's x86_64 machine layer at `xnu-12377.121.6` is unaudited, though patches touch `__x86_64__` blocks and x86_64 denylists, so the code still exists ([0012][p12], [0001 L6884–L6903][p1-x86]) | **source-inspected** (arm64 side); **blocked/unknown** (x86 kexts, XNU x86 build) |
| **Host kernel hooks** | kprobe-based `kallsyms_lookup_name`, `set_memory_x`, `__pud_alloc`, `swapper_pg_dir` ([fki_arm64.c L52–L104][fki-resolve]) | Same techniques exist on x86 | Same fragility on both; stock-kernel compatibility is per kernel version (R07) | **hypothesis** |

### 2.2 Counting the port surface (source-inspected sizes)

| Artifact | Lines | x86 port status |
| --- | --- | --- |
| `fki-ko/fki_arm64.c` | 854 | rewrite (arch backend) |
| `fki-ko/fki_common.c`, `fki_chan.c`, `fki_hostcall.c`, `fki_shm.c` | 617 + 497 + 556 + 251 | **hypothesis:** mostly portable, apart from `fki_fpsimd_forget`/NEON calls and `PAGE_SIZE` assumptions |
| `xnu-ko/world.S` | 421 | rewrite |
| `xnu-ko/xnu_main.c` | 2,783 | partly portable (loader and dispatcher); arm64 asm in `this_slot`, PAC ops, TCR/TTBR, ESR decoding |
| `xnu-ko/macho.c`, `adt.c` | 297 + 38 | portable (**locally reproduced** compile and test on x86-64, [§7](#7-local-experiment-and-environment)) |
| `xnu-patches/0001-linux64-machine-layer.patch` | 12,416 | almost entirely arm64 machine-dependent (`osfmk/arm*`, pmap, locore, cswitch, sleh). An x86 equivalent is a new patch against `osfmk/i386`/`x86_64` |
| Patches 0002–0027 | 4,046 total | mixed; device and BSD patches (0002–0004, 0015, 0018, 0024, 0026, 0027) are mostly portable (**hypothesis**) |

### 2.3 The `FKI_CAP_EL0` contract is the only non-EL1 seam, and it is unimplemented here

- **source-inspected:** `fki.h` defines a second host model, with these capabilities ([fki.h L23–L27][fkih-caps], [L104–L144][fkih-el0]):
  - `FKI_CAP_EL0`: the hosted kernel runs at EL0;
  - `FKI_CAP_HIGH_WINDOW`: the host maps the kernel window (`fki_kmem_alloc`, `fki_high_map`, transactions);
  - host-managed user address spaces (`fki_as_*`) and user contexts (`fki_utcb_run` → stop kind syscall, pagefault, exception or interrupt).
- **source-inspected:** `xnu.ko` and the XNU patches fully implement the client side (`run_m2b_el0`, `xnu_world_call_el0`, EL0 corecrypto patching, `LINUX64_CALL_UTCB_*`) ([xnu_main.c L2590–L2636][xnu-m2b-el0], [world.S L295–L421][world-el0], [xnu_main.c L851–L1005][xnu-utcb]).
- **source-inspected:** both FKI backends in the tree, the arm64 one and the in-tree v0, stub every EL0 primitive ([fki_arm64.c L699–L773][fki-el0stub]). The user-space test exercises the EL0 path only against fake hosts ([test.c L1–L19][test-head]).
- **upstream-reported:** a non-EL1 host is expected to live "in that host's own project" ([upstream AGENTS.md L24–L29][up-agents-host]). I found no public implementation.
- **hypothesis:** this contract is the right shape for a **hypervisor-, microkernel- or emulator-style host**. The kernel never touches privileged state, and the host owns page tables and context switching, like a UML/gVisor/seL4-style split. It is **still an arm64 ISA contract**: XNU's arm64 code runs at arm64 EL0. Its use on x86 would be running arm64 XNU under a CPU emulator or translator that implements `fki_utcb_run` — performance unknown, and close to "emulated hardware", which [AGENTS.md](../../AGENTS.md) treats as not the goal. It is useful as a **design template** for an x86 FKI v7 capability set (`fki_as_*`/`fki_utcb_*` with arch-tagged register files), not as a shortcut.

---

## 3. Isolation and failure modes

### 3.1 Privilege boundary and blast radius

| Property | Finding | Label |
| --- | --- | --- |
| Trust boundary | None between hosted XNU and Linux. XNU code runs at EL1 in Linux's address space with Linux's TTBR1 mapped, so a compromised hosted kernel owns the host. Upstream: "The tenant boundary is the VM (or the machine), never the Linux. … Never run two users' hosted systems in one Linux." | **upstream-reported** [hosted-service.md L110–L112][hs-iso]; **source-inspected** [world.S L51–L117][world-call] |
| Hosted-userland → host | XNU's normal user/kernel boundary plus PAC. Upstream relaxes AMFI and SIP (`amfi_get_out_of_my_way=1`, `lp-sip0`), which disables Sandbox app protection and TCC file protection | **upstream-reported** [production.md L27–L30][prod-boot], [hosted-service.md L159][hs-gaps] |
| Host-userland → hosted kernel | Root-only device nodes. `xnudrmd` (root service) can ask FKI to translate and pin its pages and map carve-out pages. `fki_phys_peek` (exported) reads arbitrary RAM by PA. Module params `stop_run` and `fb_mode` are root-writable | **source-inspected** [fki_hostcall.c L1–L55][fki-hc], [L539–L543][fki-hcdev], [fki_arm64.c L316–L322][fki-peek], [xnu_main.c L95–L97][xnu-stop] |
| Host hardening weakened | Kernel taint (non-GPL module). kprobe-based `kallsyms_lookup_name` resolution. `set_memory_x` on vmalloc memory. A boot-time carve-out with `nokaslr` and `mem=` | **source-inspected** [fki_arm64.c L52–L130][fki-resolve]; **upstream-reported** [production.md L31][prod-carve] |
| Host liveness | XNU kernel code runs with **Linux IRQs and preemption off**. Mitigations: periodic yields, a yield every 64 repeated faults, PV ticket locks, spin-relax, keeping device IRQs off XNU CPUs. Remaining risk: RCU stalls and soft lockups if XNU spins in a path without a relax point | **source-inspected** [xnu_main.c L444–L446][xnu-deferred], [0005][p5], [0019][p19], [0022][p22]; **upstream-reported** [smp.md L56–L57][smp-x18], [L71–L78][smp-steps] |
| Fault containment | Resolvable XNU faults go to XNU `vm_fault`. Unresolvable ones end the run with Linux keys and MM restored. Gaps: the `die` probe is best effort (otherwise a host oops), and a bug in `world.S`, `xnu_fault_tramp` or with PAC keys live is a host crash | **source-inspected** [fki_arm64.c L255–L314][fki-faults], [xnu_main.c L467–L536][xnu-fault], [world.S L119–L127][world-abort] |
| Memory corruption reach | XNU writes physical memory through its own page tables. A wrong descriptor in L1[384–495] or an XNU pmap bug can map any PA, Linux's included. FKI checks only that the *carve-out* is disjoint from RAM; it cannot police XNU's later mappings | **source-inspected** [fki_arm64.c L348–L392][fki-carve]; **hypothesis** (no runtime enforcement) |
| Panic handling | An XNU panic is logged with its FP chain and ends the run; insmod returns. Upstream's service restarts it | **source-inspected** [xnu_main.c L1223–L1252][xnu-panic]; **upstream-reported** [README L81–L92][readme-status] |
| Teardown | `fki_arch_exit` waits indefinitely while any host driver still pins carve-out pages, so `rmmod fki` can hang | **source-inspected** [fki_arm64.c L839–L854][fki-exit] |

### 3.2 Disposable test host design

Only the hosts below are acceptable for anything beyond the user-space test. [AGENTS.md](../../AGENTS.md) forbids loading experimental modules on a production workstation, altering boot disks or disabling security controls without explicit operator approval. **Treat the hosted XNU and its Linux as one trust domain, and treat that domain as disposable.**

| Tier | Host | Use | Status |
| --- | --- | --- | --- |
| T0 | This x86-64 NixOS workstation, user space only | upstream `xnu-ko/test/run.sh`; source audit; cross-**compile** only (no load) | **locally reproduced** (T0 test, [§7](#7-local-experiment-and-environment)) |
| T1 | Disposable **arm64 Linux VM on Apple Silicon** (`krunkit`/`tart`, PAC present, 4K Ubuntu kernel) | upstream's primary path; module load and boot | **upstream-reported** working; **blocked/unknown** locally (no Apple Silicon host assigned) |
| T2 | Disposable **bare-metal arm64 with FEAT_PAuth** (upstream-tested: NVIDIA DGX Spark; Linux at EL1 via `kvm-arm.mode=nvhe`) | SMP, bare-metal, GPU bridge | **upstream-reported**; **blocked/unknown** (no hardware) |
| T3 | **QEMU TCG `qemu-system-aarch64 -cpu max`** guest on this x86 host (emulated FEAT_PAuth, 4K, `arm64.nolva`) | slow functional smoke only; never performance | **hypothesis** (upstream does not report testing it); `qemu-system-aarch64` is **not installed** here; **blocked** pending operator approval and R07 packaging |

Required properties for T1–T3 (**hypothesis**, proposed lab standard for R07):
- Ephemeral root disk (snapshot or overlay) recreated per run. No shared home and no host credentials.
- The guest's kernel command line (`mem=`, `nokaslr`, `arm64.nolva`) set only on the guest image.
- Networking: user-mode NAT or an isolated bridge with no inbound exposure. `xnu0` stays NAT-only inside the guest.
- Serial console and `journalctl -k` captured to the host for logs. Watchdog: the guest is killed on hang, never debugged live on the host.
- Inputs: the PureDarwin `kc-free.bin` path first, so no Apple binaries are needed. The macOS path only with operator-supplied media on the lab host, never committed.
- One hosted system per Linux guest ([hosted-service.md L110–L112][hs-iso]).

### 3.3 Stop conditions (explicit)

Stop the run immediately, preserve logs (sanitized) and do not retry without review on any of the following:

1. Any host-kernel `Oops`, `BUG`, `KASAN`, `soft lockup`, `rcu_sched … stall` or `hung_task` in the **Linux** log (not the hosted log).
2. `fki: … refusing to map` or any carve-out overlap message. Fix the layout; never override the check.
3. `fki: no die() probe` ([fki_arm64.c L289–L291][fki-die]): fault containment is degraded.
4. A run that does not leave within 5 s of `stop_run` ("CPU did not leave XNU in 5 s", [xnu_main.c L2500–L2505][xnu-runend]), or `rmmod` that blocks on "the host still holds pages of the carve-out" for more than 60 s.
5. Unexpected writes outside the guest's disk image, or any network listener exposed beyond the lab NAT.
6. **Never** on the T0 workstation: `insmod`, `modprobe`, kernel command-line edits, CMA or `mem=` changes, or loading `fki-ko/test/*` (they load modules and need root: [fki-ko/test/iface/run.sh L1–L12][fki-iface]).

---

## 4. Minimal arm64 boot and smoke-test plan

The test manifest is ordered from safest to riskiest. Each step's pass criterion must hold before the next step starts.

| ID | Where | Step | Pass criterion | Current result |
| --- | --- | --- | --- | --- |
| S0 | T0 | `CC=gcc W=/tmp/… xnu-ko/test/run.sh` (user-space loader, ASan/UBSan) | exit 0, `xnu.ko loader: pass` | **locally reproduced**: 85/85 `ok`, exit 0 ([§7](#7-local-experiment-and-environment)) |
| S0b | T0 | same with `CC=clang` | exit 0 | **failed (environment):** Homebrew clang 23.1.7 cannot find libc headers on NixOS (`'stdio.h' file not found`). This is a toolchain confounder, not an upstream defect. Retest in `nix develop` (R07) |
| S1 | T0 | cross-compile `fki.ko`/`xnu.ko` against pinned aarch64 kernel headers (no load) | modules link; `modinfo` shows `FKI_VERSION 6` | **blocked/unknown:** no aarch64 cross toolchain or headers on this host; needs R07 shell |
| S2 | T1/T3 | boot the guest with the carve-out; `insmod fki.ko carve_base=… carve_mb=…` | refusal checks pass; `/dev/xnu-hostcall`, `/dev/xnu-shm`, `/dev/xnu-chan0..2`, `xnu0` exist; no host warnings | **blocked/unknown** (no T1/T3 host) |
| S3 | T1/T3 | upstream `fki-ko/test/iface/run.sh` (enter, clock, idle, cpus, mem, fault, fp, file, chan, shm, unload/reload) | all groups pass; no stop condition | **blocked/unknown** |
| S4 | T1/T3 | `insmod xnu.ko mode=1 image=<source-built kernel.macho>` | log shows "XNU code ran inside Linux" plus a consistent `strlen`/`crc32` of `_version` ([xnu_main.c L263–L286][xnu-m1]); clean `rmmod` | **blocked/unknown** |
| S5 | T1/T3 | `mode=3 image=xnu/kc-free.bin` with the PureDarwin HFS+ disk, `cpus=1`, `GPU=off` | console shell on `/dev/xnu-chan0`; `uname -a`, `sysctl hw.ncpu hw.pagesize`; `halt` ends the run; `rmmod xnu fki` clean | **blocked/unknown** |
| S6 | T1/T3 | repeat S5 ×20, then `cpus=2,4` | 20/20 clean; zero host stop conditions; record boot-to-shell times | **blocked/unknown** |
| S7 | T1/T3 | negative tests: `echo 1 > …/stop_run`; SIGKILL the insmod task; an induced hosted panic | the run ends; insmod returns; no host oops ([xnu_main.c L757–L769][xnu-hook]) | **blocked/unknown** |
| S8 | T1/T3 | micro-baseline in the hosted shell: getppid, pipe round trip, fork+wait | numbers recorded with environment; compare to upstream's ([production.md L95–L97][prod-perf]); T3 numbers are never used for performance claims | **blocked/unknown** |

The macOS 27 path (`kc-apple.bin`, Apple installer disk) is **out of scope** for this smoke test. It requires operator-supplied Apple material and a Mac ([hosted-service.md L114–L150][hs-macos]).

---

## 5. ABI invariants for R02, R03 and R07

These are **hypotheses** derived from the pinned source and offered for agreement. None is settled; per [AGENTS.md](../../AGENTS.md), shared-interface changes go through an ADR.

**R02 (Anathema translation / x86 runtime)**
1. *Kernel ISA is a separate decision from user ISA.* Hosted XNU today is arm64-kernel/arm64e-user. Any x86 plan must state the kernel ISA (x86_64 XNU) and the user ISA (native x86_64 or AOT-translated arm64), and which commpage, TSD register, timebase and page size the kernel presents to each.
2. *Syscall and trap ABI.* Translated code must reach XNU with a defined mapping of arm64 `svc #0x80` + `x16` (positive BSD, negative Mach trap, `MACH_ARM_TRAP_ABSTIME` fast path) onto x86_64 `syscall` + `rax` class bits, including errno-in-carry-flag conventions. R02 to confirm what Anathema emits.
3. *PAC.* An x86 kernel exposes no signed pointers (thread state, `thread_set_state`, exception frames). Translated arm64e code must not depend on kernel-signed values. R02 to confirm the strip/emulate policy.
4. *Page size.* State whether AOT output requires a 16 KiB VM page. If yes, an x86 kernel needs the `vm16k` PAGE_RATIO 4 design ([0001 L2070–L2095][p1-vm16k]).
5. *Kext payload.* Name which kexts (APFS, Sandbox, AMFI, IOStorageFamily, …) an x86 kernel would run and where lawful x86_64 builds come from. If none exist for the target macOS, x86 is limited to PureDarwin/HFS+.

**R03 (buffer sharing)**
1. Buffer identity crosses the boundary as **physical page lists**: `XNU_HOSTCALL_XLATE`/`PIN` host→XNU, `XNU_HOSTCALL_FOREIGN` XNU→host from the carve-out only ([fki_hostcall.c L1–L55][fki-hc]). These are arch-neutral in shape, but they assume 4 KiB entries and a contiguous carve-out.
2. The host-call channel is one slot at a time, ≤8 MiB plus a header, with a 120 s timeout, and the calling CPU is deaf to IPIs ([fki_hostcall.c L1–L19][fki-hc], [L35–L36][fki-hclim]). Per-window export must not put frame-rate traffic on a single serialized slot without a measured budget.
3. 16K-over-4K alias pages ([0023][p23]) are part of the buffer contract when `vm16k=1`.

**R07 (NixOS packaging)**
1. `xnu.ko` must be **built on the host against the running kernel** and never shipped prebuilt ([hosted-service.md L29][hs-host]). Treat it like an out-of-tree, tainting DKMS-style module.
2. Host prerequisites are checked at load ([fki_arm64.c L788–L837][fki-archinit]) but configured at boot (`mem=`, `nokaslr`, `arm64.nolva`, `kvm-arm.mode=nvhe`). NixOS options must target **disposable lab guests only**, with no autoload.
3. `FKI_VERSION` (6) and `LINUX64_ABI_VERSION` (9) are exact-match gates ([xnu_main.c L2690–L2691][xnu-init], [L2359–L2363][xnu-abicheck]). Packages must pin `fki.ko`, `xnu.ko`, the XNU build and the kit together.
4. Device nodes are root `0600`. A rootless per-user design needs a privileged broker; that is an open design point.

---

## 6. x86-64 feasibility gate and go/no-go

### 6.1 Verdict

**NO-GO** on implementing an x86-64 hosted-XNU port now. **GO** only for the three bounded spikes below. [ROADMAP](../../ROADMAP.md) already says not to start the port before R01/R02 evidence and not to make it a prerequisite for the window bridge. This audit adds the following:

- **source-inspected:** the x86 boundary is a new XNU machine layer (an `0001`-sized effort against `osfmk/i386`/`x86_64`), a new FKI backend, a new world switch, and a versioned shared ABI. It is not a port of `fki_arm64.c`.
- **source-inspected:** the only non-EL1 host contract (`FKI_CAP_EL0`) is unimplemented upstream and still arm64-ISA.
- **blocked/unknown:** a lawful x86_64 payload (kernel collection, kexts such as APFS, userland) matching a macOS release the arm64 path supports. Without it, an x86 hosted kernel can at most run PureDarwin.
- **hypothesis:** the hardest technical gaps are single-CR3 page-table sharing, IDT/LSTAR entry ownership under Linux's `noinstr` entry code, and IPI-based TLB shootdown with IRQ-masked XNU CPUs.

### 6.2 Falsifiable gate criteria

Revisit the decision when **all** of G1–G4 pass. **Any** kill criterion makes x86 hosted XNU a no-go for the macOS 27 goal; the reference VM or remote Mac (R05) then stays the x86 backend.

| Gate | Criterion (pass/fail) | Owner | Kill if |
| --- | --- | --- | --- |
| **G0** arm64 baseline | S5 and S6 pass on a disposable arm64 host (PureDarwin, 20/20 clean runs, no host stop conditions) | R01 + R07 | not reproducible after documented attempts → hosted model unproven; do not port |
| **G1** XNU x86_64 source | At a pinned `apple-oss-distributions/xnu` tag (≥ `xnu-12377.121.6`), an x86_64 kernel **builds from public source** in a Linux or Nix toolchain with no Apple binaries; record the commands and hashes | R01 (spike A) | the x86_64 machine layer is missing or unbuildable → kill |
| **G2** payload | A lawful x86_64 userland and kext set boots on an x86_64 XNU (e.g. PureDarwin x86_64 or historical x86 Darwin), **or** R02 shows AOT-translated arm64 binaries run against an x86_64 XNU syscall/commpage ABI in a reference environment | R02 | no lawful x86 kext/userland **and** no translated path → kill for macOS apps |
| **G3** world-switch prototype | In a **disposable x86 VM**: a module enters a foreign CPL0 context (own CR3 with Linux's kernel PML4 entries, GS/FS swap, PCID policy), takes a forwarded #PF from foreign text, makes an upcall that sleeps in Linux and returns. 10⁶ round trips with no oops, lockup or RCU stall; report the cost per switch | R01 (spike B, after review) | requires disabling Linux protections (SMAP/SMEP, KPTI policy on non-AMD), patching Linux entry code, or is unstable → kill or redesign |
| **G4** ABI agreement | ADT/ADR accepted by R02/R03/R07 owners for an arch-tagged FKI v7 (`fki_regs` per arch, slot function, FPU-blob size, PAC-optional) and `LINUX64_ABI` v10 | coordinator | owners cannot agree on resource ownership or failure contracts → pause |

**Spike C (paper only, low cost):** pin Linux x86-64 and XNU x86_64 VA layouts and confirm or refute the PML4[511] coexistence hypothesis ([§2.1](#21-gap-table)). This does not need hardware.

---

## 7. Local experiment and environment

**Environment (sanitized):**
- Host: AMD Ryzen 9 7950X3D (32 threads), 124 GiB RAM, NixOS, Linux 7.3.9 x86_64.
- Compilers: gcc 15.3.0; Homebrew clang 23.1.7.
- Relevant `/proc/cpuinfo` flags as the running kernel reports them (**locally reproduced**):
  - present: `smap`, `smep`, `user_shstk`, `avx512f`, `xsave`;
  - absent: `pcid`, `invlpgb`, `fred`, `la57`, `ibt`, `shstk`.

  Kernel-reported flags can differ from raw CPUID.
- `qemu-system-aarch64` and an aarch64 cross gcc are not installed.

**Command (no kernel interaction; upstream tree left unmodified, build output outside it):**

```sh
U=…/_upstream/xnulinux   # checkout at e1aacf6ce3018139ac3457b0e540056818fd3af1
W=/tmp/darwinbox-r01/gcc   CC=gcc   bash "$U/xnu-ko/test/run.sh"
W=/tmp/darwinbox-r01/clang CC=clang bash "$U/xnu-ko/test/run.sh"
git -C "$U" status --porcelain --ignored   # empty afterwards
```

**What the test does:** **source-inspected** in [run.sh L1–L13][test-run] and [test.c L1–L19][test-head]:
- It compiles `xnu_main.c`, `macho.c` and `adt.c` for user space with fake `fki_*` functions and compiled-out AArch64 asm.
- It runs each case as one simulated `insmod` in a forked process, on images the test generates itself (no Apple binaries).
- It reads the boot data back with an XNU-side reader.

I inspected it before running: it uses only stdio, calloc and `fork`. It does not use the network, write files outside `$W` or load modules.

**Expected:** exit 0 and `xnu.ko loader: pass`.

**Actual:**
- gcc: exit 0, 85 lines `ok N - …`, 0 `not ok`, final `xnu.ko loader: pass` (**locally reproduced**).
- clang: build failed, `reader.c:13:10: fatal error: 'stdio.h' file not found`. A toolchain/sysroot confounder; not retried in `nix develop`.

**Artifact hashes (sha256):**

| Artifact | sha256 |
| --- | --- |
| `kotest` binary (gcc) | `df46f9eaeffcc18bdb9fa8dca2d4db0136cccbc804a172c8fbce6e21471034b3` |
| test output log | `b7e0d7b733d8e7d99390fb92b815e3aaf2222faa2713c37e4b2758ffbec75473` |
| `xnu-ko/test/test.c` | `c213ac55f5dadfc7cd84938d4ee90c0d717e6f8f7d8e579b5738d76eb51b4a9c` |
| `xnu-ko/test/reader.c` | `50b87cf99be2ea2905de114d636c0a26075b62546117b9dac46fd006660f6584` |
| `xnu-ko/xnu_main.c` | `c2fc837049f018ca1a7c5d821b51e50107c99aeffb5bedc157941cb9adbf49ed` |
| `fki-ko/fki.h` | `af357c8b4dc53f93312911d5252cb8879ef304d159c6cddc4f9c6689eecde422` |
| `xnu-patches/include/linux64_abi.h` | `952bf18a35690fe793e9df1c24ab14a67c78a89f3d20ba78d79bcdb6d538c710` |

The binary and log are not committed; they are reproducible from the command.

**Limitations:**
- The test validates loader bookkeeping (fixups, segment placement, boot args, ADT, CPU-slot rules, EL0 image patching, L1 slot ownership) against **fake** hosts. It does **not** execute XNU, the world switch, page tables, PAC or any FKI backend.
- Passing on x86-64 shows that this loader logic is architecture-neutral C. It is not evidence that hosted XNU runs on x86-64.

## 8. Limitations of this audit and alternative explanations

- I read the XNU **patches**, not the patched XNU tree. Claims about stock XNU behaviour (dispatch by `x16`, x86_64 `%gs` use and VA layout, x86 pmap shootdowns) are **hypotheses** until checked at a pinned `apple-oss-distributions/xnu` tag.
- `docs/m2.md` is a plan document. In places it diverges from the code: it says Linux keeps the vectors, and it plans one kthread per XNU thread. Where they conflict, this note follows the code.
- The local checkout is a shallow, single-commit clone, so I could not follow upstream history in git; upstream PRs and issues were not re-read for this note. Statements about what upstream *tested* come from its docs at the pinned SHA.
- Patches 0006, 0008, 0009, 0011, 0013–0018 and 0024–0027 were triaged by header and file list only.
- I made no performance measurement. All numbers quoted are **upstream-reported**.

<!-- immutable source links (xnulinux @ e1aacf6ce3018139ac3457b0e540056818fd3af1) -->
[rev]: https://github.com/AFK-surf/xnulinux/tree/e1aacf6ce3018139ac3457b0e540056818fd3af1
[readme-build]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/README.md#L119-L124
[readme-how]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/README.md#L47-L79
[readme-status]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/README.md#L81-L100
[readme-req]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/README.md#L107-L117
[readme-layout]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/README.md#L162-L185
[up-agents]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/AGENTS.md#L7-L23
[up-agents-host]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/AGENTS.md#L24-L29
[fki-h]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L1-L296
[fkih-caps]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L23-L27
[fkih-pac]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L42-L46
[fkih-utcb]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L48-L64
[fkih-window]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L90-L103
[fkih-el0]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L104-L144
[fkih-file]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L205-L225
[fkih-chan]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L226-L262
[fkih-shm]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki.h#L263-L281
[fki-resolve]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L52-L130
[fki-keys]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L139-L202
[fki-enter]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L175-L194
[fki-faults]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L216-L314
[fki-die]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L289-L291
[fki-peek]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L316-L322
[fki-carve]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L326-L544
[fki-contig]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L457-L641
[fki-window]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L546-L641
[fki-altstack]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L643-L680
[fki-el0stub]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L699-L773
[fki-archinit]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L788-L837
[fki-exit]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L839-L854
[fki-idle]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_common.c#L180-L263
[fki-kick]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_common.c#L265-L312
[fki-net]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_common.c#L324-L430
[fki-init]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_common.c#L555-L617
[fki-hc]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L1-L55
[fki-hclim]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L35-L72
[fki-hcdev]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L539-L543
[fki-shmdev]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_shm.c#L168-L172
[fki-chandev]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_chan.c#L478-L490
[fki-iface]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/test/iface/run.sh#L1-L12
[xnu-head]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L1-L17
[xnu-fips]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L95-L111
[xnu-stop]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L95-L97
[xnu-l1]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L131-L132
[xnu-m1]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L263-L286
[xnu-va]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L374-L385
[xnu-deferred]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L386-L465
[xnu-fault]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L467-L536
[xnu-cpufn]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L538-L580
[xnu-acct]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L582-L597
[xnu-hook]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L745-L802
[xnu-upac]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L804-L849
[xnu-utcb]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L851-L1005
[xnu-as]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L1006-L1033
[xnu-dev]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L1034-L1155
[xnu-kt]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L1156-L1185
[xnu-idle]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L1186-L1202
[xnu-panic]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L1203-L1252
[xnu-cpustart]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L1253-L1280
[xnu-kmap]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L1283-L1335
[xnu-buildboot]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L1349-L1420
[xnu-enter]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2321-L2496
[xnu-abicheck]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2355-L2368
[xnu-tcr]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2459-L2475
[xnu-runend]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2497-L2519
[xnu-m2b]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2521-L2636
[xnu-m2b-el1]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2536-L2588
[xnu-m2b-el0]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2590-L2636
[xnu-cleanup]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2638-L2682
[xnu-init]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2684-L2773
[xnu-modlic]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/xnu_main.c#L2780-L2783
[world-head]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/world.S#L1-L15
[world-mm]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/world.S#L17-L49
[world-call]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/world.S#L51-L117
[world-abort]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/world.S#L119-L127
[world-upcall]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/world.S#L129-L190
[world-tramp]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/world.S#L192-L293
[world-el0]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/world.S#L295-L421
[test-run]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/test/run.sh#L1-L13
[test-head]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-ko/test/test.c#L1-L19
[abi-conv]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L10-L22
[abi-ver]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L26
[abi-calls]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L28-L74
[abi-aper]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L81-L92
[abi-utcb]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L119-L144
[abi-pac]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L146-L161
[abi-events]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L234-L242
[abi-slot]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L257-L271
[abi-maxcpu]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L273-L278
[abi-ctr]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/include/linux64_abi.h#L289-L305
[p1]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch
[p1-vm16k]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L2070-L2095
[p1-commpage]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L2124-L2140
[p1-tpidr]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L2230-L2250
[p1-ipi]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L2400-L2460
[p1-kt]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L4195-L4225
[p1-cpu]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L4690-L4745
[p1-el0run]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L4834-L4905
[p1-vec]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L4945-L4960
[p1-el0exc]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L5000-L5050
[p1-tbr]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L6139-L6175
[p1-sleh]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L6286-L6334
[p1-x86]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L6876-L6906
[p1-vmparam]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0001-linux64-machine-layer.patch#L7321-L7345
[p4]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0004-linux64-macos27-userland.patch#L1-L20
[p5]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0005-linux64-pv-ticket-locks.patch#L1-L8
[p6]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0006-linux64-host-ram-cache-attributes.patch
[p7]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0007-linux64-leave-the-generic-timers-alone.patch
[p12]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0012-linux64-denylists-without-corecrypto.patch
[p19]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0019-linux64-cheaper-system-calls-and-wakeups.patch#L1-L20
[p20]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0020-linux64-time-trap-answered-at-the-vector.patch#L1-L30
[p21]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0021-linux64-pointer-authentication-by-any-algorithm.patch#L1-L10
[p22]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0022-linux64-debugger-spin-relax.patch
[p23]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/xnu-patches/0023-linux64-alias-pages-for-host-frames.patch#L1-L10
[keep]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/scripts/apple-kc/keep.txt#L1-L56
[k-cpu]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuCPU/XnuCPU.cpp#L1-L9
[k-chan]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuChan/XnuChan.cpp#L1-L14
[k-disk]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisk/XnuDisk.cpp#L1-L10
[k-disp]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L1-L5
[k-drm]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L1-L14
[k-ean]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuEAN/XnuEAN.cpp#L1-L14
[k-eth]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuEthernet/XnuEthernet.cpp#L1-L8
[k-input]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuInput/XnuInput.cpp#L1-L9
[k-shm]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuShm/XnuShm.cpp#L1-L7
[k-usb]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuUsb/XnuUsb.cpp#L1-L4
[d-display]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/display.md#L1-L20
[d-sound]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/sound.md#L1-L12
[m2-vbar]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/m2.md#L15-L23
[m2-vm]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/m2.md#L64-L76
[m2-threads]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/m2.md#L56-L62
[smp-table]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/smp.md#L8-L18
[smp-ipi]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/smp.md#L33-L44
[smp-x18]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/smp.md#L46-L57
[smp-steps]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/smp.md#L59-L83
[prod-boot]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/production.md#L23-L31
[prod-carve]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/production.md#L31
[prod-gpu]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/production.md#L42-L75
[prod-perf]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/production.md#L77-L101
[prod-vm16k]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/production.md#L103-L106
[hs-ship]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/hosted-service.md#L9-L67
[hs-host]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/hosted-service.md#L24-L39
[hs-iso]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/hosted-service.md#L110-L112
[hs-macos]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/hosted-service.md#L114-L150
[hs-gaps]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/hosted-service.md#L152-L164
[anathema-lift]: https://github.com/summythq/anathema/blob/4cd23669865439abbe6864dbc5779a468e2086c4/tools/m27/aot/src/lift.rs#L190-L215
