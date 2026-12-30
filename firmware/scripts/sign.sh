#!/usr/bin/env bash
# GPG Detached-Signature Release Signing Script for xorbit-pi Firmware
# SPDX-License-Identifier: BSD-3-Clause
#
# Creates key-ID-prefixed ASCII-armored detached GPG signatures
# (<16-hex-key-id>-<artifact>.asc) on the host for SHA256SUMS.txt and each .uf2
# firmware image in firmware/dist/, then immediately verifies all signatures and
# digests via ./scripts/verify.sh.
#
# Usage:
#   ./scripts/sign.sh                       # Sign firmware/dist/ with maintainer key
#   ./scripts/sign.sh /path/to/dist         # Sign a specific build output directory
#   ./scripts/sign.sh --key <FPR> [DIR]     # Sign with an alternate 40-hex GPG key

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FIRMWARE_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
MONOREPO_ROOT="$(cd "${FIRMWARE_ROOT}/.." && pwd)"

DEFAULT_GPG_FPR="C87E082401B3B8977AA202FFCFDDDD71FE60D6AB"
DEFAULT_PUBKEY_FILE="${MONOREPO_ROOT}/CFDDDD71FE60D6AB-KEYS.asc"

GPG_KEY="${XORBIT_GPG_KEY:-${DEFAULT_GPG_FPR}}"
PUBKEY_FILE=""
DIST_DIR=""

usage() {
    cat <<EOF
Usage: $0 [OPTIONS] [DIST_DIR]

Create key-ID-prefixed detached ASCII-armored GPG signatures
(<16-hex-key-id>-<artifact>.asc) for SHA256SUMS.txt and all .uf2 firmware
binaries in DIST_DIR, then verify them with ./scripts/verify.sh.

Arguments:
  DIST_DIR              Build output directory containing SHA256SUMS.txt and
                        firmware binaries (Default: ${FIRMWARE_ROOT}/dist).

Options:
  --key <FINGERPRINT>   40-hex OpenPGP primary key fingerprint to sign with
                        (Default: ${DEFAULT_GPG_FPR}).
  --pubkey <FILE>       ASCII-armored public key file for post-sign verification
                        (Default: ${DEFAULT_PUBKEY_FILE} when using default key).
  -h, --help            Show this help message and exit.
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --key)
            if [[ $# -lt 2 || -z "$2" ]]; then
                echo "Error: --key requires a fingerprint argument." >&2
                exit 1
            fi
            GPG_KEY="$2"
            shift 2
            ;;
        --key=*)
            GPG_KEY="${1#*=}"
            shift
            ;;
        --pubkey)
            if [[ $# -lt 2 || -z "$2" ]]; then
                echo "Error: --pubkey requires a file path argument." >&2
                exit 1
            fi
            PUBKEY_FILE="$2"
            shift 2
            ;;
        --pubkey=*)
            PUBKEY_FILE="${1#*=}"
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            echo "Error: Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
        *)
            if [[ -n "${DIST_DIR}" ]]; then
                echo "Error: Unexpected extra argument: $1" >&2
                usage >&2
                exit 1
            fi
            DIST_DIR="$1"
            shift
            ;;
    esac
done

if [[ -z "${DIST_DIR}" ]]; then
    DIST_DIR="${FIRMWARE_ROOT}/dist"
fi

# Normalize fingerprint: strip spaces and uppercase (portable across Bash 3.2+)
GPG_KEY="$(printf '%s' "${GPG_KEY}" | tr -d '[:space:]' | tr '[:lower:]' '[:upper:]')"
if [[ ! "${GPG_KEY}" =~ ^[0-9A-F]{40}$ ]]; then
    echo "Error: Expected a 40-hex-character GPG fingerprint, got: '${GPG_KEY}'" >&2
    exit 1
fi

# Standard 64-bit OpenPGP Long Key ID (trailing 16 hex digits of v4 fingerprint)
KEY_ID="${GPG_KEY:24:16}"

if ! command -v gpg >/dev/null 2>&1; then
    echo "Error: 'gpg' is required to sign artifacts." >&2
    exit 1
fi

if [[ ! -d "${DIST_DIR}" ]]; then
    echo "Error: Build output directory not found: ${DIST_DIR}" >&2
    echo "       Run ./docker/build.sh first." >&2
    exit 1
