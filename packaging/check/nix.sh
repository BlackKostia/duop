#!/bin/sh
# In a clean Nix container, the repository read-only in /src: build the flake of this tree and run it.
#   docker run --rm -v "$PWD:/src:ro" nixos/nix sh /src/packaging/check/nix.sh
set -eu
work="$(mktemp -d)"
tar -C /src --exclude=./.git --exclude='./build*' --exclude=./dist -cf - . | tar -C "$work" -xf -
nix --extra-experimental-features 'nix-command flakes' build "path:$work" -L -o "$work/result"
"$work/result/bin/duop" --version | grep -F "v$(tr -d ' \n' < /src/VERSION)"
[ -s "$work/result/share/duop/lang/uk.lang" ]
echo "NIX OK"
