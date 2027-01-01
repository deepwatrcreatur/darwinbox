#!/bin/zsh
# Build DarwinboxProducer.app from ../*.swift, sign it with identity.sh's
# certificate, install it at ~/Applications/DarwinboxProducer.app and run its
# permission check the way LaunchServices starts it. Run on the reference Mac.
# WHY: an app that LaunchServices starts is its own "responsible process", so
# macOS asks about (and records) permissions for it, not for the Rex server or
# terminal that started the script. A producer started by exec from a shell
# inherits that shell's permissions instead.
set -euo pipefail
here=${0:A:h}
kc="$HOME/Library/Keychains/darwinbox-signing.keychain-db"
id=io.github.deepwatrcreatur.darwinbox.producer
dest="$HOME/Applications/DarwinboxProducer.app"

cert=$(zsh "$here/identity.sh" sha1) || { echo "no signing identity; run identity.sh create first" >&2; exit 1; }
security unlock-keychain -p "" "$kc"
umask 077
tmp=$(mktemp -d /tmp/dbox-bundle-XXXXXX)

# GOTCHA: codesign finds an identity only in a keychain on the user's search
# list, even with --keychain. Add ours just for the signing step, and put the
# list back exactly (zsh array: one element per keychain path) on every exit.
searchlist() { security list-keychains -d user | sed -e 's/^[[:space:]]*"//' -e 's/"[[:space:]]*$//'; }
orig=("${(@f)$(searchlist)}")
for k in "${orig[@]}"; do
  [ -f "$k" ] || { echo "refusing: cannot read the keychain search list cleanly (got '$k')" >&2; rm -rf "$tmp"; exit 1; }
done
restore() {
  security list-keychains -d user -s "${orig[@]}"
  if [ "$(searchlist)" != "${(F)orig}" ]; then
    echo "WARNING: keychain search list not restored; it should be:" >&2
    printf '  %s\n' "${orig[@]}" >&2
  fi
}
cleanup() { restore; rm -rf "$tmp"; }
trap cleanup EXIT INT TERM
app="$tmp/DarwinboxProducer.app"
mkdir -p "$app/Contents/MacOS"
cp "$here/Info.plist" "$app/Contents/Info.plist"
swiftc -O -swift-version 5 "$here"/../*.swift -o "$app/Contents/MacOS/producer"
# The hardened runtime needs no exceptions: the producer loads no plug-ins
# and sends no Apple Events.
security list-keychains -d user -s "${orig[@]}" "$kc"
codesign --force --options runtime --timestamp=none --identifier "$id" \
  --keychain "$kc" --sign "$cert" "$app"
restore
codesign --verify --strict "$app"

mkdir -p "$HOME/Applications"
rm -rf "$dest.new"
ditto "$app" "$dest.new"
rm -rf "$dest"
mv "$dest.new" "$dest"
codesign --verify --strict "$dest"
echo "installed $dest"
echo "designated requirement: $(codesign -d -r - "$dest" 2>&1 | sed -n 's/^designated => //p')"
echo "executable sha256: $(shasum -a 256 "$dest/Contents/MacOS/producer" | cut -d' ' -f1)"

# -n: a new instance; -W: wait for it. Its output comes back through files.
out="$tmp/check.out"; : >"$out"
open -n -W --stdout "$out" --stderr "$out" "$dest" --args check || true
cat "$out"
