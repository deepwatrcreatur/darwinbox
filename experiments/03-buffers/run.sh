#!/usr/bin/env bash
# Build and run the R03 probe with the repository's pinned nixpkgs. No root, no modules, no host configuration changes.
#   run.sh             phases A-G; against the session's compositor only buffers are offered, no window is made
#   run.sh --commit    phases A and G with two windows, in a private headless weston (never the session's compositor)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../.." && pwd)
if [ -z "${R03_IN_SHELL:-}" ]; then
  pk=(gcc pkg-config wayland wayland-scanner wayland-protocols vulkan-headers vulkan-loader linuxHeaders)
  [ "${1:-}" = --commit ] && pk+=(weston)
  rev=$(sed -n 's#.*github:NixOS/nixpkgs/\([0-9a-f]\{40\}\).*#\1#p' "$root/flake.nix")
  exec nix-shell -I "nixpkgs=https://github.com/NixOS/nixpkgs/archive/$rev.tar.gz" -p "${pk[@]}" \
    --run "R03_IN_SHELL=1 bash $(printf %q "$here/run.sh") ${1:-}"
fi
out=$(mktemp -d); trap 'kill ${wpid:-} 2>/dev/null || true; rm -rf "$out"' EXIT
wp=$(pkg-config --variable=pkgdatadir wayland-protocols)
for x in "$wp/stable/linux-dmabuf/linux-dmabuf-v1.xml" "$wp/stable/xdg-shell/xdg-shell.xml"; do
  b=$(basename "$x" .xml)
  wayland-scanner client-header "$x" "$out/$b-client.h"; wayland-scanner private-code "$x" "$out/$b.c"
done
gcc -std=gnu11 -O1 -g -Wall -Wno-unused-parameter -Wno-missing-braces -I"$out" -o "$out/probe" "$here/dmabuf_probe.c" "$out"/*.c \
  $(pkg-config --cflags --libs wayland-client vulkan)
if [ "${1:-}" = --commit ]; then
  mkdir -m 700 "$out/rt"; export XDG_RUNTIME_DIR="$out/rt" WAYLAND_DISPLAY=r03-headless
  weston --backend=headless --renderer=gl --width=5120 --height=2880 --socket=r03-headless --no-config --idle-time=0 >"$out/weston.log" 2>&1 & wpid=$!
  for _ in $(seq 50); do [ -S "$out/rt/r03-headless" ] && break; sleep 0.1; done
  grep -E 'weston [0-9]|GL renderer|GL version|EGL vendor|dmabuf|error|fail' "$out/weston.log" || true
fi
rc=0; ${R03_WRAP:-} "$out/probe" ${1:-} || rc=$?
[ "${1:-}" != --commit ] || [ $rc = 0 ] || tail -15 "$out/weston.log"
exit $rc
