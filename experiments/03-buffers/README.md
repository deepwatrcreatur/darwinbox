# Experiment 03: DMA-BUF and host-pointer probe

Evidence for [docs/research/buffers.md](../../docs/research/buffers.md) (issue #3, Bead `dbox-qif`). A user-space program that shares synthetic buffers between Vulkan devices and offers them to a Wayland compositor. **It does not run or test hosted macOS, `fki`, or an IOSurface.**

## Safety

- No root, kernel module, host configuration change, network service or Apple input.
- `/dev/udmabuf` is opened only if the user already has access; otherwise phase C is reported as unsupported.
- `run.sh` offers buffers to the session's compositor but shows no window. `run.sh --commit` shows windows only in a private headless weston with its own socket.
- The first run downloads build inputs from the Nix cache.
- **On a machine with both NVIDIA and AMD GPUs**, the NVIDIA-to-AMD case makes the amdgpu kernel driver log `Not enough memory for command submission!`. The probe reports it and continues; the host stayed stable here. Do not run it beside unsaved GPU work.

## Pinned inputs

- nixpkgs: the revision in this repository's `flake.nix` (`0a961f2ba865a8881a7689536f72d7a37a9b0c9b`), read by `run.sh`.
- Vulkan drivers come from the host, not from the pin. Record their versions with each result.

## Commands

```bash
bash experiments/03-buffers/run.sh
bash experiments/03-buffers/run.sh --commit
# system calls behind the RADV refusal
R03_WRAP="strace -f -e trace=ioctl" bash experiments/03-buffers/run.sh
```

## Phases

| Phase | Question |
| --- | --- |
| A | What does each driver say it can import, export and re-export? |
| B | Can the GPU use pages the process already has: anonymous, memfd, and driver-inserted pages of an anon-inode file (an io_uring ring, the nearest stand-in for `xnu-foreign`)? |
| C | The same through `/dev/udmabuf`, a real DMA-BUF over system pages |
| D | Does an exported image keep its pixels, stride, modifier and damage on a second device? Does it outlive the exporter? |
| E | Can a producer's fence travel with the DMA-BUF and be waited on by the consumer's GPU queue? |
| F | Do repeated share cycles leak descriptors? |
| G | Does a compositor accept the buffers? With `--commit`, do two windows get frames and releases? |

## Expected output

Each check prints `PASS`, `UNSUP` (a driver or compositor declined; a finding, not an error) or `FAIL`. The exit status is 0 only with no `FAIL`. `UNSUP` lines differ between machines.

| Log | Command | Result on 2026-12-31 |
| --- | --- | --- |
| [2026-12-31-full.txt](results/2026-12-31-full.txt) | `run.sh` | exit 0; 54 PASS, 5 UNSUP, 0 FAIL |
| [2026-12-31-commit.txt](results/2026-12-31-commit.txt) | `run.sh --commit` | exit 0; 24 commits, 24 frame callbacks, 11 releases |
| [2026-12-31-userptr-strace.txt](results/2026-12-31-userptr-strace.txt) | `strace` as above, trimmed to the relevant calls | `USERPTR` succeeds once, then `EPERM` twice |

Environment: x86-64, Ryzen 9 7950X3D, Linux 7.3.9, NixOS 26.05; Radeon iGPU (RADV, Mesa 26.1.8), Tesla P40 (NVIDIA 580.178.04), llvmpipe; KWin 6.6.6.

## Failure and cleanup

- Stop if the kernel log shows a GPU reset or the desktop stalls.
- The build directory and private weston are removed on exit. If the script is killed with `SIGKILL`, stop a leftover `weston --socket=r03-headless` by hand.
- `--commit` waits at most 5 s for each event. Its output is large enough for two windows side by side because a covered window gets no frame callback.

## Limits

- Matching contents show that both sides reach the same data without an application copy. They do not rule out copies or migrations inside a driver.
- There is no negative control for the fence test, and composited pixels are not checked.
- Only single-plane 8-bit BGRA was used, on 4 KiB x86-64 pages.
