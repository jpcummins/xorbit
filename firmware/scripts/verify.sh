#!/usr/bin/env bash
# Verify GPG Detached Signatures and SHA-256 Digests for xorbit-pi Firmware
# SPDX-License-Identifier: BSD-3-Clause
#
# Verifies firmware release artifacts (<16-hex-key-id>-<artifact>.asc) in an
# isolated temporary GPG keyring pinned exclusively to CFDDDD71FE60D6AB-KEYS.asc
# and the expected 40-hex primary key fingerprint (never trusting arbitrary keys
# in ~/.gnupg and never modifying ~/.gnupg).
#
# Usage:
#   ./scripts/verify.sh                             # Strictly verify firmware/dist/
#   ./scripts/verify.sh /path/to/release-dir        # Strictly verify a release directory
#   ./scripts/verify.sh --ignore-missing /path/dir  # Verify partial download folder with SHA256SUMS.txt
#   ./scripts/verify.sh /path/to/firmware.uf2       # Verify a single .uf2 + <KEY_ID>-*.uf2.asc

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FIRMWARE_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
MONOREPO_ROOT="$(cd "${FIRMWARE_ROOT}/.." && pwd)"

DEFAULT_GPG_FPR="C87E082401B3B8977AA202FFCFDDDD71FE60D6AB"
DEFAULT_PUBKEY_FILE="${MONOREPO_ROOT}/CFDDDD71FE60D6AB-KEYS.asc"

EXPECTED_FPR="${XORBIT_GPG_KEY:-${DEFAULT_GPG_FPR}}"
PUBKEY_FILE="${DEFAULT_PUBKEY_FILE}"
IGNORE_MISSING=0
TARGET=""

usage() {
    cat <<EOF
Usage: $0 [OPTIONS] [TARGET_DIR_OR_FILE]

Verify xorbit-pi key-ID-prefixed GPG detached signatures (<KEY_ID>-<file>.asc)
and SHA-256 checksums against an isolated keyring pinned to the maintainer's
full 40-hex GPG primary fingerprint.

Arguments:
  TARGET_DIR_OR_FILE    Directory containing SHA256SUMS.txt,
                        <KEY_ID>-SHA256SUMS.txt.asc, and binaries, or a single
                        artifact with a matching <KEY_ID>-<file>.asc signature.
                        (Default: ${FIRMWARE_ROOT}/dist)

Options:
  --ignore-missing      In directory mode, allow a subset of files listed in
                        SHA256SUMS.txt (every present file and .uf2 signature is
                        still strictly verified).
  --key <FINGERPRINT>   Expected 40-hex OpenPGP primary key fingerprint
                        (Default: ${DEFAULT_GPG_FPR}).
  --pubkey <FILE>       ASCII-armored public key file to import
                        (Default: ${DEFAULT_PUBKEY_FILE}).
  -h, --help            Show this help message and exit.
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --ignore-missing)
            IGNORE_MISSING=1
            shift
            ;;
        --key)
            if [[ $# -lt 2 || -z "$2" ]]; then
                echo "Error: --key requires a fingerprint argument." >&2
                exit 1
            fi
            EXPECTED_FPR="$2"
            shift 2
            ;;
        --key=*)
            EXPECTED_FPR="${1#*=}"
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
            if [[ -n "${TARGET}" ]]; then
                echo "Error: Unexpected extra argument: $1" >&2
                usage >&2
                exit 1
            fi
            TARGET="$1"
            shift
            ;;
    esac
done

if [[ -z "${TARGET}" ]]; then
    TARGET="${FIRMWARE_ROOT}/dist"
fi

# Normalize fingerprint: strip spaces and uppercase (portable across Bash 3.2+)
EXPECTED_FPR="$(printf '%s' "${EXPECTED_FPR}" | tr -d '[:space:]' | tr '[:lower:]' '[:upper:]')"
if [[ ! "${EXPECTED_FPR}" =~ ^[0-9A-F]{40}$ ]]; then
    echo "Error: Expected a 40-hex-character GPG fingerprint, got: '${EXPECTED_FPR}'" >&2
    exit 1
fi

# Standard 64-bit OpenPGP Long Key ID (trailing 16 hex digits of v4 fingerprint)
KEY_ID="${EXPECTED_FPR:24:16}"

sig_path_for() {
    local artifact_path="$1"
    local dir_name base_name
    dir_name="$(dirname "${artifact_path}")"
    base_name="$(basename "${artifact_path}")"
    printf '%s/%s-%s.asc\n' "${dir_name}" "${KEY_ID}" "${base_name}"
}

if ! command -v gpg >/dev/null 2>&1; then
    echo "Error: 'gpg' is required for signature verification." >&2
    exit 1
fi

if [[ ! -f "${PUBKEY_FILE}" ]]; then
    echo "Error: Public key file not found: ${PUBKEY_FILE}" >&2
    exit 1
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

# Create isolated ephemeral GNUPGHOME so user's ~/.gnupg is neither trusted nor modified
TMP_GNUPGHOME="$(mktemp -d)"
chmod 700 "${TMP_GNUPGHOME}"
cleanup() {
    if command -v gpgconf >/dev/null 2>&1; then
        gpgconf --homedir "${TMP_GNUPGHOME}" --kill all >/dev/null 2>&1 || true
    fi
    rm -rf "${TMP_GNUPGHOME}"
}
trap cleanup EXIT

gpg --homedir "${TMP_GNUPGHOME}" --batch --quiet --import "${PUBKEY_FILE}"

IMPORTED_PRIMARY_FPRS="$(
    gpg --homedir "${TMP_GNUPGHOME}" --batch --with-colons --list-keys |
    awk -F: '
        $1 == "pub" { want_fpr = 1; next }
        $1 == "sub" { want_fpr = 0; next }
        want_fpr && $1 == "fpr" { print toupper($10); want_fpr = 0 }
    '
)"

