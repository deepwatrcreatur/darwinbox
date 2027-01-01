#!/usr/bin/env bash
# Reproducible R05 tests. No root, no TCP listener, no change to either machine's settings.
#   run.sh                         behaviour tests against the synthetic producer (Linux only)
#   run.sh measure [SIZE...]       copied-frame baseline, synthetic producer
#   run.sh hostile                 malformed input, presenter built with ASan and UBSan
#   run.sh weston                  short presentation smoke test in headless weston
#   run.sh mac [measure SIZE...]   the same tests against a reference Mac; needs DBX_REX_SERVER=<rex host label>
#     DBX_PRODUCER=app             on the Mac, use the installed, signed ~/Applications/DarwinboxProducer.app
#                                  (mac/app/bundle.sh) started by LaunchServices, so its own grants apply
# The local work directory stays in /tmp for inspection. On the Mac, only files created here are removed.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../.." && pwd)
if [ -z "${DBX_IN_SHELL:-}" ]; then
  rev=$(sed -n 's#.*github:NixOS/nixpkgs/\([0-9a-f]\{40\}\).*#\1#p' "$root/flake.nix")
  export DBX_IN_SHELL=1
  exec nix-shell -I "nixpkgs=https://github.com/NixOS/nixpkgs/archive/$rev.tar.gz" \
    -p gcc pkg-config wayland wayland-scanner wayland-protocols wlr-protocols libxkbcommon openssl python3 sway-unwrapped weston wtype wl-clipboard \
    --run "bash $(printf '%q ' "$here/run.sh" "$@")"
fi
umask 077
work=$(mktemp -d /tmp/dbx-XXXXXX)
run="dbox-r05-$(basename "$work" | tr -dc A-Za-z0-9)"
mac= pid= weston= tunnel= rdir=/tmp/$run
app="\$HOME/Applications/DarwinboxProducer.app"
# The producer's command line, for pkill/pgrep. An app producer runs from its bundle.
if [ "${DBX_PRODUCER:-}" = app ]; then pattern="DarwinboxProducer.app/Contents/MacOS/producer serve --dir $rdir"
else pattern="^$rdir/producer serve"; fi
export PYTHONPATH="$here/test" PYTHONDONTWRITEBYTECODE=1

rx() { rex -S "$DBX_REX_SERVER" "$@"; }
rsh() { rx run -s "$run" --focus=false --wait --shell=none -- /bin/zsh -c "$1" >/dev/null; }

cleanup() {
  set +e
  [ -z "$pid" ] || kill "$pid" 2>/dev/null
  [ -z "$weston" ] || kill "$weston" 2>/dev/null
  if [ -n "$mac" ]; then  # ending the producer also ends its fixture
    rsh "pkill -TERM -f \"$pattern\"; sleep 2; pgrep -f \"$pattern|^$rdir/\" | wc -l >$rdir/left"
    rx cp -s "$run" ":$rdir/log" "$work/producer.log"; rx cp -s "$run" ":$rdir/left" "$work/left"
    rsh "rm -f $rdir/{log,left,producer,producer.sock,token} $rdir/mac/{main,Wire,Session,Fixture}.swift $rdir/mac/app/{Info.plist,identity.sh,bundle.sh}; rmdir $rdir/mac/app $rdir/mac $rdir" \
      && echo "remote directory removed" || echo "WARNING: remote directory $rdir not removed"
    rx kill "$run"
    echo "remote processes left: $(tr -d ' ' <"$work/left")"
  fi
  rm -f "$work/token" "$work/p/token" "$work/bad" "$work/htoken"
  [ -f "$work/producer.log" ] && { echo "--- producer log"; cat "$work/producer.log"; }
  echo "work directory: $work"
}
trap cleanup EXIT

mode=${1:-test}
[ "$mode" != hostile ] || export CFLAGS_EXTRA="-fsanitize=address,undefined -fno-sanitize-recover=all" ASAN_OPTIONS=exitcode=99
bash "$here/linux/build.sh" "$work/b"
x=$(pkg-config --variable=pkgdatadir wlr-protocols)/unstable/wlr-virtual-pointer-unstable-v1.xml
wayland-scanner client-header "$x" "$work/b/gen/wlr-virtual-pointer-unstable-v1-client.h"
wayland-scanner private-code "$x" "$work/b/gen/vp.c"
gcc -O1 -Wall -I"$work/b/gen" -o "$work/b/vpointer" "$here/test/vpointer.c" "$work/b/gen/vp.c" $(pkg-config --cflags --libs wayland-client)

