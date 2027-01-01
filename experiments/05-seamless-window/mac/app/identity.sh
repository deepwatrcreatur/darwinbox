#!/bin/zsh
# Local code-signing identity for the R05 producer app, on the reference Mac only.
#   identity.sh create   make it once (idempotent); prints the certificate's SHA-256
#   identity.sh show     print the certificate's SHA-256, or exit 1 if there is none
#   identity.sh sha1     print the certificate's SHA-1, which codesign --sign takes
#   identity.sh delete   delete the keychain, and with it the key and certificate
# WHY: macOS keeps Accessibility and Screen Recording grants per designated
# requirement. With this certificate the requirement is "identifier + this
# certificate", so a rebuilt app keeps its grants; an ad-hoc signature would not.
# SECURITY: the keychain has an empty password so signing needs no secret; the
# key is protected only by this account's file permissions. Anyone who can use
# it can sign code that inherits the app's grants. Delete it when R05 is done.
# Nothing is added to the keychain search list or the trust settings, so
# macOS reports the certificate as not trusted (CSSMERR_TP_NOT_TRUSTED).
# codesign still signs with it when given its SHA-1, and the grants match the
# designated requirement, which names this certificate; trust is not needed.
set -euo pipefail
kc="$HOME/Library/Keychains/darwinbox-signing.keychain-db"
name="darwinbox local signing"

fingerprint() {
  security find-certificate -c "$name" -Z "$kc" 2>/dev/null | awk '/^SHA-256 hash:/ {print $3}'
}
# codesign takes the SHA-1 of the certificate.
sha1() {
  security find-certificate -c "$name" -Z "$kc" 2>/dev/null | awk '/^SHA-1 hash:/ {print $3}'
}

case "${1:-}" in
  show)
    fp=$(fingerprint); [ -n "$fp" ] || { echo "no identity" >&2; exit 1; }; echo "$fp" ;;
  sha1)
    h=$(sha1); [ -n "$h" ] || { echo "no identity" >&2; exit 1; }; echo "$h" ;;
  create)
    if [ -f "$kc" ] && [ -n "$(fingerprint)" ]; then echo "exists $(fingerprint)"; exit 0; fi
    [ ! -e "$kc" ] || { echo "refusing: $kc exists without the certificate; run delete first" >&2; exit 1; }
    umask 077
    tmp=$(mktemp -d /tmp/dbox-identity-XXXXXX)
    trap 'rm -rf "$tmp"' EXIT
    cat >"$tmp/req.cnf" <<CNF
[req]
distinguished_name = dn
prompt = no
x509_extensions = ext
[dn]
CN = $name
[ext]
basicConstraints = critical, CA:false
keyUsage = critical, digitalSignature
extendedKeyUsage = critical, codeSigning
subjectKeyIdentifier = hash
CNF
    /usr/bin/openssl req -x509 -newkey rsa:3072 -nodes -days 3650 -config "$tmp/req.cnf" \
      -keyout "$tmp/key.pem" -out "$tmp/cert.pem" 2>/dev/null
    security create-keychain -p "" "$kc"
    chmod 600 "$kc"
    security set-keychain-settings "$kc"   # no auto-lock, no lock on sleep
    security unlock-keychain -p "" "$kc"
    security import "$tmp/key.pem" -k "$kc" -t priv -T /usr/bin/codesign >/dev/null
    security import "$tmp/cert.pem" -k "$kc" -t cert >/dev/null
    # WHY: without a partition list, codesign would raise a GUI prompt.
    security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "" "$kc" >/dev/null
    echo "created $(fingerprint)" ;;
  delete)
    [ -e "$kc" ] && security delete-keychain "$kc" && echo "deleted" || echo "nothing to delete" ;;
  *) echo "usage: identity.sh create|show|sha1|delete" >&2; exit 2 ;;
esac