if [[ "${IMPORTED_PRIMARY_FPRS}" != "${EXPECTED_FPR}" ]]; then
    echo "Error: Public key file ${PUBKEY_FILE} did not import strictly primary fingerprint ${EXPECTED_FPR}." >&2
    echo "       Imported primary fingerprint(s): ${IMPORTED_PRIMARY_FPRS:-<none>}" >&2
    exit 1
fi

# Pin ultimate ownertrust strictly to EXPECTED_FPR inside the isolated temporary keyring
printf '%s:6:\n' "${EXPECTED_FPR}" | \
    gpg --homedir "${TMP_GNUPGHOME}" --batch --quiet --import-ownertrust

verify_detached_sig() {
    local data_file="$1"
    local sig_file="$2"
    local status_file="${TMP_GNUPGHOME}/verify.status"

    if [[ ! -f "${data_file}" ]]; then
        echo "Error: Missing artifact: ${data_file}" >&2
        return 1
    fi
    if [[ ! -f "${sig_file}" ]]; then
        echo "Error: Missing detached GPG signature: ${sig_file}" >&2
        return 1
    fi

    rm -f "${status_file}"
    if ! gpg --homedir "${TMP_GNUPGHOME}" \
        --batch \
        --status-file "${status_file}" \
        --verify "${sig_file}" "${data_file}" >/dev/null 2>&1; then
        echo "Error: GPG signature verification failed for ${data_file}" >&2
        gpg --homedir "${TMP_GNUPGHOME}" --batch --verify "${sig_file}" "${data_file}" >&2 || true
        return 1
    fi

    # Require strictly one signature (NEWSIG == 1), zero error/expiry/revocation
    # tokens, and VALIDSIG whose primary key fingerprint ($12) matches EXPECTED_FPR.
    if ! awk -v fpr="${EXPECTED_FPR}" '
        $1 == "[GNUPG:]" {
            if ($2 == "NEWSIG") {
                newsig++
            } else if ($2 == "BADSIG" || $2 == "ERRSIG" || $2 == "EXPSIG" ||
                       $2 == "EXPKEYSIG" || $2 == "REVKEYSIG" || $2 == "NODATA") {
                bad++
            } else if ($2 == "VALIDSIG" && toupper($12) == fpr) {
                valid++
            }
        }
        END {
            exit((newsig == 1 && bad == 0 && valid == 1) ? 0 : 1)
        }
    ' "${status_file}"; then
        echo "Error: Signature in ${sig_file} was not made by primary key ${EXPECTED_FPR}" >&2
        return 1
    fi

    echo "  [OK] GPG signature: $(basename "${sig_file}") -> $(basename "${data_file}") (${EXPECTED_FPR})"
}

