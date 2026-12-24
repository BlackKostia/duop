#!/usr/bin/env bash
# Writes the version and the SHA-256 of the published source archive into packaging/aur/ (PKGBUILD, .SRCINFO) and Formula/duop.rb.
#   scripts/release_checksums.sh            the archive of v$(cat VERSION) on GitHub; the tag has to be published
#   scripts/release_checksums.sh FILE       a local archive instead, for checks
# The files are changed together or not at all.
set -euo pipefail
SRC="${1:+$(realpath -- "$1")}"
cd "$(dirname "$0")/.."
VER="$(tr -d ' \n' < VERSION)"
URL="https://github.com/BlackKostia/duop/archive/refs/tags/v$VER.tar.gz"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
if [[ -n "$SRC" ]]; then
    cp -- "$SRC" "$TMP/src.tar.gz"
else
    curl -fsSL --retry 3 -o "$TMP/src.tar.gz" "$URL" || { echo "No archive for v$VER: is the tag published?" >&2; exit 1; }
fi
# the archive has to be of this very version, not an error page or an older tag
tar -xzOf "$TMP/src.tar.gz" "duop-$VER/VERSION" 2>/dev/null | tr -d ' \n' | grep -qxF "$VER" || { echo "The archive is not Duop $VER." >&2; exit 1; }
SUM="$(sha256sum < "$TMP/src.tar.gz" | cut -d' ' -f1)"
sed -e "s/^pkgver=.*/pkgver=$VER/" -e "s/^pkgrel=.*/pkgrel=1/" -e "s/^sha256sums=.*/sha256sums=('$SUM')/" packaging/aur/PKGBUILD > "$TMP/PKGBUILD"
sed -e "s|^  url \".*|  url \"$URL\"|" -e "s/^  sha256 \".*/  sha256 \"$SUM\"/" Formula/duop.rb > "$TMP/duop.rb"
OLD="$(sed -n 's/^\tpkgver = //p' packaging/aur/.SRCINFO)"
sed -e "s/^\tpkgrel = .*/\tpkgrel = 1/" -e "/^\t\(pkgver\|source\) = /s/${OLD//./\\.}/$VER/g" -e "s/^\tsha256sums = .*/\tsha256sums = $SUM/" \
    packaging/aur/.SRCINFO > "$TMP/SRCINFO"
grep -qF "$SUM" "$TMP/SRCINFO" && grep -qF "$SUM" "$TMP/PKGBUILD" && grep -qF "$SUM" "$TMP/duop.rb" || { echo "A file has no line for the sum." >&2; exit 1; }
cat "$TMP/PKGBUILD" > packaging/aur/PKGBUILD
cat "$TMP/SRCINFO" > packaging/aur/.SRCINFO
cat "$TMP/duop.rb" > Formula/duop.rb
echo "v$VER $SUM"
