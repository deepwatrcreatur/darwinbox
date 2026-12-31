# 4K fractional scaling benchmark plan

Status: native headless baseline recorded in [benchmark-results.md](benchmark-results.md); physical and macOS rows open. User reports serious lag on a 4K TV and BenQ 32-inch monitor when fractional scaling in Hackintosh; no diagnosis established. Avoid unsupported claims WindowServer is entirely single-threaded.

## Why measure
At 3840×2160 physical resolution, a macOS “looks like 2560×1440” mode may render 5120×2880 before downsampling (14.75 vs 8.29 Mpx, +78%); 3008×1692 at 2x yields 6016×3384 (20.36 Mpx, +145%). Actual per-app backing and compositor path vary. Wayland supports fractional-scale hints and viewport mapping, but an app may still render an oversized buffer. GPU acceleration, CPU, synchronization, memory bandwidth and display refresh all matter.

## Controlled comparisons
- 1920×1080, 2560×1440, 3840×2160; 60 Hz mandatory, 120 Hz optional.
- For 4K: 100%, 125%, 150%, 175%, 200%; mixed DPI dual monitor when possible. Report logical size, rendered buffer dimensions, physical output and measured refresh; do not compare different effective content sizes without noting it.
- Native Linux equivalent workload baseline; reference Mac/VM full display; reference per-window capture; hosted CPU path; hosted GPU path; optional shared-buffer path. Report unsupported cases rather than faking equivalence.
- Same app content, drag/resize/scroll patterns, window count, theme, refresh, GPU clocks and machine load. Use an authorized synthetic app/window early; later Xcode project.
- Warm up 30s, record at least 60s × 3 runs, retain cold start separately, report p50/p95/p99 frame times, missed-vsync count, dropped frames, end-to-end input-to-present latency and jitter.
- Record CPU per process/thread, RSS, GPU utilization, memory and transfer bandwidth, copies per frame, producer/render/compositor timings, power/temperature when available. Be clear whether frame timing tracks app, transport or compositor display presentation. Avoid comparing incomparable tools without calibration.
- At 60 Hz frame budget is 16.67 ms; at 120 Hz 8.33 ms. Initial aim: 4K 60Hz, added bridge latency below 5 ms p95, no unbounded queue, zero avoidable copies where feasible — targets, not results.
- Capture vs zero-copy: instrument import/allocation, format/modifier/stride changes, fence wait and release, full-window vs damage updates; verify same buffer identity if claiming zero copy.
- Validate text clarity, input coordinates and independent toplevel resize/focus on each scale; include obscured, minimized, dialog and mixed-monitor cases.

## Result format
CSV columns: run_id, date, backend, host_cpu, host_gpu, linux_kernel, darwin_build, revision, compositor, logical_w, logical_h, buffer_w, buffer_h, output_w, output_h, hz, scale, workload, sample_count, p50_ms, p95_ms, p99_ms, dropped_frames, copy_count, bridge_p95_ms, cpu_pct, gpu_pct, notes. Use null for unavailable metric; record measurement methodology and raw-log path. Never commit private app content.
