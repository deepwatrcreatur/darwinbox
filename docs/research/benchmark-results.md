# R08: What fractional scaling costs at 4K

- Issue: [#8](https://github.com/deepwatrcreatur/darwinbox/issues/8) · Bead `dbox-xqb` · Brief: [tasks/08.md](tasks/08.md) · Plan: [benchmarks.md](benchmarks.md) · Branch: `research/08-benchmarks`
- Date: 2026-12-31. Author: R08 research worker (Claude Code agent).
- Experiment: [experiments/08-benchmarks](../../experiments/08-benchmarks/README.md), with method, schema, commands and [all rows](../../experiments/08-benchmarks/results/2026-12-31-baselines.csv).
- Builds on [R05](seamless.md#5-copied-frame-baseline) (copied frames) and [R03](buffers.md#for-r08-4k-benchmarks) (copy columns).

Labels are those of [AGENTS.md](../../AGENTS.md): **source-inspected**, **upstream-reported**, **locally reproduced**, **hypothesis**, **blocked/unknown**. A label at the start of a section, paragraph, list item or table covers all of it unless another label appears.

## Summary

1. **Fractional scaling itself is free for a client that draws at the exact size (locally reproduced).** At 4K, a full-screen redraw costs about 4 ms of GPU time per frame at 100, 125, 150, 175 and 200% alike.
2. **Drawing at 2x and scaling down, which is what macOS does, is what costs (locally reproduced with a synthetic Linux client).** GPU time rises by 18% at 175%, 44% at 150% and 95% at 125%. It also blurs one-pixel detail.
3. **No case missed 60 Hz on the AMD GPU that drives this host's TV, but this is a headless result.** Its timestamps do not wait for the GPU, so the GPU times are the finding, not the smooth frame intervals ([§2](#2-what-the-numbers-can-and-cannot-show)).
4. **For the bridge, moving pixels matters far more than scaling them.** R05 needs 103 ms to send one 4K frame through its tunnel. Linux needs about 4 ms of GPU time to draw and composite one.
5. **The reported lag on the 4K TV and the 32-inch monitor is not explained.** Nothing here ran on a physical display or on macOS. Those rows are **blocked/unknown**.

## 1. Inventory

**Locally reproduced**, read-only.

| Item | Value |
| --- | --- |
| CPU | AMD Ryzen 9 7950X3D, governor `powersave`, preference `balance_performance` |
| GPU used for the main results | AMD integrated (RAPHAEL_MENDOCINO), Mesa 26.1.8, automatic clocks. It drives the display |
| Second GPU | NVIDIA Tesla P40, driver 580.178.04, no display attached |
| Kernel | Linux 7.3.9 |
| User's desktop | KWin 6.6.6 on Wayland, offers `wp_fractional_scale_manager_v1` and `wp_viewporter`. Not changed and not measured |
| Physical display | One 4K TV over HDMI: 3840×2160 at **120 Hz, scale 100%** |
| BenQ 32-inch monitor | Not connected to this host. Model, resolution and refresh **blocked/unknown** |
| Benchmark compositor | sway 1.12 (wlroots 0.20.3), headless, OpenGL ES renderer, 60 Hz requested |
| Reference Mac (R05) | macOS 26.7.4 (25G429), one 4K display at 1× and **30 Hz** |

## 2. What the numbers can and cannot show

- **Headless presentation is a timer (source-inspected).** wlroots reports a frame as presented once its work is submitted, then waits 16 ms ([output.c][wlr]). "60 Hz" is therefore up to 62.5 Hz, and an ideal interval is 16.0 ms, not 16.67. A GPU that is too slow would not show up in the intervals.
- **GPU time per frame is the useful measure.** It comes from the kernel's counter for each process. It repeats within 4% between runs.
- **The 2x case is a stand-in.** It has the pixel count of a macOS "looks like" mode, but a Linux client draws it and sway scales it. macOS may do more or less work (**blocked/unknown**).
- **The page is synthetic**, one full-screen pass per frame. A real application may draw less per frame or cost more per pixel.

## 3. How many pixels each mode moves

Arithmetic for a 3840×2160 output. The buffer sizes for 125 to 200% were also observed in the runs. Data rates count uncompressed 4-byte pixels written once at 60 Hz.

| Scale | Logical size | Exact buffer | 2x buffer | 2x against output | Written by the client, exact / 2x |
| --- | --- | --- | --- | --- | --- |
| 100% | 3840×2160 | 3840×2160, 8.29 Mpx | same (drawn at 1x) | 0% | 1.99 / 1.99 GB/s |
| 125% | 3072×1728 | 3840×2160 | 6144×3456, 21.23 Mpx | **+156%** | 1.99 / 5.10 GB/s |
| 150% | 2560×1440 | 3840×2160 | 5120×2880, 14.75 Mpx | **+78%** | 1.99 / 3.54 GB/s |
| 175% | 2194×1234 | 3840×2160 | 4388×2468, 10.83 Mpx | **+31%** | 1.99 / 2.60 GB/s |
| 200% | 1920×1080 | 3840×2160 | 3840×2160, 8.29 Mpx | 0% | 1.99 / 1.99 GB/s |

- The compositor then reads that buffer and writes 8.29 Mpx to the output. GPU compression can lower the real traffic; it was not measured.
- Logical content differs per scale: at 200% a quarter as much fits on the screen as at 100%. Only compare exact and 2x on the same row.
- **Exact is not always exact (locally reproduced).** At 1440p the logical size is not a whole number for 150% and 175%. sway rounds it down, so the buffers came out at 2559×1440 and 2559×1439, one pixel short of the output. The protocol's own rule, round half away from zero ([fractional-scale-v1][fs]), was followed for the buffer.

## 4. Results

**Locally reproduced.** Three runs of 60 s after a 30 s warm-up. Every figure is the median of the three runs. The p95 of the frame interval differed by at most 0.01 ms between runs. "GPU" is milliseconds per frame.

### 4.1 Scrolling, exact size

Full-screen window, whole window redrawn every frame, buffers shared as DMA-BUF without a copy.

| Output | Scale | Logical | Buffer | Interval p50 / p95 / p99 | Client GPU | Compositor GPU |
| --- | --- | --- | --- | --- | --- | --- |
| 1080p | 100% | 1920×1080 | 1920×1080 | 16.10 / 16.14 / 16.20 ms | 0.66 | 0.74 |
| 1080p | 125% | 1536×864 | 1920×1080 | 16.10 / 16.14 / 16.20 ms | 0.64 | 0.73 |
| 1080p | 150% | 1280×720 | 1920×1080 | 16.10 / 16.14 / 16.20 ms | 0.64 | 0.72 |
| 1080p | 175% | 1097×617 | 1920×1080 | 16.10 / 16.14 / 16.20 ms | 0.63 | 0.72 |
| 1080p | 200% | 960×540 | 1920×1080 | 16.10 / 16.15 / 16.20 ms | 0.63 | 0.73 |
| 1440p | 100% | 2560×1440 | 2560×1440 | 16.10 / 16.14 / 16.21 ms | 0.98 | 1.07 |
| 1440p | 125% | 2048×1152 | 2560×1440 | 16.10 / 16.14 / 16.20 ms | 0.92 | 1.05 |
| 1440p | 150% | 1706×960 | 2559×1440 | 16.10 / 16.15 / 16.20 ms | 0.92 | 1.04 |
| 1440p | 175% | 1462×822 | 2559×1439 | 16.10 / 16.15 / 16.21 ms | 0.90 | 1.06 |
| 1440p | 200% | 1280×720 | 2560×1440 | 16.10 / 16.15 / 16.20 ms | 0.91 | 1.05 |
| **4K** | 100% | 3840×2160 | 3840×2160 | 16.09 / 16.14 / 16.19 ms | 2.15 | 2.12 |
| **4K** | 125% | 3072×1728 | 3840×2160 | 16.10 / 16.14 / 16.20 ms | 2.03 | 2.12 |
| **4K** | 150% | 2560×1440 | 3840×2160 | 16.10 / 16.14 / 16.19 ms | 2.02 | 2.12 |
| **4K** | 175% | 2194×1234 | 3840×2160 | 16.10 / 16.14 / 16.20 ms | 1.97 | 2.11 |
| **4K** | 200% | 1920×1080 | 3840×2160 | 16.10 / 16.14 / 16.20 ms | 2.00 | 2.12 |

- All 15 cases: no discarded frame, client CPU below 1% and compositor CPU below 1% of one core, client memory 78 MiB, compositor memory 100 to 110 MiB.
- No missed interval, except one at the end of some third runs. In the raw logs we kept, that is our own screenshot starting.

### 4.2 Exact against 2x at 4K

| Scale | Mode | Buffer | Interval p50 / p95 / p99 | Client + compositor GPU | Change | Stripe contrast |
| --- | --- | --- | --- | --- | --- | --- |
| 125% | exact | 8.29 Mpx | 16.10 / 16.14 / 16.20 ms | 2.03 + 2.12 = 4.15 ms | | 1.00 |
| 125% | 2x | 21.23 Mpx | 16.10 / 16.14 / 16.19 ms | 4.94 + 3.16 = **8.10 ms** | **+95%** | 0.32 |
| 150% | exact | 8.29 Mpx | 16.10 / 16.14 / 16.19 ms | 2.02 + 2.12 = 4.14 ms | | 1.00 |
| 150% | 2x | 14.75 Mpx | 16.10 / 16.14 / 16.19 ms | 3.45 + 2.50 = **5.95 ms** | **+44%** | 0.44 |
| 175% | exact | 8.29 Mpx | 16.10 / 16.14 / 16.20 ms | 1.97 + 2.11 = 4.08 ms | | 1.00 |
| 175% | 2x | 10.83 Mpx | 16.10 / 16.14 / 16.21 ms | 2.57 + 2.25 = **4.82 ms** | **+18%** | 0.49 |

- **The intervals look identical; the GPU load does not.** This is why frame intervals alone are not enough here.
- Stripe contrast is 1.00 when each buffer pixel lands on its own output pixel. Exact fractional scaling keeps it. 2x loses about half or more of one-pixel detail.

### 4.3 Resize and small updates at 4K

| Workload | Scale | Largest buffer | Interval p50 / p95 / p99 | Client GPU | Compositor GPU | Compositor CPU |
| --- | --- | --- | --- | --- | --- | --- |
| Resize every frame | 100% | 3648×2052 | 16.09 / 16.14 / 16.19 ms | 1.24 | 1.41 | 6.5% |
| Resize every frame | 125% | 3648×2051 | 16.10 / 16.14 / 16.21 ms | 1.17 | 1.30 | 1.5% |
| Resize every frame | 150% | 3648×2052 | 16.10 / 16.14 / 16.22 ms | 1.17 | 1.30 | 1.5% |
| Resize every frame | 175% | 3647×2051 | 16.10 / 16.15 / 16.22 ms | 1.14 | 1.31 | 1.5% |
| Resize every frame | 200% | 3648×2052 | 16.08 / 16.13 / 16.19 ms | 1.16 | 1.38 | 6.5% |
| One text line changes | 150% | 3840×2160 | 16.10 / 16.14 / 16.20 ms | 2.22 | **0.25** | 0.8% |

- **Resizing causes no hitches natively**, although almost every frame needs new buffers. The client picks the sizes, so the round trip of a mouse drag is not covered. The mean buffer is 4.6 Mpx, which is why GPU time is lower than when scrolling.
- Why the compositor uses more CPU at the whole-number scales is **blocked/unknown**.
- **Telling the compositor what changed cuts its work from 2.12 to 0.25 ms.** Our client still redraws everything; a real one would save there too.

### 4.4 Two outputs with different scales

3840×2160 at 150% next to 2560×1440 at 125%. This pair is an example, not the user's setup.

| Case | Interval p50 / p95 / p99, 4K | Same, 1440p | GPU per refresh, both clients + compositor |
| --- | --- | --- | --- |
| Exact, one window on each | 16.10 / 16.14 / 16.20 ms | 16.10 / 16.16 / 16.22 ms | 1.94 + 0.97 + 2.83 = 5.74 ms |
| 2x, one window on each | 16.10 / 16.14 / 16.19 ms | 16.10 / 16.16 / 16.22 ms | 3.41 + 2.33 + 3.68 = **9.42 ms** (+64%) |
| Exact, one window moved every 2 s | 16.10 / 16.15 / 16.21 ms, both outputs | | 1.41 + 1.66 = 3.07 ms |

After a move, the first frame at the new output's scale appears after 27 ms (p50) and 34 ms (p95), about two frames. Two frames per move are discarded. A window that straddles both outputs was not tested.

### 4.5 Input to present

A click through sway's virtual pointer until the frame that shows it is presented, about 250 clicks per run.

| Case at 4K | p50 | p95 |
| --- | --- | --- |
| Native, GPU, all scales, exact and 2x | 24 to 25 ms | 31 to 32 ms |
| Native, copied through `wl_shm` | 24 to 25 ms | 27 to 30 ms |
| R05 local control, 1000×760 | 27 ms | 34 ms |
| R05 reference Mac, 1000×760 | 63 ms | 84 ms |

This is one to two timer periods, as expected for a client that draws on the next frame. A real mouse and a real display add to it. The copied path is not faster in reality: it commits later in the period, so the click waits less.

## 5. Copied frames against shared buffers

**Locally reproduced**, here and in R05. All rows are 3840×2160 pixels per frame unless noted.

| Path | Shown per second | Interval p50 / p95 / p99 | CPU, client + compositor | CPU copies |
| --- | --- | --- | --- | --- |
| Native DMA-BUF, 100% | 62.1 | 16.09 / 16.14 / 16.19 ms | 0.6 + 0.8% | 0 |
| Native `wl_shm`, 100% | 61.9 | 16.15 / 16.20 / 16.23 ms | 20 + 11% | 2 |
| Native `wl_shm`, 150% exact | 62.1 | 16.11 / 16.15 / 16.19 ms | 20 + 11% | 2 |
| Native `wl_shm`, 150% 2x (5120×2880) | 62.1 | 16.11 / 16.16 / 16.19 ms | **34 + 18%** | 2 |
| Native `wl_shm`, 100%, composited on the NVIDIA GPU | 60.9 | 16.40 / 16.46 / 16.72 ms | 12 + 39% | 2 |
| R05 local control, no Mac | 60.0 of 60 | 16.6 / 17.3 / 18.1 ms | 26% + not measured | at least 1 |
| R05 reference Mac, 1920×1080 | 29.9 **of 30** | 32.8 / 38.8 / 48.0 ms | 19% + not measured | at least 1 |
| **R05 reference Mac, 4K** | **9.3 of 30** | 107 / 118 / 142 ms | 22% + not measured | at least 1 |

R05's bridge time at p95 was 8.4 ms (local control), 54 ms (Mac, 1080p) and 185 ms (Mac, 4K).

**Before comparing R05 with the native rows:**

- **The Mac's display ran at 30 Hz.** 30 frames per second is the ceiling of every Mac row, not a limit of the bridge.
- R05's source is paced at 60 or 30 Hz. The native client follows sway's 62.5 Hz timer.
- R05 did not record which GPU composited. Its harness opens the NVIDIA GPU on this host when run today, so its rows most likely used that one (**hypothesis**).
- R05 counts only its own copy. We also count the compositor's upload.

**The wrong GPU is easy to get.** With no settings, both sway and our client chose the NVIDIA GPU, which has no display.

| 4K at 150%, exact / 2x | Shown per second | Compositor CPU | Compositor GPU |
| --- | --- | --- | --- |
| Both on the AMD GPU | 62.1 / 62.1 | 0.8 / 0.9% | 2.12 / 2.50 ms |
| Both on the NVIDIA GPU | **52.7 / 50.6** | 25 / 33% | not available |
| Client on NVIDIA, compositor on AMD | 62.0 / 62.0 | 1.1 / 1.1% | 2.75 / 3.85 ms |

- In the all-NVIDIA case sway's thread is blocked for about 3 to 4 ms per frame. The cause is **blocked/unknown**.
- The crossing case works because NVIDIA's driver exports a linear buffer that the AMD side accepts. The screenshots show the right picture. In R03's own Vulkan test the same direction imported but failed on first use, so the difference is probably how the buffer is laid out and placed (**hypothesis**).

## 6. Not measured

All **blocked/unknown**. The CSV has a row for each, without numbers.

| Row | Why |
| --- | --- |
| Physical 4K TV | Needs a test window and scale changes on the user's own session. That needs the operator's approval |
| BenQ 32-inch monitor | Not connected to this host |
| Reference Mac, full desktop and scaled modes | Not run. Its display is 30 Hz at 1× |
| R05 bridge at 125 to 200% | Its presenter shows frames 1:1 at 100% only |
| Hosted CPU and GPU paths | Hosted macOS has not booted ([R01](hosted-xnu.md)). xnulinux's [IOSurface benchmark][bench] needs it |
| Hosted shared buffer | xnulinux exports no DMA-BUF ([R03](buffers.md)) |
| 120 Hz | Only 60 Hz was run |
| Fence waits, memory bandwidth, copies inside drivers | No counter was read for them |

## 7. Confounders

- **Sample size.** One host, one day. 3 × about 3700 intervals per case. p99 rests on about 37 frames per run.
- **Temperature.** The AMD GPU stayed at 52 to 56 °C and the CPU at 55 to 58 °C, so throttling is unlikely. The NVIDIA GPU reached 74 °C.
- **Clocks.** GPU and CPU clocks were automatic. The sampled GPU clock varied, but GPU time per frame did not follow it.
- **Shared GPU and CPU.** The user's desktop kept running: 29% GPU load in the 30 s sample without a benchmark, and 23 to 60% of one CPU core during the runs.
- **Synchronization.** There is no vsync. All windows are full-screen, and direct scan-out was switched off so that compositing is always included.
- **Order.** Cases ran one after another in a fixed order, not shuffled.

## 8. Diagnosis

| Suspected bottleneck | What the evidence says |
| --- | --- |
| Fractional scaling as such | **Not a bottleneck natively (locally reproduced).** Cost depends on buffer pixels, not on the scale factor |
| 2x drawing on the GPU | **Real cost, enough GPU time left at 60 Hz (locally reproduced).** 5.95 ms at 150% is 36% of the 16.67 ms budget |
| The same at 120 Hz, the TV's current mode | **Hypothesis.** The budget is 8.33 ms. At unchanged cost, 2x takes 71% of it at 150% and 97% at 125%, before the rest of the desktop. The two-output 2x case (9.42 ms) would not fit |
| Copying in Linux | **Moderate (locally reproduced).** About 31% of one core at 4K, 52% at 2x |
| Sending raw frames from the Mac | **The limit for the bridge at 4K (locally reproduced in R05).** 103 ms per frame. Whether the link or the tunnel software is the cause is **blocked/unknown** |
| Two captured 4K windows on the Mac | Slow pixel readback, 221 ms per frame in R05's profile (**locally reproduced**); GPU memory pressure is a **hypothesis** |
| WindowServer being single-threaded | **Blocked/unknown.** Nothing here measured WindowServer. Do not use it as an explanation |
| The lag the user sees | **Blocked/unknown.** 2x drawing on a weak GPU, a 30 Hz mode and the TV's own processing are all candidates (**hypothesis**) |

**Consequence for the bridge (arithmetic).** A Mac that draws 5120×2880 for a "looks like 2560×1440" window produces 28.3 Gbit/s of raw pixels at 60 Hz. The 3840×2160 pixels the output can show are 15.9 Gbit/s. R05's tunnel carried 2.4 Gbit/s. So scale down before sending, and send only what changed.

## 9. Gates before optimizing

**Hypothesis.** Proposed thresholds, in this order. Each needs the measurement named in it first.

1. **Physical baseline.** Do not optimize scaling until the lag shows up as presented intervals above 1.5 frames, or as GPU time over budget, on the real display.
2. **Transfer.** The bridge reaches 60 frames per second at 3840×2160 with bridge time below 5 ms at p95 on a 60 Hz guest. Try damage-only transfer first, then compression. Test the link without the tunnel to settle which one limits.
3. **Pixels.** Never send more pixels than the output shows. Compare a 1x guest at the exact size with a 2x guest scaled down on the Mac.
4. **Copies.** Work on shared buffers only when transfer is no longer the limit. Accept them only with one GPU on both sides and R03's identity evidence. The best case saves about 31% of one core at 4K.
5. **GPU budget.** Client plus compositor stay below 50% of the frame time (8.3 ms at 60 Hz, 4.2 ms at 120 Hz) on the display's GPU. Exact 4K takes 4.1 to 4.3 ms today: well inside the first and right at the second.
6. **Pinned GPU.** Every run records and checks both devices.

## 10. Next step

The smallest physical measurement, **with the operator's approval**, takes about 10 minutes and changes no setting: run `fsbench` full-screen on the TV at its current 120 Hz and 100%, once exact and once with a fixed 2x buffer. KWin then gives real vsync timestamps.

- `fsbench` needs one small addition for this: an option to force a 2x buffer at 100% scale. Its `--oversample` does nothing at whole-number scales.
- Pass if p95 stays below 12.5 ms with no missed frames. Otherwise compare with the GPU times above.
- Scale changes and the BenQ monitor come after that, because they alter the user's desktop.

[wlr]: https://gitlab.freedesktop.org/wlroots/wlroots/-/blob/4748d7d6088bf598e8f0858f128b9d2c99f3f6e0/backend/headless/output.c#L72-L77
[fs]: https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/3eab2dccf4bfdd85c16d312a6c8c8fbc2a6e73a8/staging/fractional-scale/fractional-scale-v1.xml#L43-L44
[bench]: https://github.com/AFK-surf/xnulinux/blob/e1aacf6ce3018139ac3457b0e540056818fd3af1/gpu/xnu-cpu-metal/test/test_iosurface_bench.mm