parse_and_check_manifest_line() {
    local line="$1"
    if [[ ! "${line}" =~ ^([0-9a-fA-F]{64})\ [\ \*]([A-Za-z0-9._-]+)$ ]]; then
        echo "Error: Malformed or unsafe entry in SHA256SUMS.txt: '${line}'" >&2
        return 1
    fi
    PARSED_HASH="$(printf '%s' "${BASH_REMATCH[1]}" | tr '[:upper:]' '[:lower:]')"
    PARSED_NAME="${BASH_REMATCH[2]}"
}

# ==============================================================================
# Mode 1: Single-file verification
# ==============================================================================
if [[ -f "${TARGET}" ]]; then
    if [[ "${TARGET}" == *.asc ]]; then
        target_dir_hint="$(dirname "${TARGET}")"
        target_base_hint="$(basename "${TARGET}" .asc)"
        target_base_hint="${target_base_hint#"${KEY_ID}-"}"
        echo "Error: Pass the artifact file to verify (e.g. '${target_dir_hint}/${target_base_hint}'), not the .asc signature file." >&2
        exit 1
    fi

    echo "==> Verifying single artifact: ${TARGET}"
    TARGET_SIG="$(sig_path_for "${TARGET}")"
    verify_detached_sig "${TARGET}" "${TARGET_SIG}"

    TARGET_DIR="$(cd "$(dirname "${TARGET}")" && pwd)"
    TARGET_BASE="$(basename "${TARGET}")"
    MANIFEST="${TARGET_DIR}/SHA256SUMS.txt"
    MANIFEST_SIG="$(sig_path_for "${MANIFEST}")"

    if [[ "${TARGET_BASE}" != "SHA256SUMS.txt" && -f "${MANIFEST}" && -f "${MANIFEST_SIG}" ]]; then
        verify_detached_sig "${MANIFEST}" "${MANIFEST_SIG}"
        MATCHED_IN_MANIFEST=0
        while IFS= read -r line || [[ -n "${line}" ]]; do
            [[ -z "${line}" ]] && continue
            parse_and_check_manifest_line "${line}"
            if [[ "${PARSED_NAME}" == "${TARGET_BASE}" ]]; then
                ACTUAL_HASH="$(compute_sha256 "${TARGET}")"
                if [[ "${ACTUAL_HASH}" != "${PARSED_HASH}" ]]; then
                    echo "Error: SHA-256 mismatch for ${TARGET_BASE} against signed SHA256SUMS.txt!" >&2
                    echo "       Expected: ${PARSED_HASH}" >&2
                    echo "       Actual:   ${ACTUAL_HASH}" >&2
                    exit 1
                fi
                echo "  [OK] SHA-256 digest: ${TARGET_BASE} (${ACTUAL_HASH})"
                MATCHED_IN_MANIFEST=1
            fi
        done < "${MANIFEST}"

        if [[ "${MATCHED_IN_MANIFEST}" -eq 0 ]]; then
            echo "Error: ${TARGET_BASE} is not listed in ${MANIFEST}" >&2
            exit 1
        fi
    fi

    echo "==> VERIFICATION PASSED (${TARGET_BASE}, key ${EXPECTED_FPR})"
    exit 0
fi

# ==============================================================================
# Mode 2: Directory verification
# ==============================================================================
if [[ ! -d "${TARGET}" ]]; then
    echo "Error: Target path does not exist: ${TARGET}" >&2
    exit 1
fi

