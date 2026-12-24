#!/bin/sh
# rootfs.sh <dest> <amd64|arm64>: everything the container image holds, built from the sources in the current folder.
# Runs inside the build stage of packaging/oci/Dockerfile (and in tests/test_oci_image.py on a copy): `make release` cleans the tree it runs in.
set -eu
umask 022
dest=$1
case $2 in
    amd64) arch=x86_64 ;;
    arm64) arch=aarch64 ;;
    *) echo "no Duop for $2" >&2; exit 1 ;;
esac
make --no-print-directory release ARCH="$arch"
# Duop looks for lang/ and layouts/ beside its binary; /tmp holds what an archive or a VFS package unpacks
mkdir -p "$dest/lang" "$dest/layouts" "$dest/tmp"
chmod 1777 "$dest/tmp"
cp duop LICENSE "$dest/"
cp lang/*.lang "$dest/lang/"
cp layouts/*.layout "$dest/layouts/"