if [ "$mode" = mac ]; then : "${DBX_REX_SERVER:?set DBX_REX_SERVER to the rex host label}"; mac=1; shift; mode=${1:-test}; fi
[ $# -eq 0 ] || shift

serve() {  # serve SIZE: start a producer with a fresh token; its socket is reachable at $work/s.sock
  head -c 32 /dev/urandom >"$work/token"
  if [ -n "$mac" ]; then
    rx cp -s "$run" "$work/token" ":$rdir/token"
    local flags="serve --dir $rdir --size $1 --allow-input --allow-clipboard --test-ops --ttl 1800"
    if [ "${DBX_PRODUCER:-}" = app ]; then
      # WHY: started by LaunchServices, the app is its own responsible process.
      rsh "open -n --stdout $rdir/log --stderr $rdir/log $app --args $flags"
    else
      rx run -s "$run" --focus=false --shell=none -- /bin/zsh -c "exec $rdir/producer $flags >>$rdir/log 2>&1" >/dev/null
    fi
    tunnel="rex -S $DBX_REX_SERVER forward new -s $run -L $work/s.sock:$rdir/producer.sock"
    sleep 3
  else
    mkdir -p "$work/p"; rm -f "$work/p/producer.sock"; cp "$work/token" "$work/p/token"
    python3 "$here/test/synthetic_producer.py" --dir "$work/p" --size "$1" 2>>"$work/producer.log" & pid=$!
    ln -sfn "$work/p/producer.sock" "$work/s.sock"
    sleep 1
  fi
}
unserve() {
  if [ -n "$mac" ]; then rsh "pkill -TERM -f \"$pattern\"; sleep 2"
  else kill "$pid"; wait "$pid" 2>/dev/null || true; pid=; fi
}

if [ -n "$mac" ]; then
  rx new "$run" -- /bin/zsh -c "mkdir -m 700 $rdir && exec sleep 7200" >/dev/null; sleep 1
  rx cp -s "$run" -r "$here/mac" ":$rdir/"
  if [ "${DBX_PRODUCER:-}" = app ]; then
    rsh "touch $rdir/log && codesign --verify --strict $app && open -n -W --stdout $rdir/log --stderr $rdir/log $app --args check && grep -q '^RESULT authorized' $rdir/log" \
      || { echo "the installed app is missing, unsigned or lacks a permission; see the producer log"; exit 1; }
  else
    rsh "cd $rdir && swiftc -O -swift-version 5 mac/*.swift -o producer >log 2>&1 && ./producer check >>log 2>&1" \
      || { echo "build or permission check failed; see the producer log"; exit 1; }
  fi
fi
common=(--presenter "$work/b/presenter" --vpointer "$work/b/vpointer" --socket "$work/s.sock" --token "$work/token" --work "$work")
case $mode in
  test) serve 800x560; python3 "$here/test/e2e.py" "${common[@]}" ${mac:+--mac} --tunnel "$tunnel" ;;
  measure)
    [ $# -gt 0 ] || set -- 800x560
    for size in "$@"; do serve "$size"; python3 "$here/test/measure.py" "${common[@]}" --size "$size" ${mac:+--mac} --tunnel "$tunnel"; unserve; done ;;
  hostile) python3 "$here/test/hostile.py" --presenter "$work/b/presenter" --vpointer "$work/b/vpointer" --work "$work" ;;
  weston)
    serve 800x560; mkdir -m 700 "$work/w"; export XDG_RUNTIME_DIR="$work/w" WAYLAND_DISPLAY=dbx-weston
    weston --backend=headless --renderer=gl --width=3840 --height=2160 --refresh-rate=60000 --socket=dbx-weston --no-config --idle-time=0 >"$work/weston.log" 2>&1 & weston=$!
    for _ in $(seq 50); do [ ! -S "$work/w/dbx-weston" ] || break; sleep .1; done
    (sleep 5; echo quit) | "$work/b/presenter" --socket "$work/s.sock" --token "$work/token" --frames "$work/f.csv" | grep -E '"ev":"(ready|connected|add|mapped|exit)"'
    awk -F, 'NR>1 {c[$1] += $16>0; p[$1] += $17>0} END {for (w in c) print "window " w ": " c[w] " committed, " p[w] " with a CLOCK_MONOTONIC presentation time"}' "$work/f.csv" ;;
  *) echo "unknown mode $mode" >&2; exit 2 ;;
esac