fi

DIST_DIR="$(cd "${DIST_DIR}" && pwd)"
MANIFEST="${DIST_DIR}/SHA256SUMS.txt"

if [[ ! -f "${MANIFEST}" ]]; then
    echo "Error: Missing ${MANIFEST}. Run ./docker/build.sh first." >&2
    exit 1
fi

# Guard against version drift between git tags, CMakeLists.txt, and built binaries
CMAKE_VERSION="$(sed -n 's/^set(XORBIT_FIRMWARE_VERSION "\([^"]*\)".*/\1/p' "${FIRMWARE_ROOT}/CMakeLists.txt" | head -n 1)"
CMAKE_BETA="$(sed -n 's/^option(XORBIT_BETA_BUILD "[^"]*" \([A-Za-z0-9]*\)).*/\1/p' "${FIRMWARE_ROOT}/CMakeLists.txt" | head -n 1)"
if [[ -z "${CMAKE_VERSION}" ]]; then
    echo "Error: Could not read XORBIT_FIRMWARE_VERSION from ${FIRMWARE_ROOT}/CMakeLists.txt" >&2
    exit 1
fi
EXPECTED_DISPLAY_VERSION="${CMAKE_VERSION}"
if [[ "${CMAKE_BETA}" == "ON" ]]; then
    EXPECTED_DISPLAY_VERSION="${CMAKE_VERSION}-beta"
fi
if git -C "${MONOREPO_ROOT}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    while IFS= read -r head_tag; do
        [[ -z "${head_tag}" ]] && continue
        tag_ver="${head_tag#v}"
        tag_ver="${tag_ver%-beta}"
        if [[ "${tag_ver}" != "${CMAKE_VERSION}" ]]; then
            echo "Error: Git tag '${head_tag}' on HEAD does not match XORBIT_FIRMWARE_VERSION ('${CMAKE_VERSION}') in firmware/CMakeLists.txt!" >&2
            exit 1
        fi
    done < <(git -C "${MONOREPO_ROOT}" tag --points-at HEAD 'v*')
fi

compute_sha256() {
    local file="$1"
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "${file}" | awk '{ print tolower($1) }'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "${file}" | awk '{ print tolower($1) }'
    else
        echo "Error: Neither 'sha256sum' nor 'shasum' is installed." >&2
        return 1
    fi
}

echo "==> Checking SHA256SUMS.txt integrity in ${DIST_DIR} before signing..."
UF2_TARGETS=()
MANIFEST_COUNT=0
while IFS= read -r line || [[ -n "${line}" ]]; do
    [[ -z "${line}" ]] && continue
    if [[ ! "${line}" =~ ^([0-9a-fA-F]{64})\ [\ \*]([A-Za-z0-9._-]+)$ ]]; then
        echo "Error: Malformed or unsafe entry in SHA256SUMS.txt: '${line}'" >&2
        exit 1
    fi
    expected_hash="$(printf '%s' "${BASH_REMATCH[1]}" | tr '[:upper:]' '[:lower:]')"
    artifact_name="${BASH_REMATCH[2]}"
    artifact_path="${DIST_DIR}/${artifact_name}"

    if [[ ! -f "${artifact_path}" ]]; then
        echo "Error: Missing artifact listed in SHA256SUMS.txt: ${artifact_path}" >&2
        exit 1
    fi

    actual_hash="$(compute_sha256 "${artifact_path}")"
    if [[ "${actual_hash}" != "${expected_hash}" ]]; then
        echo "Error: SHA-256 mismatch for ${artifact_name} before signing!" >&2
        echo "       Expected: ${expected_hash}" >&2
        echo "       Actual:   ${actual_hash}" >&2
        exit 1
    fi

    MANIFEST_COUNT=$((MANIFEST_COUNT + 1))
    if [[ "${artifact_name}" == *.uf2 ]]; then
        UF2_TARGETS+=("${artifact_name}")
    elif [[ "${artifact_name}" == *.bin ]]; then
        if ! grep -qaF "${EXPECTED_DISPLAY_VERSION}" "${artifact_path}"; then
            echo "Error: ${artifact_name} does not contain expected version string '${EXPECTED_DISPLAY_VERSION}'!" >&2
            echo "       Rebuild firmware before signing so binary metadata matches firmware/CMakeLists.txt." >&2
            exit 1
        fi
    fi
done < "${MANIFEST}"

if [[ "${MANIFEST_COUNT}" -eq 0 || "${#UF2_TARGETS[@]}" -eq 0 ]]; then
    echo "Error: SHA256SUMS.txt contains no .uf2 targets to sign." >&2
    exit 1
fi

EXPECTED_UF2S=(
    "xorbit_release_lcd114.uf2"
    "xorbit_bench_lcd114.uf2"
    "xorbit_release_lcd13.uf2"
    "xorbit_bench_lcd13.uf2"
)
for req_uf2 in "${EXPECTED_UF2S[@]}"; do
    found=0
    for present_uf2 in "${UF2_TARGETS[@]}"; do
        if [[ "${present_uf2}" == "${req_uf2}" ]]; then
            found=1
            break
        fi
    done
    if [[ "${found}" -eq 0 ]]; then
        echo "Error: Expected firmware image '${req_uf2}' is missing from SHA256SUMS.txt." >&2
        exit 1
    fi
done

if ! gpg --batch --list-secret-keys "${GPG_KEY}" >/dev/null 2>&1; then
    echo "Error: Secret key (or smartcard stub) for ${GPG_KEY} not found in GPG keyring." >&2
    exit 1
fi

CLEAN_PARTIAL_ASC=0
TEMP_PUBKEY=""
cleanup_on_exit() {
    if [[ -n "${TEMP_PUBKEY}" && -f "${TEMP_PUBKEY}" ]]; then
        rm -f "${TEMP_PUBKEY}"
    fi
    if [[ "${CLEAN_PARTIAL_ASC}" -eq 1 ]]; then
        echo "Error: Signing or post-sign verification failed; removing incomplete ${KEY_ID}-*.asc files from ${DIST_DIR}." >&2
        rm -f "${DIST_DIR}/${KEY_ID}-"*.asc
    fi
}
trap cleanup_on_exit EXIT

if [[ -n "${PUBKEY_FILE}" ]]; then
    VERIFY_PUBKEY="${PUBKEY_FILE}"
elif [[ "${GPG_KEY}" == "${DEFAULT_GPG_FPR}" ]]; then
    VERIFY_PUBKEY="${DEFAULT_PUBKEY_FILE}"
else
    TEMP_PUBKEY="$(mktemp)"
    gpg --batch --armor --export "${GPG_KEY}" > "${TEMP_PUBKEY}"
    VERIFY_PUBKEY="${TEMP_PUBKEY}"
fi

if [[ ! -f "${VERIFY_PUBKEY}" ]]; then
    echo "Error: Public key file for post-sign verification not found: ${VERIFY_PUBKEY}" >&2
    exit 1
fi

if [[ -z "${GPG_TTY:-}" ]] && tty -s; then
    GPG_TTY="$(tty)"
    export GPG_TTY
fi

ARTIFACTS_TO_SIGN=("SHA256SUMS.txt" "${UF2_TARGETS[@]}")

echo "==> Signing ${#ARTIFACTS_TO_SIGN[@]} artifact(s) with GPG key ${GPG_KEY} (prefix ${KEY_ID}-)..."
CLEAN_PARTIAL_ASC=1
rm -f "${DIST_DIR}/${KEY_ID}-"*.asc

for artifact in "${ARTIFACTS_TO_SIGN[@]}"; do
    sig_name="${KEY_ID}-${artifact}.asc"
    echo "  -> Signing ${artifact} -> ${sig_name}"
    gpg --armor --detach-sign --yes \
        --digest-algo SHA512 \
        --local-user "${GPG_KEY}" \
        --output "${DIST_DIR}/${sig_name}" \
        "${DIST_DIR}/${artifact}"
done

"${SCRIPT_DIR}/verify.sh" \
    --key "${GPG_KEY}" \
    --pubkey "${VERIFY_PUBKEY}" \
    "${DIST_DIR}"

CLEAN_PARTIAL_ASC=0

echo "==> Signed artifacts written to ${DIST_DIR}/:"
for artifact in "${ARTIFACTS_TO_SIGN[@]}"; do
    echo "    ${KEY_ID}-${artifact}.asc"
done
