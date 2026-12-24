#!/usr/bin/env bash
# In a clean Arch container, the repository read-only in /src: build the package of this tree with packaging/aur/PKGBUILD and run it.
#   docker run --rm -v "$PWD:/src:ro" archlinux:base-devel bash /src/packaging/check/arch.sh
# PUBLISHED=1 builds the archive that PKGBUILD names on GitHub, with its sum, instead of this tree.
set -euo pipefail
if [[ $EUID == 0 ]]; then                       # makepkg does not run as root
    pacman -Sy --noconfirm --needed python >/dev/null
    useradd -m builder
    su builder -c "PUBLISHED=${PUBLISHED:-0} bash $0"
    pacman -U --noconfirm /home/builder/work/pkg/duop-[0-9]*.pkg.tar.zst
    duop --version
    pacman -Qk duop                             # not -Qkk: the image leaves /usr/share/doc out (NoExtract)
    exit
fi
rm -rf ~/work
mkdir -p ~/work/pkg
cd ~/work
if [[ "${PUBLISHED:-0}" == 1 ]]; then
    cp /src/packaging/aur/PKGBUILD pkg/
    srcinfo=/src/packaging/aur/.SRCINFO
else
    ver="$(tr -d ' \n' < /src/VERSION)"
    tar -C /src --exclude=./.git --exclude='./build*' --exclude=./dist --transform "s,^\.,duop-$ver," -czf "duop-$ver.tar.gz" .
    tar -xzf "duop-$ver.tar.gz"
    "duop-$ver/scripts/release_checksums.sh" "duop-$ver.tar.gz"
    cp "duop-$ver/packaging/aur/PKGBUILD" "duop-$ver.tar.gz" pkg/
    srcinfo="$PWD/duop-$ver/packaging/aur/.SRCINFO"
fi
cd pkg
makepkg --printsrcinfo | diff - "$srcinfo"
makepkg --noconfirm >make.log 2>&1 || { tail -40 make.log; exit 1; }
want="$(. ./PKGBUILD && echo "$pkgver")"
mkdir ../root
bsdtar -xf duop-[0-9]*.pkg.tar.zst -C ../root
../root/usr/bin/duop --version | grep -F "v$want"
[ -s ../root/usr/share/duop/lang/uk.lang ] && [ -s ../root/usr/share/licenses/duop/LICENSE ]
echo "ARCH OK"
