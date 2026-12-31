#!/usr/bin/env bash
# build.sh OUTDIR   compile the presenter; works inside `nix develop`
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); out=${1:?output directory}; mkdir -p "$out/gen"
wp=$(pkg-config --variable=pkgdatadir wayland-protocols)
for x in stable/xdg-shell/xdg-shell stable/viewporter/viewporter stable/presentation-time/presentation-time unstable/xdg-decoration/xdg-decoration-unstable-v1; do
  b=$(basename "$x")
  wayland-scanner client-header "$wp/$x.xml" "$out/gen/$b-client.h"; wayland-scanner private-code "$wp/$x.xml" "$out/gen/$b.c"
done
gcc -std=gnu11 -O2 -g -Wall -Wextra -Werror ${CFLAGS_EXTRA:-} -I"$out/gen" -o "$out/presenter" "$here/presenter.c" "$out"/gen/{xdg-shell,viewporter,presentation-time,xdg-decoration-unstable-v1}.c \
  $(pkg-config --cflags --libs wayland-client xkbcommon libcrypto)
