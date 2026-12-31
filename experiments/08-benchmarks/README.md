# Experiment 08: fractional-scaling baselines

Evidence for [docs/research/benchmark-results.md](../../docs/research/benchmark-results.md) (issue #8, Bead `dbox-xqb`). It measures what a native Linux window costs at 100 to 200% scale, so that a macOS bridge has something to be compared with.

It runs in a private **headless** compositor. It does not measure a physical display, KWin or macOS.

## Files

| File | Role |
| --- | --- |
| `fsbench.c` | Wayland client that draws a synthetic page and logs one line per frame |
| `bench.py` | Starts a private sway per configuration, samples CPU and GPU, prints CSV rows |
| `run.sh` | Entry point; takes its tools from the nixpkgs revision pinned in `flake.nix` |
| `results/2026-12-31-baselines.csv` | Own rows, R05 rows and unmeasured rows in one table |
| `results/2026-12-31-environment.txt` | Sanitized host inventory |

## Run

```bash
bash experiments/08-benchmarks/run.sh smoke                    # short check, about 4 minutes
bash experiments/08-benchmarks/run.sh env                      # inventory and 30 s without a benchmark
bash experiments/08-benchmarks/run.sh all > own.csv            # everything, about 2 hours
bash experiments/08-benchmarks/run.sh all 4k-150 > own.csv     # only names that contain 4k-150
bash experiments/08-benchmarks/run.sh merge own.csv > results/2026-12-31-baselines.csv
```

- `DBX_WARM`, `DBX_SECONDS` and `DBX_RUNS` change the default of 30 s warm-up and 3 runs of 60 s.
- `DBX_KEEP=1` keeps the raw per-frame logs of the last configuration in `/tmp/dbx08-*`. Otherwise everything is deleted.
- GPU names and driver paths in `bench.py` fit the test host. Another host needs its own `GPUS`, `NAMES` and `VENDOR` entries.

**Safety.** No root. The compositor gets its own runtime directory, headless outputs and no input devices. The variables that point to the user's session are removed first. It does share the GPU with the desktop, so expect it to be up to about 75% busy on an integrated GPU, against 30% before.

## Workload

One window fills each output, except in `resize`. It draws once per frame callback.

| Workload | What changes per frame | Damage |
| --- | --- | --- |
| `scroll` | A text-like page moves by 4 logical pixels | Whole window |
| `resize` | A floating window takes a new size, between 50% and 95% of the output, driven by the client | Whole window, new buffers |
| `typing` | One text line in the middle | One line, 20 logical pixels high |
| `move` | Scrolling window is sent to the other output every 2 s | Whole window |

| Render mode | Buffer size | Stands for |
| --- | --- | --- |
| `exact` | Logical size × scale, rounded half up, as `wp_fractional_scale_v1` asks | A good native client |
| `oversample 2x` | Logical size × 2, scaled down by the compositor through `wp_viewporter` | The pixel count of a macOS "looks like" mode. **It is not macOS code** |

| Buffer path | How pixels get there |
| --- | --- |
| `dmabuf` | Drawn by the GPU with OpenGL ES and shared without a copy |
| `wl_shm` | A prepared page is copied by the CPU into shared memory, then uploaded by the compositor. This is the Linux half of a copied-frame bridge |

Configuration names end in `-nvidia` when both sides use the second GPU, and in `-cross` when the client draws on it and the compositor uses the AMD GPU.

## Measurement

- **Frame interval** (`p50_ms`, `p95_ms`, `p99_ms`): time between presented frames, from `wp_presentation`. R05 uses the same definition.
- **Headless presentation is not a display.** wlroots 0.20.3, which sway 1.12 uses here, presents as soon as the compositor has *submitted* its work, and starts a 16 ms timer ([output.c][wlr-out]). So:
  - "60 Hz" really runs at up to 62.5 Hz, and an interval is 16 ms plus the time the compositor's thread was blocked.
  - Presentation does not wait for the GPU. **An overloaded GPU can still show perfect intervals.** Read the GPU columns too.
  - `missed_intervals` counts intervals above 25 ms. There is no real vsync to miss.
- **GPU time**: `client_gpu_p50_ms` comes from OpenGL timer queries. The two `_ms_per_frame` columns come from the kernel's per-process counter (`drm-engine-gfx` in `fdinfo`, AMD only).
- **`gpu_mhz` is sampled twice a second and includes idle moments.** It is not the clock while drawing, so do not scale milliseconds with it.
- **`gpu_pct` is for the whole device**, including the user's desktop. It was already 29% in the 30 s sample without a benchmark.
- **Input to present**: the client sends a click through sway's virtual pointer every 241 ms and notes when the frame that shows it is presented. One process, one clock. USB, the display and any capture are not included.
- **`stripe_contrast`**: the client draws one-pixel black and white stripes. A screenshot of the output taken after the last run gives 1.00 if every buffer pixel reached its own output pixel, and less if the picture was resampled.
- **`rescale_p50_ms`**: from the request to move the window until the first presented frame at the new output's scale.
- The device that draws and the one that composites are read from the open files of both processes. A run on the wrong GPU stops with an error.
- Direct scan-out is switched off (`WLR_SCENE_DISABLE_DIRECT_SCANOUT`). A headless output would accept any buffer, and compositing would never be measured.

## CSV schema

The first 28 columns are those of [benchmarks.md](../../docs/research/benchmarks.md#result-format), in that order. `null` means not measured. New columns follow:

| Columns | Meaning |
| --- | --- |
| `evidence` | Label from AGENTS.md. Rows with `blocked/unknown` have no measurements |
| `render_mode`, `buffer_path`, `format`, `modifier` | As above; the last two are read from a protocol trace |
| `gpu_driver`, `exporter_device`, `compositor_device`, `import_result` | Asked for by [R03](../../docs/research/buffers.md#for-r08-4k-benchmarks). `import_result` is whether the compositor accepted the DMA-BUF |
| `cpu_copies`, `gpu_copies`, `device_migrations` | R03's split of `copy_count`. Counted from the code path, not traced. `null` where the driver may copy without telling us |
| `presented_fps`, `missed_intervals`, `commit_present_*`, `input_*` | Timing |
| `client_gpu_*`, `compositor_gpu_ms_per_frame`, `gpu_mhz`, `gpu_temp_c`, `gpu_power_w` | GPU. Power is the sensor of the GPU in use; on the integrated GPU it covers the processor package |
| `compositor_cpu_pct`, `client_rss_mib`, `compositor_rss_mib`, `cpu_temp_c`, `host_other_cpu_pct` | CPU in percent of one core. `cpu_pct` is the client; `host_other` is everything else on the machine |
| `stripe_contrast`, `rescale_*` | Sharpness and output change |

With two windows there is one row per window. The compositor's columns then cover both outputs.

`dropped_frames` differs by source. Here it counts frames the compositor discarded. In R05 rows it counts frames the producer dropped.

## Limits

- One compositor (sway), one synthetic page, full-screen windows, no other windows on the output.
- `resize` lets the client choose sizes. It covers new buffers and rescaling, not the round trip of an interactive drag.
- Fence waits, memory bandwidth and copies inside drivers are not measured.
- Only 60 Hz.

[wlr-out]: https://gitlab.freedesktop.org/wlroots/wlroots/-/blob/4748d7d6088bf598e8f0858f128b9d2c99f3f6e0/backend/headless/output.c#L72-L77
