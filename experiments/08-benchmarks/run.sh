#!/usr/bin/env bash
# Fractional-scaling baselines in a private headless sway. No root; the user's own session is never contacted.
#   run.sh smoke              two short configurations, to check the setup
#   run.sh all [NAME...]      every configuration, or those whose name contains NAME; about 3.5 minutes each
#   run.sh env                sanitized host inventory and an idle GPU sample
#   run.sh merge OWN.csv...   join own rows, R05 rows and unmeasured rows into one table on stdout
# DBX_WARM, DBX_SECONDS and DBX_RUNS override 30 s, 60 s and 3 runs. DBX_KEEP=1 keeps the raw per-frame logs in /tmp.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../.." && pwd)
if [ -z "${DBX_IN_SHELL:-}" ]; then
  rev=$(sed -n 's#.*github:NixOS/nixpkgs/\([0-9a-f]\{40\}\).*#\1#p' "$root/flake.nix")
  export DBX_IN_SHELL=1
  exec nix-shell -I "nixpkgs=https://github.com/NixOS/nixpkgs/archive/$rev.tar.gz" \
    -p gcc pkg-config wayland wayland-scanner wayland-protocols wlr-protocols libGL python3 sway-unwrapped grim \
    --run "bash $(printf '%q ' "$here/run.sh" "$@")"
fi
export PYTHONDONTWRITEBYTECODE=1
mode=${1:-smoke}; [ $# -eq 0 ] || shift
if [ "$mode" = merge ]; then exec python3 "$here/bench.py" merge "$@"; fi
umask 077; work=$(mktemp -d /tmp/dbx08-XXXXXX)
trap '[ -n "${DBX_KEEP:-}" ] && echo "raw logs: $work" >&2 || rm -rf "$work"' EXIT
wp=$(pkg-config --variable=pkgdatadir wayland-protocols); wlr=$(pkg-config --variable=pkgdatadir wlr-protocols)
for x in "$wp"/stable/{xdg-shell/xdg-shell,viewporter/viewporter,presentation-time/presentation-time}.xml \
         "$wp/staging/fractional-scale/fractional-scale-v1.xml" "$wlr/unstable/wlr-virtual-pointer-unstable-v1.xml"; do
  b=$(basename "$x" .xml); wayland-scanner client-header "$x" "$work/$b-client.h"; wayland-scanner private-code "$x" "$work/$b.c"
done
gcc -std=gnu11 -O2 -g -Wall -Wextra -Werror -I"$work" -o "$work/fsbench" "$here/fsbench.c" "$work"/*.c \
  $(pkg-config --cflags --libs wayland-client wayland-egl egl glesv2) -lm
python3 "$here/bench.py" "$mode" --work "$work" "$@"
