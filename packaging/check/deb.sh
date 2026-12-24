#!/usr/bin/env bash
# In a clean Debian or Ubuntu container, the repository read-only in /src: build the .deb, install it, run it, remove it.
#   docker run --rm -v "$PWD:/src:ro" debian:13-slim bash /src/packaging/check/deb.sh
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
APT=(apt-get -qq -o APT::Sandbox::User=root)
"${APT[@]}" update
"${APT[@]}" install -y --no-install-recommends binutils gcc make python3 >/dev/null
work="$(mktemp -d)"
tar -C /src --exclude=./.git --exclude='./build*' --exclude=./dist -cf - . | tar -C "$work" -xf -
cd "$work"
bash packaging/deb/build-deb.sh >/dev/null
deb="$(echo build/deb/duop_*.deb)"
"${APT[@]}" purge -y --auto-remove binutils gcc make python3 >/dev/null
dpkg -i "$deb"
cd /
duop --version | grep -F "v$(tr -d ' \n' < /src/VERSION)"
duop --check-config
for d in layouts lang; do diff -r "/src/$d" "/usr/share/duop/$d"; done
dpkg --verify duop
dpkg -r duop >/dev/null
[ ! -e /usr/bin/duop ] && [ ! -e /usr/share/duop ]
echo "DEB OK"