TARGET_DIR="$(cd "${TARGET}" && pwd)"
MANIFEST="${TARGET_DIR}/SHA256SUMS.txt"
MANIFEST_SIG="$(sig_path_for "${MANIFEST}")"

echo "==> Verifying release artifacts in ${TARGET_DIR}..."
verify_detached_sig "${MANIFEST}" "${MANIFEST_SIG}"

SEEN_NAMES=""
VERIFIED_HASH_COUNT=0
VERIFIED_UF2_SIG_COUNT=0
MANIFEST_LINE_COUNT=0

while IFS= read -r line || [[ -n "${line}" ]]; do
    [[ -z "${line}" ]] && continue
    MANIFEST_LINE_COUNT=$((MANIFEST_LINE_COUNT + 1))
    parse_and_check_manifest_line "${line}"

    if printf '%s\n' "${SEEN_NAMES}" | grep -Fxq "${PARSED_NAME}"; then
        echo "Error: Duplicate filename in SHA256SUMS.txt: ${PARSED_NAME}" >&2
        exit 1
    fi
    SEEN_NAMES="${SEEN_NAMES}"$'\n'"${PARSED_NAME}"

    ARTIFACT_PATH="${TARGET_DIR}/${PARSED_NAME}"
    if [[ ! -f "${ARTIFACT_PATH}" ]]; then
        if [[ "${IGNORE_MISSING}" -eq 1 ]]; then
            continue
        fi
        echo "Error: Missing artifact listed in SHA256SUMS.txt: ${ARTIFACT_PATH}" >&2
        exit 1
    fi

    ACTUAL_HASH="$(compute_sha256 "${ARTIFACT_PATH}")"
    if [[ "${ACTUAL_HASH}" != "${PARSED_HASH}" ]]; then
        echo "Error: SHA-256 mismatch for ${PARSED_NAME}!" >&2
        echo "       Expected: ${PARSED_HASH}" >&2
        echo "       Actual:   ${ACTUAL_HASH}" >&2
        exit 1
    fi
    echo "  [OK] SHA-256 digest: ${PARSED_NAME}"
    VERIFIED_HASH_COUNT=$((VERIFIED_HASH_COUNT + 1))

    if [[ "${PARSED_NAME}" == *.uf2 ]]; then
        ARTIFACT_SIG="$(sig_path_for "${ARTIFACT_PATH}")"
        verify_detached_sig "${ARTIFACT_PATH}" "${ARTIFACT_SIG}"
        VERIFIED_UF2_SIG_COUNT=$((VERIFIED_UF2_SIG_COUNT + 1))
    fi
done < "${MANIFEST}"

if [[ "${MANIFEST_LINE_COUNT}" -eq 0 ]]; then
    echo "Error: SHA256SUMS.txt is empty." >&2
    exit 1
fi

if [[ "${VERIFIED_HASH_COUNT}" -eq 0 ]]; then
    echo "Error: No artifacts listed in SHA256SUMS.txt were found in ${TARGET_DIR}." >&2
    exit 1
fi

if [[ "${IGNORE_MISSING}" -eq 0 && "${VERIFIED_UF2_SIG_COUNT}" -eq 0 ]]; then
    echo "Error: No .uf2 firmware images were verified from SHA256SUMS.txt." >&2
    exit 1
fi

# Reject any unlisted .uf2 file sitting in the verified directory
shopt -s nullglob
for uf2_path in "${TARGET_DIR}"/*.uf2; do
    uf2_base="$(basename "${uf2_path}")"
    if ! printf '%s\n' "${SEEN_NAMES}" | grep -Fxq "${uf2_base}"; then
        echo "Error: Unlisted .uf2 file in ${TARGET_DIR} not covered by SHA256SUMS.txt: ${uf2_base}" >&2
        exit 1
    fi
done
shopt -u nullglob

echo "==> VERIFICATION PASSED: ${KEY_ID}-SHA256SUMS.txt.asc, ${VERIFIED_HASH_COUNT} SHA-256 digest(s), and ${VERIFIED_UF2_SIG_COUNT} .uf2 signature(s) verified against ${EXPECTED_FPR}."
