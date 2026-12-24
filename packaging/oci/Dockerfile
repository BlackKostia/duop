# syntax=docker/dockerfile:1
# Duop as a container image: the static binary, its languages and keyboard layouts, an empty /tmp - no shell, no libc, nothing else.
#   docker build -f packaging/oci/Dockerfile -t duop .
#   docker run --rm -it -v "$PWD:/work" duop /work
# The compilers run on amd64 for both targets (arm64 is cross-compiled), so building needs no emulation there.
FROM --platform=linux/amd64 ubuntu:24.04 AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends binutils binutils-aarch64-linux-gnu clang gcc make python3 \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
ARG TARGETARCH=amd64
RUN packaging/oci/rootfs.sh /rootfs "$TARGETARCH"

FROM scratch
LABEL org.opencontainers.image.title="duop" \
      org.opencontainers.image.description="Dual-pane terminal file manager: one static binary without libc" \
      org.opencontainers.image.source="https://github.com/BlackKostia/duop" \
      org.opencontainers.image.licenses="MIT"
COPY --from=build /rootfs/ /
ENTRYPOINT ["/duop"]
