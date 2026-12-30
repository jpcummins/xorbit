# xorbit-pi Auditable Entropy Core (`src/entropy/`)

This directory contains the entire cryptographic and entropy-mixing core of xorbit-pi.
It has **zero dependencies** on `pico-sdk`, hardware peripherals, display drivers, or UX code, and can be audited end-to-end and unit-tested natively on any host C compiler.

## Files

- `xorbit_entropy.h` — Public API, error codes, mode definitions, and constants.
- `xorbit_rcp.h` — Thin RP2350 Redundancy Coprocessor (CP7 / `hardware/rcp.h`) hardening wrapper (`xorbit_rbool_t`, `xorbit_rcp_btrue`, `xorbit_rcp_iequal`, `xorbit_rcp_count_set/check`, `xorbit_rcp_canary_get/check`) that expands to hardware CP7 instructions when `PICO_RP2350` is defined and invariant-checking C helpers on host builds.
- `zeroize.c` — Volatile + compiler-barrier memory wipe (`xorbit_zeroize`), constant-time comparison (`xorbit_ct_equal`), and RCP-hardened constant-time comparison (`xorbit_ct_equal_rbool`).
- `sha256_sw.c` — Self-contained pure-C FIPS 180-4 SHA-256 implementation.
- `sha256_verify.c` — Dual HW+SW SHA-256 cross-check abstraction. On RP2350, every SHA-256 is computed in both hardware (`0x400F8000`) and software (`sha256_sw.c`) and compared in constant time with RCP hardening; any mismatch fails closed (`XORBIT_ERR_SHA256_MISMATCH`).
- `dice.c` — Validates raw ASCII `'1'..'6'` rolls (`>= 100` rolls, no prefix/newline, `printf '...' | sha256sum` compatible). Identical roll strings yield identical 24-word mnemonics as Coldcard and SeedSigner (their published dice vectors are pinned by `tests/host/test_dice_compat.c`); unlike them, xorbit-pi enforces a hard 100-roll minimum (SeedSigner: 99; Coldcard: any count, warns below 99). Also provides `xorbit_dice_check_quality()`, an advisory integer-only $\chi^2$ check on face frequencies and adjacent step deltas used by the UX to warn on obviously skewed or patterned rolls without breaking deterministic verification.
- `trng_mix.c` — Domain-tagged SHA-256 conditioning of 4 × 192-bit (96 bytes) RP2350 `EHR_DATA` blocks: `SHA-256("xorbit-pi rp2350-trng v1" || ehr_bytes[0..95])`.
- `combine.c` — Four strictly separated derivation entry points with zero silent fallback:
  - `xorbit_derive_2src()`: `dice_digest XOR rp2350_digest`
  - `xorbit_derive_3src()`: `dice_digest XOR rp2350_digest XOR rng90_output`
  - `xorbit_derive_dice_only()`: `dice_digest`
  - `xorbit_derive_rng_only()`: `rp2350_digest` (requires `consent_token == XORBIT_RNG_ONLY_CONSENT_TOKEN`)
- `bip39.c` / `bip39_wordlist.h` — 256-bit + 8-bit checksum → 24 × 11-bit BIP39 English word indices (official wordlist SHA-256 `2f5eed53a4727b4bf8880d8f3f199efc90e58503646d9ff8eff3a2ed3b24dbda`).

## Security Invariants

1. **Zero silent fallback:** Each mode has its own entry point; `xorbit_derive_3src()` never falls back to 2-Source if RNG90 fails.
2. **Fail-closed:** Any error immediately zeroizes all intermediate buffers and `word_indices_out` and returns a negative `xorbit_err_t`.
3. **Unconditional zeroization:** All digests, raw TRNG blocks, RNG90 outputs, and final 256-bit entropy are wiped via `xorbit_zeroize()` before returning.
