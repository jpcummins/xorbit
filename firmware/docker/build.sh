#!/usr/bin/env bash
# Deterministic Docker Build Script for xorbit-pi Firmware (RP2350)
# SPDX-License-Identifier: BSD-3-Clause
#
# Usage:
#   ./docker/build.sh                          # Build Docker image (if needed), run host tests, build RP2350 UF2s
#   ./docker/build.sh --verify                 # Run a second clean build locally to check build determinism
#   ./docker/build.sh --compare <MANIFEST|DIR> # Compare local build hashes against a published release SHA256SUMS.txt
#   ./docker/build.sh --sign                   # Also GPG-sign SHA256SUMS.txt and .uf2 binaries on the host
#   ./docker/build.sh --verify --sign          # Check local determinism first, then GPG-sign artifacts

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

IMAGE_NAME="xorbit-pi-builder:2.1.1-20261123"
OUT_DIR="${REPO_ROOT}/dist"

# Deterministic timestamp: use HEAD commit timestamp if in a git repo, else fixed epoch
if git -C "${REPO_ROOT}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "${REPO_ROOT}" log -1 --format=%ct)}"
else
    SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-1735689600}"
fi

# Source revision recorded in the RNG verification reports
SOURCE_REVISION="unknown"
if git -C "${REPO_ROOT}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    SOURCE_REVISION="$(git -C "${REPO_ROOT}" rev-parse HEAD)"
    if [[ -n "$(git -C "${REPO_ROOT}" status --porcelain -- "${REPO_ROOT}")" ]]; then
        SOURCE_REVISION="${SOURCE_REVISION} (plus uncommitted changes)"
    fi
fi

# Guard against release tag / firmware version drift (e.g. tagging v0.3.0 while
# CMakeLists.txt still declares an older XORBIT_FIRMWARE_VERSION).
CMAKE_VERSION="$(sed -n 's/^set(XORBIT_FIRMWARE_VERSION "\([^"]*\)".*/\1/p' "${REPO_ROOT}/CMakeLists.txt" | head -n 1)"
if [[ -z "${CMAKE_VERSION}" ]]; then
    echo "Error: Could not read XORBIT_FIRMWARE_VERSION from ${REPO_ROOT}/CMakeLists.txt" >&2
    exit 1
fi
if git -C "${REPO_ROOT}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    while IFS= read -r head_tag; do
        [[ -z "${head_tag}" ]] && continue
        tag_ver="${head_tag#v}"
        tag_ver="${tag_ver%-beta}"
        if [[ "${tag_ver}" != "${CMAKE_VERSION}" ]]; then
            echo "Error: Git tag '${head_tag}' on HEAD does not match XORBIT_FIRMWARE_VERSION ('${CMAKE_VERSION}') in firmware/CMakeLists.txt!" >&2
            echo "       Update XORBIT_FIRMWARE_VERSION in firmware/CMakeLists.txt before building a tagged release." >&2
            exit 1
        fi
    done < <(git -C "${REPO_ROOT}" tag --points-at HEAD 'v*')
fi

VERIFY_REPRO=0
SIGN_ARTIFACTS=0
GPG_KEY_ARG=""
COMPARE_TARGET=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --verify)
            VERIFY_REPRO=1
            shift
            ;;
        --compare)
            if [[ $# -lt 2 || -z "$2" ]]; then
                echo "Error: --compare requires a SHA256SUMS.txt file or release directory" >&2
                exit 1
            fi
            COMPARE_TARGET="$2"
            shift 2
            ;;
        --compare=*)
            COMPARE_TARGET="${1#*=}"
            if [[ -z "${COMPARE_TARGET}" ]]; then
                echo "Error: --compare requires a non-empty path" >&2
                exit 1
            fi
            shift
            ;;
        --sign)
            SIGN_ARTIFACTS=1
            shift
            ;;
        --gpg-key)
            if [[ $# -lt 2 || -z "$2" ]]; then
                echo "Error: --gpg-key requires a fingerprint argument" >&2
                exit 1
            fi
            GPG_KEY_ARG="$2"
            shift 2
            ;;
        --gpg-key=*)
            GPG_KEY_ARG="${1#*=}"
            if [[ -z "${GPG_KEY_ARG}" ]]; then
                echo "Error: --gpg-key requires a non-empty fingerprint" >&2
                exit 1
            fi
            shift
            ;;
        -h|--help)
            echo "Usage: $0 [--verify] [--compare <SHA256SUMS.txt|DIR>] [--sign] [--gpg-key <FINGERPRINT>]"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 1
            ;;
    esac
