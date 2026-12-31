# R03: IOSurface-to-Linux buffer sharing and DMA-BUF export

- Issue: [#3](https://github.com/deepwatrcreatur/darwinbox/issues/3) · Bead `dbox-qif` · Brief: [tasks/03.md](tasks/03.md) · Branch: `research/03-buffers`
- Date: 2026-12-31. Author: R03 research worker (Claude Code agent).
- Upstream: [AFK-surf/xnulinux @ e1aacf6][rev]. Two dependencies were read at the commits xnulinux itself pins: virglrenderer [`7b0f9d6`][pin-vg] and metal2vulkan [`d9236a8`][pin-mv]. All source links are immutable.
- Experiment: [experiments/03-buffers](../../experiments/03-buffers/README.md), run on this x86-64 workstation.

Labels are those of [AGENTS.md](../../AGENTS.md): **source-inspected** (code read, not run), **upstream-reported**, **locally reproduced** (run on this host, on synthetic buffers, never on hosted macOS), **hypothesis**, **blocked/unknown**. A label at the start of a paragraph, list item or table covers all of it unless another label appears.

## Summary

1. **No DMA-BUF is exported anywhere in xnulinux at this revision (source-inspected).** What crosses the kernel boundary is a list of physical page ranges. On Linux it becomes an anonymous `mmap`-able descriptor named `xnu-foreign`, which is not a DMA-BUF ([hc_foreign][hc-foreign], [fops][hc-fmmap]). The guest library refuses PRIME ioctls ([xnudrm.c][l-prime]).
2. **IOSurface pages can be shared with the GPU by host-pointer import (source-inspected).** An IOSurface's own pages are imported with `VK_EXT_external_memory_host` ([plugin][p-back], [virglrenderer patch][r-import]). Upstream reports this working on NVIDIA only ([PR #159][pr159]).
3. **That import should fail on AMD Mesa.** RADV refused every file-backed mapping we tried, including driver-inserted pages of an anon-inode file, with `EPERM` from the kernel (**locally reproduced**). `xnu-foreign` is such a mapping (**source-inspected**), so falling back to copies there is a **hypothesis** with a strong cause.
4. **"In place" in the plugin is not proof of zero copy (source-inspected).** The plugin's flag tests only that the *buffer* was imported. metal2vulkan may still put a *shadow image* behind the texture and copy on the GPU ([placement][mv-place]).
5. **The existing presenter shows the whole display and copies each frame on the GPU (source-inspected)** ([xnu-vt][tv-copy]). There is no per-window path on the host.
6. **The Linux half of a DMA-BUF design works on this host (locally reproduced):** export, import, stride, modifier, partial update, explicit fences, lifetime, and two independent Wayland toplevels, on both RADV and NVIDIA.

**Verdict: per-window zero copy is not implemented and not proven.** See [§6](#6-copy-versus-zero-copy-verdict).

## 1. Pinned source map

All rows are **source-inspected**.

| Stage | Where | What it does |
| --- | --- | --- |
| Surface to texture | [newTextureIOSurface][p-new], [over surface][p-over] | Tries a texture over the surface's own pages first; otherwise makes a separate texture and syncs it by copying |
| Backing cache | [xcmSurfaceBacking][p-back], [sweep][p-cache] | One no-copy buffer per surface ID and process, kept 1 s after last use |
| Protected surfaces | [doSurfaceMap][kx-surf], [XnuSurfaceMap][c-surf] | The kernel maps a surface that has no process address, looked up by surface ID |
| Import check | [xm2v_buffer_imported][m-imported] | True only if the buffer's backing is `ImportedByPointer` |
| Venus, guest side | [import_host_pointer][q-alloc], [bo creation][q-bo] | Makes a guest blob, then `vkAllocateMemory` with the resource ID and waits for the reply |
| Guest library | [xnudrm_guest_blob][l-guest] | User-client method 4: address and size only |
| Kext | [doGuestBlob][kx-blob], [blobRanges][kx-ranges] | Wires the pages (`prepare`), builds physical ranges, sends `XNUDRM_GUEST_BLOB` |
| Wire format | [xnudrm_proto.h][proto] | Ranges in; GEM handle and resource ID out. **No surface ID, format, stride or plane** |
| Host call | [fki_hostcall.c][hc-one] | One call at a time; [8 MiB + 4 KiB, 120 s limit][hc-max] |
| Pages to descriptor | [hc_foreign][hc-foreign], [mmap][hc-fmmap], [fki_foreign_page][fa-page] | Takes a reference on each carve-out page; `mmap` inserts them with `VM_MIXEDMAP` |
| Daemon | [GUEST_BLOB][g-guest] | Gives the descriptor to virglrenderer as an `SHM` blob |
| Renderer | [import from shm][vg-shm], [patch 0002][r-import] | Maps the descriptor, **closes it**, and imports the pointer with `VK_EXT_external_memory_host` |
| Opposite direction | [do_map][g-map], [hc_pin][hc-pin], [hc_xlate][hc-xlate], [doMap][kx-map] | Linux allocates, xnudrmd pins and translates, the kext maps the pages into the task |
| Display | [publish][x-pub], [FramebufferControl][x-ctl] | Names the page ranges of one full-screen surface |
| Host presenter | [foreign][t-foreign], [vkp_source][tv-src], [vkp_frame_copy][tv-copy] | Imports those pages, copies them into a swapchain image |

**Two allocation directions (source-inspected).** They have different owners and must not be mixed up:

- **Guest-owned (IOSurface, `GUEST_BLOB`).** XNU allocates in the carve-out; Linux borrows. A second mapping through `MAP` is refused ([doMap][kx-map]).
- **Host-owned (`HOST3D` blob, `MAP`).** The Linux driver allocates; XNU borrows. With 16 KiB VM pages this uses alias pages over 4 KiB frames, which is the direction [R01's ABI invariant 3][r01] concerns. Guest blobs send 4 KiB-aligned ranges and need no alias pages.

**Backends differ (source-inspected).** `GUEST_BLOB` exists only in the virglrenderer backend. On a native virtio-gpu render node, `xnudrmd` answers `-ENOSYS` ([serve][d-default]), so surfaces there take the copy path. The backend is chosen by DRM driver name ([main][d-main]).

### 1.1 Sequence: a window surface drawn and composited

**Source-inspected** for each arrow. That WindowServer samples other applications' surfaces through this same plugin path is **upstream-reported** (it composites on the bridge) and not traced here.

```mermaid
sequenceDiagram
    participant App as App or WindowServer (Metal plugin)
    participant Venus as Venus + libxnudrm
    participant Kext as XnuDrm.kext
    participant FKI as fki (one call slot)
    participant D as xnudrmd
    participant R as virglrenderer worker
    participant GPU as Host Vulkan driver

    App->>Venus: no-copy buffer over IOSurface pages
    Venus->>Kext: guestBlob(address, size)
    Kext->>Kext: prepare() wires pages, builds 4 KiB ranges
    Kext->>FKI: XNUDRM_GUEST_BLOB(ranges)
    FKI->>D: read(/dev/xnu-hostcall)
    D->>FKI: XNU_HOSTCALL_FOREIGN(ranges)
    FKI-->>D: xnu-foreign fd (not a DMA-BUF)
    D->>R: import_blob(fd, type SHM)
    R->>R: mmap the fd, then close it
    D-->>Venus: GEM handle, resource id
    Venus->>R: vkAllocateMemory(resource id)
    R->>GPU: import by host pointer
    alt driver accepts the mapping (reported on NVIDIA)
        GPU-->>Venus: VK_SUCCESS
        Venus-->>App: buffer over the surface's pages
        Note over App,GPU: the texture may still be a GPU-side shadow
    else driver refuses (seen locally on RADV for like mappings)
        GPU-->>Venus: VK_ERROR_INVALID_EXTERNAL_HANDLE
        Venus-->>App: not imported, separate texture, CPU sync copies
    end
    App->>Venus: submit
    App->>Venus: poll fence (each poll is a host call)
```

### 1.2 Lifetime of a guest blob's pages

**Source-inspected:** [wiring][kx-wiring], [held check][kx-held], [close][kx-close], [fki_foreign_held][fa-page], [free order in Venus][q-alloc].

```mermaid
stateDiagram-v2
    [*] --> Wired: prepare(), ranges recorded
    Wired --> Named: GUEST_BLOB, page refs taken by fki
    Named --> Imported: vkAllocateMemory by pointer
    Imported --> Freed: vkFreeMemory, Venus waits for the renderer
    Freed --> Closing: GEM_CLOSE or client close
    Named --> Closing: import refused
    Closing --> Closing: GUEST_BLOB_HELD every 100 ms, page count above 1
    Closing --> Wired: same pages wrapped again
    Closing --> Unwired: host holds none, complete()
    Unwired --> [*]
```

Points that matter for any export design (**source-inspected** unless marked):

- **Release waits for Linux.** Pages stay wired until no Linux page reference remains. A DMA-BUF exporter holding page references would fit this check. (**Hypothesis:** the mechanism fits; no such exporter exists.)
- **A missing answer counts as "held"** ([hostHolds][kx-held]), so a dead `xnudrmd` leaks wired memory rather than freeing pages in use.
- **The display path has no such check.** `releasePublished` unwires a surface when one of its 4 slots is reused ([code][x-rel]), while `xnu-vt` may keep up to 7 imported surfaces ([view][t-view]). **Hypothesis:** the host can then hold an import of pages XNU has reused. `xnu-vt` draws only the currently named frame, so this may never be visible, but a per-window exporter must not copy this pattern.

### 1.3 Synchronization

| Boundary | Mechanism | Limit |
| --- | --- | --- |
| Guest waits on GPU | Fence ID behind a private pipe; [polled][l-poll] with 100 µs to 2 ms back-off | **Source-inspected.** Not a sync_file. Venus is told there is [no external sync][v5] |
| Daemon waits on GPU | [vg fence_wait][g-fence] polls every 100 µs, up to 50 ms per call | **Source-inspected.** Occupies the only call slot |
| Metal to display | `XnuDisplayPending` surface property ([set][p-disp], [awaited][x-await]) | **Source-inspected.** Polled every 250 µs; after 100 ms the frame is shown even if still pending |
| XNU to host presenter | Sequence counter plus submit/serial counts ([present_main][t-present]) | **Source-inspected.** Checked by the CPU before and after the copy; after 40 tries the frame is shown as it is |
| Other cross-process readers | Writer waits until its command buffer completes ([waitUntilScheduled][p-wait]) | **Source-inspected.** Correct but serializing |

No GPU fence reaches a Linux consumer today. A Wayland path needs one (`wp_linux_drm_syncobj` or fences attached to the DMA-BUF).

## 2. Same-buffer identity

Three things are easily confused:

| | (a) Foreign-page mapping, host-pointer import | (b) Linux DMA-BUF | (c) Display scanout (`XnuDisplay`) |
| --- | --- | --- | --- |
| Handle | Physical ranges, then an `xnu-foreign` fd | DMA-BUF fd | Ranges in a shared control page |
| Identity | Page list; surface ID is lost at the kext | The `dma_buf` object | `frameID`, a counter of published surfaces |
| Format, stride, modifier, planes | Not carried ([proto][proto]) | Negotiated alongside the fd | BGRA8 only, width, height and row bytes; linear |
| Device identity | None (system memory) | Exporting device; importer may differ | None |
| Fences | None | Fences on the object, sync_file import/export | CPU sequence counter |
| Accepted by Wayland `linux-dmabuf` | No: not a DMA-BUF | Yes, if format and modifier match | No |
| Content | Any surface a process wraps, **including per-window ones** | Whatever is exported | **The composited desktop**, largest surface of a swap ([layer choice][x-layer]) |
| Present in xnulinux | Yes. **Source-inspected** | **No. Source-inspected** | Yes. **Source-inspected** |

Rows are **source-inspected** for (a) and (c). For (b), format, modifier, fences and Wayland acceptance are **locally reproduced** with synthetic images ([§4](#4-synthetic-test)).

**Can (a) be turned into (b)?**

- **Not by a Vulkan driver.** RADV, NVIDIA and llvmpipe all say host-pointer memory cannot be re-exported as DMA-BUF (**locally reproduced**). Venus also removes the exportable bit for this handle type ([patch 0011][q-noexport], **source-inspected**).
- **Not by virglrenderer.** On Linux it keeps only the mapping of an SHM import and drops the fd ([code][vg-shm]); such memory hits "mem is not exportable" ([code][vg-memexp]). **Source-inspected.**
- **Not by `/dev/udmabuf`.** That driver accepts memfd or hugetlb pages only ([udmabuf.c][lx-udma]); carve-out pages are neither. **Source-inspected.**
- **By a new exporter in `fki`.** It already holds the page references. This is a kernel change and needs an ADR and review. **Hypothesis.**

**metal2vulkan already models the DMA-BUF variant.** Its [`HostBacking`][mv-back] has `ImportedAsDmaBuf`, for pages whose pointer the driver refuses, fed by a caller-supplied source. xnulinux's plugin supplies no source, [counts only `ImportedByPointer`][m-imported] as in place, and its guest library [refuses PRIME][l-prime]. **Source-inspected.** For hosted macOS a DMA-BUF import would therefore fit more easily in the host renderer than in the guest (**hypothesis**).

**Route for host-owned memory.** virglrenderer prefers DMA-BUF when exporting mappable `HOST3D` memory ([export type][vg-force], [blob][vg-memexp]) and offers `virgl_renderer_resource_export_blob` ([API][vg-export]). `xnudrmd` never calls it. **Source-inspected.** If IOSurfaces were backed by such blobs, a DMA-BUF would come without a new kernel exporter. Upstream lists "IOSurfaces backed by bridge blobs" as [open work][doc-open] (**upstream-reported**).

**Identity must be assigned by the bridge.** Two exports of one NVIDIA allocation had different DMA-BUF inodes; on RADV and llvmpipe they were equal (**locally reproduced**). An inode comparison therefore cannot disprove sharing. Export once per buffer, cache the fd, and use our own buffer ID and generation (**hypothesis**, design proposal).

## 3. Capability and fallback matrix

"Local" columns are **locally reproduced** on synthetic buffers: Radeon iGPU (RADV, Mesa 26.1.8) and Tesla P40 (NVIDIA 580.178.04).

| Capability | AMD, RADV | NVIDIA proprietary | llvmpipe (control) | Intel |
| --- | --- | --- | --- | --- |
| Host pointer, anonymous pages | Works | Works | Works | **Blocked/unknown** (no hardware) |
| Host pointer, memfd mapping | **Refused**, `EPERM` | Works | Works | **Blocked/unknown** |
| Host pointer, driver pages in an anon-inode file (nearest to `xnu-foreign`) | **Refused**, `EPERM` | Works | Works | **Blocked/unknown** |
| Real `xnu-foreign` import | **Hypothesis:** refused | **Upstream-reported:** works ([PR #159][pr159], GPU model not stated) | **Blocked/unknown** | **Blocked/unknown** |
| Re-export host-pointer memory as DMA-BUF | No | No | No | **Blocked/unknown** |
| udmabuf import | Works | Works | Works | **Blocked/unknown** |
| DMA-BUF export and import, same GPU | Linear and tiled | Linear and tiled | Linear | **Blocked/unknown** |
| Linear DMA-BUF image as colour attachment | Yes | **No** | Yes | **Blocked/unknown** |
| Linear host-pointer image as colour attachment | Reported by driver | Reported by driver | Reported by driver | **Blocked/unknown** |
| SYNC_FD and DMA-BUF fence exchange | Works | Works | Works | **Blocked/unknown** |
| Tiled buffer accepted by a compositor on the other GPU | Refused by weston on NVIDIA | Refused by KWin on AMD | not applicable | **Blocked/unknown** |

**Why RADV refuses.** libdrm always sets `AMDGPU_GEM_USERPTR_ANONONLY` ([amdgpu_bo.c][dr-anon]); the kernel then rejects any VMA with a backing file ([amdgpu_ttm.c][lx-anon]); RADV reports `VK_ERROR_INVALID_EXTERNAL_HANDLE` ([radv][me-radv]) (**source-inspected**). The [syscall trace](../../experiments/03-buffers/results/2026-12-31-userptr-strace.txt) shows success for anonymous pages and `EPERM` for both file mappings (**locally reproduced**).

**Expected behaviour by host GPU:**

- **NVIDIA.** The surface-page path is available. The compositor should run on the same GPU, or receive linear buffers. An exportable linear image cannot be a render target, so the last step into a linear buffer is a copy. **Hypothesis**, from the local results above.
- **AMD.** The plugin falls to its copy path: [`replaceRegion` in, `getBytes` out][p-sync]. `xnu-vt --output gpu` checks the same import and exits on failure ([vkp_source][tv-src]); `--output kms` remains. **Hypothesis**, from source and the local refusal.
- **Intel.** Do not extrapolate from AMD. **Blocked/unknown.**
- **Hybrid NVIDIA to AMD.** The import succeeded, then the first GPU use failed with device loss. Success of `vkAllocateMemory` is not a capability test; do a real transfer. **Locally reproduced.**
- **Hybrid AMD to NVIDIA.** It worked, but the buffer moved from VRAM to GTT: 8,100 KiB, exactly one 1920×1080 BGRA frame. Same DMA-BUF, still a hidden migration. **Locally reproduced.**

## 4. Synthetic test

Source, commands and logs are in [experiments/03-buffers](../../experiments/03-buffers/README.md). It uses no root, loads no modules and needs no Apple input.

| Requirement in the brief | Phase | Result (**locally reproduced**) |
| --- | --- | --- |
| Import/export capability | A | See the matrix above |
| Aliasing of process pages | B, C | CPU writes seen by GPU and the reverse, 0 of 262,144 words wrong, wherever import worked |
| Format, modifier, stride, plane | D | A per-pixel pattern survives export and import; 0 of 2,073,600 pixels wrong. Single-plane BGRA8 only |
| Damage | D | A 250×123 rectangle written by the importer appears at the exporter; nothing else changed |
| Explicit synchronization | E | Fence caught pending on both GPUs, attached to the DMA-BUF, taken out by the consumer, waited on its queue; the final contents were read |
| Cleanup | F | Importer still reads after the exporter freed image, memory and fd. 43 descriptors open after 1 cycle and after 11 |
| Compositor import | G | KWin 6.6.6 made `wl_buffer`s from RADV linear and tiled, NVIDIA linear, llvmpipe and udmabuf images |
| Per-window lifecycle | G `--commit` | Two toplevels in a private headless weston: 24 commits, 24 frame callbacks, 11 releases, no protocol error |

Final full run: 54 PASS, 5 UNSUP (a driver or compositor declined), 0 FAIL.

**What the test does not show:**

- It ran on x86-64 with 4 KiB pages. The carve-out's `ZONE_DEVICE` pages, arm64 cache behaviour and 16 KiB guest pages are **blocked/unknown** here.
- The importer's own readback is a copy into a check buffer, not part of the transport.
- Aliasing proves both sides reach the same contents without an application copy. It does not measure bus traffic. Only the amdgpu placement counters were read.
- Phase E has no negative control. It shows the fence path works, not that omitting it would fail.
- Phase G checks protocol acceptance, not the pixels the compositor drew. No window was shown on the user's desktop.

**Occlusion finding (locally reproduced).** When the second window fully covered the first, the covered surface got no frame callback. A producer that waits for one stalls.

### 4.1 Next test on a hosted system

**Blocked/unknown** here: it needs an arm64 lab host running xnulinux, with operator approval. Steps, in order:

1. Run upstream's [`hostptr.c`][hostptr] and `guest_blob.c` on an AMD and an NVIDIA host. This settles the RADV hypothesis.
2. Read metal2vulkan's [`work_counts()`][mv-count] around a run: shadowed textures and shadow texels copied in and back. xnulinux's bridge does not expose these today (**source-inspected**).
3. Write a known pattern to an IOSurface, tag it, and find the same pattern through a separate `XNU_HOSTCALL_FOREIGN` mapping, then change it and re-read.

Do not use [`test_iosurface_bench.mm`][bench] as proof. It times clear and store, and its comments assume the copy path; it reports no placement or copy count (**source-inspected**).

## 5. Where copies happen today

**Source-inspected** unless marked. "Copy" means pixels written to a second allocation.

| Step | Import works and texture is in place | Import works, texture is a shadow | Import refused |
| --- | --- | --- | --- |
| App draws into its surface | 0 | GPU copy back, and in if contents are loaded | GPU to CPU to surface ([getBytes][p-sync]) |
| WindowServer samples the surface | 0 | GPU copy in | CPU upload when the surface seed changed |
| WindowServer draws the desktop | 0 | GPU copy back | CPU copy back |
| Desktop to host | `publish`: 0. Otherwise a CPU copy by [XnuDisplay][x-loop] | same | same |
| Host presents | 1 GPU copy, 2 if scaled ([xnu-vt][tv-copy]) | same | `--output kms`: CPU copies |

- WindowServer's own composition pass is rendering, not a transport copy. A seamless window design would skip it; that is R04's question.
- The shadow column exists because the plugin sets `_iosurfaceInPlace` from the buffer import ([code][p-over]), while metal2vulkan decides placement per texture and may answer `Pending` or `Shadow` ([enum][mv-place], [reasons][mv-why]). How often this occurs on a hosted desktop is **blocked/unknown**.
- Upstream's 2–5 ms copy figure for 1080p–1440p ([production.md][doc-open]) is **upstream-reported** and describes the path without host-pointer import.

## 6. Copy versus zero-copy verdict

| Claim | Verdict |
| --- | --- |
| xnulinux exports per-window DMA-BUFs | **False at this revision. Source-inspected** |
| The host GPU can use an IOSurface's own pages | Designed so (**source-inspected**), **upstream-reported** on NVIDIA, not reproduced by us |
| The same holds on AMD Mesa | **Hypothesis:** no, because of the anonymous-only check |
| A frame reaches the Linux screen with no copy | **False** for the existing presenter, which copies at least once on the GPU. **Source-inspected** |
| Synthetic DMA-BUFs reach a Wayland compositor as separate windows with fences | **Locally reproduced** |
| Per-window zero copy from hosted macOS | **Blocked/unknown.** Not implemented; do not claim it |

### Candidate routes

All are **hypotheses** for an ADR. None is a decision.

| Route | Copies per frame | Needs | Main risk |
| --- | --- | --- | --- |
| **A. One GPU copy.** Import the window surface by pointer, copy into an exportable image with the compositor's modifier | 1 GPU | User space only; surface metadata from the guest | AMD refuses the import |
| **B. Export guest pages.** `fki` gains a DMA-BUF exporter over carve-out pages | 0 possible, linear only | Kernel change, review, `HELD`-compatible lifetime | Linear system memory may be slow or refused by the compositor |
| **C. Host-owned surfaces.** Back IOSurfaces with `HOST3D` blobs and export those | 0 possible, tiled possible | IOSurface allocation changes in XNU; guest needs linear access for CPU users | Largest change; unknown IOSurface constraints |

**Recommendation:** prototype A on NVIDIA as the measured baseline. It needs no kernel change and yields a compositor-native buffer. For AMD, start with one CPU upload, and consider B only if measurements justify a kernel change. B would also remove the AMD restriction, because RADV imports DMA-BUFs of system pages (shown with udmabuf, **locally reproduced**).

**Minimum metadata a per-window message needs**, none of which is in `XNUDRM_GUEST_BLOB` today: window ID, surface ID with a generation, width, height, format, per-plane offset and stride, modifier, colour space, alpha mode, damage, acquire fence, release path. (**Hypothesis**, design proposal.)

## 7. Coordination

### For R04 (WindowServer)

- **Display is not window.** `XnuDisplay` sees only the composited desktop plus cursor and one video underlay. Window surfaces must be found earlier, in WindowServer or CoreAnimation. **Source-inspected.**
- **`xnudrmd` cannot identify windows.** It sees client, size and page ranges. The surface ID is available in the plugin and to the kernel's surface lookup, so tagging must happen there. **Source-inspected.**
- **Question for R04:** which process owns a window's final surface, can one window be several surfaces, and who signals that a surface is finished? **Blocked/unknown.**
- **Do not pace on frame callbacks alone**; covered windows get none. **Locally reproduced.**

### For R08 (4K benchmarks)

- **Cost of one full copy (arithmetic, not measured).** 3840×2160 BGRA is 33.2 MB: 1.99 GB/s at 60 Hz, 3.98 GB/s at 120 Hz. At 5120×2880 it is 59.0 MB and 3.54 GB/s at 60 Hz. Count each write; a copy also reads the source.
- **Record per run:** host GPU and driver, import accepted or refused, texture placement, shadow texels copied, modifier, exporter and compositor devices, VRAM/GTT placement, fence wait time.
- **`copy_count` should be split** into CPU copies, GPU copies and device migrations. A DMA-BUF import alone does not make it zero.
- **Keep per-frame work off the host-call slot.** It is a single slot and the calling CPU ignores interprocessor interrupts while waiting ([fki][hc-one], [R01 §5][r01]). Surface backings are cached for 1 s, so page lists need not be resent per frame, but fence polls are host calls. **Source-inspected;** their cost is **blocked/unknown**.

## 8. Limitations

- Nothing from hosted macOS was run. Every statement about runtime behaviour there is source reading or an upstream report.
- PR #159's tests are the author's own, on NVIDIA. No AMD or Intel report was found in the files read; that is absence of evidence.
- The io_uring mapping used in phase B resembles `xnu-foreign` (shared, anon inode, `VM_MIXEDMAP`) but has ordinary system pages, not device-managed ones.
- An aarch64 AMD system may ship different Mesa, libdrm or kernel versions. Recheck the anonymous-only flag there.
- Multi-plane, 10-bit, half-float, HDR, protected and compressed-modifier buffers were not tested.

[rev]: https://github.com/AFK-surf/xnulinux/commit/e1aacf6ce3018139ac3457b0e540056818fd3af1
[pr159]: https://github.com/AFK-surf/xnulinux/pull/159
[r01]: https://github.com/deepwatrcreatur/darwinbox/issues/1
[kx-wiring]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L71-L107
[kx-held]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L109-L157
[kx-map]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L305-L405
[kx-blob]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L426-L486
[kx-ranges]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L53-L69
[kx-close]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L568-L590
[kx-surf]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDrm/XnuDrm.cpp#L488-L529
[hc-one]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L8-L18
[hc-max]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L35-L36
[hc-xlate]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L235-L256
[hc-pin]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L318-L368
[hc-fmmap]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L370-L409
[hc-foreign]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_hostcall.c#L411-L458
[fa-page]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/fki-ko/fki_arm64.c#L394-L424
[d-main]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-drm/xnudrmd.c#L307-L318
[d-default]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-drm/xnudrmd.c#L277-L297
[g-map]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-drm/xnudrmd_virgl.c#L225-L255
[g-guest]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-drm/xnudrmd_virgl.c#L308-L328
[g-fence]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-drm/xnudrmd_virgl.c#L264-L276
[proto]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-drm/xnudrm_proto.h#L21-L46
[l-prime]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-drm/darwin/xnudrm.c#L346-L352
[l-poll]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-drm/darwin/xnudrm.c#L542-L601
[l-guest]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-drm/darwin/xnudrm.c#L430-L447
[q-alloc]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/venus/patches/0011-venus-host-pointer-import-on-macos.patch#L56-L121
[q-noexport]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/venus/patches/0011-venus-host-pointer-import-on-macos.patch#L282-L297
[q-bo]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/venus/patches/0011-venus-host-pointer-import-on-macos.patch#L412-L448
[r-import]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/venus/virglrenderer-patches/0002-vkr-shm-resource-by-host-pointer.patch#L34-L58
[v5]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/venus/patches/0005-venus-private-fence-fds.patch#L100-L104
[p-sync]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/src/xnu-cpu-metal-bundle/XnuCpuMetalPlugin.mm#L582-L652
[p-disp]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/src/xnu-cpu-metal-bundle/XnuCpuMetalPlugin.mm#L653-L694
[p-wait]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/src/xnu-cpu-metal-bundle/XnuCpuMetalPlugin.mm#L2504-L2521
[p-cache]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/src/xnu-cpu-metal-bundle/XnuCpuMetalPlugin.mm#L3011-L3033
[p-back]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/src/xnu-cpu-metal-bundle/XnuCpuMetalPlugin.mm#L3052-L3106
[p-over]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/src/xnu-cpu-metal-bundle/XnuCpuMetalPlugin.mm#L3108-L3144
[p-new]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/src/xnu-cpu-metal-bundle/XnuCpuMetalPlugin.mm#L3222-L3251
[m-imported]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/src/xnu-m2v-bridge/src/lib.rs#L726-L730
[c-surf]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuCpuMetal/XnuCpuMetal.cpp#L62-L84
[x-ctl]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L308-L327
[x-rel]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L673-L682
[x-pub]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L703-L794
[x-layer]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L1110-L1126
[x-loop]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L1264-L1278
[x-await]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/kexts/XnuDisplay/XnuDisplay.cpp#L1293-L1326
[t-foreign]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/tools/hosted/xnu-vt/xnu-vt.c#L289-L306
[t-view]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/tools/hosted/xnu-vt/xnu-vt.c#L315-L372
[t-present]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/tools/hosted/xnu-vt/xnu-vt.c#L375-L418
[tv-src]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/tools/hosted/xnu-vt/xnu-vt-vk.c#L188-L213
[tv-copy]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/tools/hosted/xnu-vt/xnu-vt-vk.c#L313-L353
[doc-open]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/docs/production.md#L74-L75
[bench]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/test/test_iosurface_bench.mm#L23-L92
[hostptr]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/venus/test/hostptr.c#L1-L5
[pin-vg]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/tools/dgx-spark/gpu/build-virglrenderer.sh#L5-L9
[pin-mv]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/scripts/fetch-sources.sh#L34
[vg-export]: https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/7b0f9d6ad3a8aca067f086fd9999a37a167d3a6e/src/virglrenderer.c#L1620-1647
[vg-shm]: https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/7b0f9d6ad3a8aca067f086fd9999a37a167d3a6e/src/venus/vkr_context.c#L257-288
[vg-memexp]: https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/7b0f9d6ad3a8aca067f086fd9999a37a167d3a6e/src/venus/vkr_device_memory.c#L898-954
[vg-force]: https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/7b0f9d6ad3a8aca067f086fd9999a37a167d3a6e/src/venus/vkr_device_memory.c#L552-622
[mv-place]: https://github.com/steelbrain/metal2vulkan/blob/d9236a8a11d3b90a1aa27b54e2d74d3891c4d2e5/crates/metal2vulkan-runtime/src/texture_placement.rs#L15-L54
[mv-why]: https://github.com/steelbrain/metal2vulkan/blob/d9236a8a11d3b90a1aa27b54e2d74d3891c4d2e5/crates/metal2vulkan-runtime/src/texture_placement.rs#L77-L115
[mv-count]: https://github.com/steelbrain/metal2vulkan/blob/d9236a8a11d3b90a1aa27b54e2d74d3891c4d2e5/crates/metal2vulkan-runtime/src/work_counts.rs#L11101
[lx-anon]: https://github.com/gregkh/linux/blob/d88db0afbbce4f1e9d73fcd16ec4ed872b6a5bc5/drivers/gpu/drm/amd/amdgpu/amdgpu_ttm.c#L779-L784
[lx-udma]: https://github.com/gregkh/linux/blob/d88db0afbbce4f1e9d73fcd16ec4ed872b6a5bc5/drivers/dma-buf/udmabuf.c#L269-L288
[dr-anon]: https://gitlab.freedesktop.org/mesa/drm/-/blob/e984d448b8b17aab853369e6c203e53719f46de1/amdgpu/amdgpu_bo.c#L587-588
[me-radv]: https://gitlab.freedesktop.org/mesa/mesa/-/blob/0fadfea4f394211946f308458f614839ef253ee8/src/amd/vulkan/winsys/amdgpu/radv_amdgpu_bo.c#L696-700
[mv-back]: https://github.com/steelbrain/metal2vulkan/blob/d9236a8a11d3b90a1aa27b54e2d74d3891c4d2e5/crates/metal2vulkan-runtime/src/host_backing.rs#L18-L55
