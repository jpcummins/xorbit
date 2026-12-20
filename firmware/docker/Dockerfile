# Pinned Reproducible Build Environment for Xorbit-Pi Firmware (RP2350)
# SPDX-License-Identifier: BSD-3-Clause

# Pin base image by digest for reproducible builds across time
FROM debian:bookworm-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e

ENV DEBIAN_FRONTEND=noninteractive
ENV TZ=UTC
ENV LC_ALL=C.UTF-8
ENV LANG=C.UTF-8

# Pinned Pico SDK and picotool releases (full RP2350 support)
ARG PICO_SDK_VERSION=2.1.1
ARG PICOTOOL_VERSION=2.1.1

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        cmake \
        gcc-arm-none-eabi \
        git \
        libnewlib-arm-none-eabi \
        libstdc++-arm-none-eabi-newlib \
        libusb-1.0-0-dev \
        ninja-build \
        pkg-config \
        python3 \
    && rm -rf /var/lib/apt/lists/*

# Clone pinned pico-sdk with only the required submodules (tinyusb for pico-bench, mbedtls for picotool)
ENV PICO_SDK_PATH=/opt/pico-sdk
RUN git clone --depth 1 --branch "${PICO_SDK_VERSION}" https://github.com/raspberrypi/pico-sdk.git "${PICO_SDK_PATH}" \
    && cd "${PICO_SDK_PATH}" \
    && git submodule update --init --depth 1 lib/tinyusb lib/mbedtls

# Build and install pinned picotool (required by pico-sdk 2.x for RP2350 UF2 generation & signing)
RUN git clone --depth 1 --branch "${PICOTOOL_VERSION}" https://github.com/raspberrypi/picotool.git /tmp/picotool \
    && cmake -S /tmp/picotool -B /tmp/picotool/build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DPICO_SDK_PATH="${PICO_SDK_PATH}" \
    && cmake --build /tmp/picotool/build \
    && cmake --install /tmp/picotool/build \
    && rm -rf /tmp/picotool

WORKDIR /src
