# Pinned Reproducible Build Environment for xorbit-pi Firmware (RP2350)
# SPDX-License-Identifier: BSD-3-Clause

# Pin base image by digest and freeze Apt to the matching Debian snapshot so
# rebuilding this image later installs the exact same compiler and libraries.
FROM debian:bookworm-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e

ENV DEBIAN_FRONTEND=noninteractive
ENV TZ=UTC
ENV LC_ALL=C.UTF-8
ENV LANG=C.UTF-8

# Snapshot timestamp embedded in the pinned debian:bookworm-slim base image
ARG DEBIAN_SNAPSHOT=20261123T000000Z

# Pinned Pico SDK (2.1.1), required submodules, and picotool (2.1.1) by exact
# immutable 40-char commit SHA (never fetched by movable git tags).
ARG PICO_SDK_COMMIT=bddd20f928ce76142793bef434d4f75f4af6e433
ARG TINYUSB_COMMIT=86ad6e56c1700e85f1c5678607a762cfe3aa2f47
ARG MBEDTLS_COMMIT=5a764e5555c64337ed17444410269ff21cb617b1
ARG PICOTOOL_COMMIT=de8ae5ac334e1126993f72a5c67949712fd1e1a4

RUN printf '%s\n' \
        'Types: deb' \
        "URIs: http://snapshot.debian.org/archive/debian/${DEBIAN_SNAPSHOT}" \
        'Suites: bookworm bookworm-updates' \
        'Components: main' \
        'Signed-By: /usr/share/keyrings/debian-archive-keyring.gpg' \
        '' \
        'Types: deb' \
        "URIs: http://snapshot.debian.org/archive/debian-security/${DEBIAN_SNAPSHOT}" \
        'Suites: bookworm-security' \
        'Components: main' \
        'Signed-By: /usr/share/keyrings/debian-archive-keyring.gpg' \
        > /etc/apt/sources.list.d/debian.sources \
    && apt-get -o Acquire::Check-Valid-Until=false -o Acquire::Retries=5 update \
    && apt-get -o Acquire::Check-Valid-Until=false -o Acquire::Retries=5 install -y --no-install-recommends \
        binutils-arm-none-eabi=2.40-2+18+b1 \
        build-essential=12.9 \
        ca-certificates=20250419~deb12u2 \
        cmake=3.25.1-1 \
        gcc-arm-none-eabi=15:12.2.rel1-1 \
        git=1:2.39.5-0+deb12u3 \
        libnewlib-arm-none-eabi=3.3.0-1.3+deb12u1 \
        libstdc++-arm-none-eabi-newlib=15:12.2.rel1-1+23 \
        libusb-1.0-0-dev=2:1.0.26-1 \
        ninja-build=1.11.1-2~deb12u1 \
        pkg-config=1.8.1-1 \
        python3=3.11.2-1+b1 \
    && rm -rf /var/lib/apt/lists/*

# Fetch pico-sdk by exact commit SHA and verify required submodule commits
ENV PICO_SDK_PATH=/opt/pico-sdk
RUN mkdir -p "${PICO_SDK_PATH}" \
    && cd "${PICO_SDK_PATH}" \
    && git init \
    && git remote add origin https://github.com/raspberrypi/pico-sdk.git \
    && git fetch --depth 1 origin "${PICO_SDK_COMMIT}" \
    && git checkout --detach FETCH_HEAD \
    && test "$(git rev-parse HEAD)" = "${PICO_SDK_COMMIT}" \
    && git submodule update --init --depth 1 lib/tinyusb lib/mbedtls \
    && test "$(git -C lib/tinyusb rev-parse HEAD)" = "${TINYUSB_COMMIT}" \
    && test "$(git -C lib/mbedtls rev-parse HEAD)" = "${MBEDTLS_COMMIT}"

# Build and install picotool from exact commit SHA
RUN mkdir -p /tmp/picotool \
    && cd /tmp/picotool \
    && git init \
    && git remote add origin https://github.com/raspberrypi/picotool.git \
    && git fetch --depth 1 origin "${PICOTOOL_COMMIT}" \
    && git checkout --detach FETCH_HEAD \
    && test "$(git rev-parse HEAD)" = "${PICOTOOL_COMMIT}" \
    && cmake -S /tmp/picotool -B /tmp/picotool/build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DPICO_SDK_PATH="${PICO_SDK_PATH}" \
    && cmake --build /tmp/picotool/build \
    && cmake --install /tmp/picotool/build \
    && rm -rf /tmp/picotool

WORKDIR /src