done

COMPARE_MANIFEST=""
if [[ -n "${COMPARE_TARGET}" ]]; then
    if [[ -d "${COMPARE_TARGET}" ]]; then
        COMPARE_MANIFEST="${COMPARE_TARGET}/SHA256SUMS.txt"
    else
        COMPARE_MANIFEST="${COMPARE_TARGET}"
    fi
    if [[ ! -f "${COMPARE_MANIFEST}" ]]; then
        echo "Error: Release manifest not found: ${COMPARE_MANIFEST}" >&2
        exit 1
    fi
fi

echo "==> Building Docker builder image (${IMAGE_NAME})..."
docker build -t "${IMAGE_NAME}" -f "${SCRIPT_DIR}/Dockerfile" "${REPO_ROOT}"

run_build() {
    local target_out="$1"
    mkdir -p "${target_out}"
    # Remove stale signatures, hashes, and reports first so a failed check never
    # leaves an old manifest beside new binaries.
    rm -f "${target_out}"/*.asc "${target_out}/SHA256SUMS.txt" "${target_out}"/RNG_REPORT_*.md
    docker run --rm \
        -u "$(id -u):$(id -g)" \
        -e "SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH}" \
        -e "SOURCE_REVISION=${SOURCE_REVISION}" \
        -e "PYTHONDONTWRITEBYTECODE=1" \
        -e "TZ=UTC" \
        -e "LC_ALL=C.UTF-8" \
        -v "${REPO_ROOT}:/src:ro" \
        -v "${target_out}:/out" \
        "${IMAGE_NAME}" \
        bash -c '
            set -euo pipefail
            mkdir -p /tmp/build-host /tmp/build-pico

            echo "==> [Container] Building & running host unit tests (ASan + UBSan)..."
            cmake -S /src -B /tmp/build-host -G Ninja \
                -DXORBIT_BUILD_HOST_TESTS=ON \
                -DXORBIT_ENABLE_SANITIZERS=ON \
                -DCMAKE_BUILD_TYPE=Debug
            cmake --build /tmp/build-host
            ctest --test-dir /tmp/build-host --output-on-failure

            echo "==> [Container] Testing the RNG and UF2 verifiers (non-flashable fixtures)..."
            python3 /src/tests/verifier/test_verify_rng.py

            echo "==> [Container] Building RP2350 firmware (lcd114 & lcd13: release + bench)..."
            cmake -S /src -B /tmp/build-pico -G Ninja \
                -DCMAKE_BUILD_TYPE=Release \
                -DPICO_BOARD=pico2 \
                -DPICO_PLATFORM=rp2350-arm-s
            TARGETS=(
                xorbit_release_lcd114
                xorbit_bench_lcd114
                xorbit_release_lcd13
                xorbit_bench_lcd13
            )
            cmake --build /tmp/build-pico --target "${TARGETS[@]}"

            echo "==> [Container] Verifying ELF fault-wipe vectors, .secret_bss startup clear, SRAM W^X, and release RNG providers..."
            python3 /src/scripts/verify_elf.py /tmp/build-pico "${TARGETS[@]}"

            for tgt in "${TARGETS[@]}"; do
                cp "/tmp/build-pico/${tgt}.elf" "/out/${tgt}.elf"
                cp "/tmp/build-pico/${tgt}.uf2" "/out/${tgt}.uf2"
                cp "/tmp/build-pico/${tgt}.bin" "/out/${tgt}.bin"
            done

            echo "==> [Container] Verifying UF2 flash payloads against the verified ELFs..."
            python3 /src/scripts/verify_uf2.py \
                --elf-dir /tmp/build-pico --uf2-dir /out --report-dir /out \
                --revision "${SOURCE_REVISION}" \
                --host-tests passed --verifier-tests passed \
                "${TARGETS[@]}"

            cd /out
            sha256sum \
                xorbit_release_lcd114.uf2 xorbit_release_lcd114.elf xorbit_release_lcd114.bin \
                xorbit_bench_lcd114.uf2   xorbit_bench_lcd114.elf   xorbit_bench_lcd114.bin \
                xorbit_release_lcd13.uf2  xorbit_release_lcd13.elf  xorbit_release_lcd13.bin \
                xorbit_bench_lcd13.uf2    xorbit_bench_lcd13.elf    xorbit_bench_lcd13.bin \
                > SHA256SUMS.txt
            cat SHA256SUMS.txt
        '
}

echo "==> Running deterministic build (SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH})..."
run_build "${OUT_DIR}"

if [[ "${VERIFY_REPRO}" -eq 1 ]]; then
    echo "==> Checking local build determinism with a second clean container build..."
    VERIFY_DIR="$(mktemp -d)"
    trap 'rm -rf "${VERIFY_DIR}"' EXIT
    run_build "${VERIFY_DIR}"

    if diff -u "${OUT_DIR}/SHA256SUMS.txt" "${VERIFY_DIR}/SHA256SUMS.txt"; then
        echo "==> LOCAL DETERMINISM CHECK PASSED: Both clean builds are bit-for-bit identical!"
        echo "    (To verify a published release, compare against its signed SHA256SUMS.txt with --compare.)"
    else
        echo "==> LOCAL DETERMINISM CHECK FAILED: Output hashes differ!" >&2
        exit 1
    fi
fi

if [[ -n "${COMPARE_MANIFEST}" ]]; then
    echo "==> Comparing local build against release manifest: ${COMPARE_MANIFEST}"
    COMPARE_COUNT=0
    COMPARE_FAIL=0
    while IFS= read -r line || [[ -n "${line}" ]]; do
        [[ -z "${line}" ]] && continue
        if [[ ! "${line}" =~ ^([0-9a-fA-F]{64})\ [\ \*]([A-Za-z0-9._-]+)$ ]]; then
            echo "Error: Malformed entry in ${COMPARE_MANIFEST}: '${line}'" >&2
            exit 1
        fi
        rel_hash="$(printf '%s' "${BASH_REMATCH[1]}" | tr '[:upper:]' '[:lower:]')"
        rel_name="${BASH_REMATCH[2]}"
        local_line="$(awk -v n="${rel_name}" '$2 == n { print tolower($1) }' "${OUT_DIR}/SHA256SUMS.txt")"
        if [[ -z "${local_line}" ]]; then
            echo "  [FAIL] ${rel_name}: missing from local build ${OUT_DIR}/SHA256SUMS.txt" >&2
            COMPARE_FAIL=1
        elif [[ "${local_line}" != "${rel_hash}" ]]; then
            echo "  [FAIL] ${rel_name}: SHA-256 mismatch!" >&2
            echo "         Release: ${rel_hash}" >&2
            echo "         Local:   ${local_line}" >&2
            COMPARE_FAIL=1
        else
            echo "  [OK]   ${rel_name} (${local_line})"
        fi
        COMPARE_COUNT=$((COMPARE_COUNT + 1))
    done < "${COMPARE_MANIFEST}"

    if [[ "${COMPARE_COUNT}" -eq 0 ]]; then
        echo "Error: Release manifest is empty: ${COMPARE_MANIFEST}" >&2
        exit 1
    fi
    if [[ "${COMPARE_FAIL}" -ne 0 ]]; then
        echo "==> RELEASE COMPARISON FAILED: Local build does not match ${COMPARE_MANIFEST}!" >&2
        exit 1
    fi
    echo "==> RELEASE COMPARISON PASSED: All ${COMPARE_COUNT} file(s) in ${COMPARE_MANIFEST} match your local build!"
fi

if [[ "${SIGN_ARTIFACTS}" -eq 1 ]]; then
    SIGN_CMD=("${REPO_ROOT}/scripts/sign.sh")
    if [[ -n "${GPG_KEY_ARG}" ]]; then
        SIGN_CMD+=(--key "${GPG_KEY_ARG}")
    fi
    SIGN_CMD+=("${OUT_DIR}")
    "${SIGN_CMD[@]}"
fi

echo "==> Done! Artifacts written to ${OUT_DIR}/"
