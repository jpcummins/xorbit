# Contributing to xorbit

Thank you for your interest in contributing to xorbit!

> **Security reminder:** Please never post real seed phrases, private keys, or
> sensitive vulnerability details in public issues or pull requests. For
> sensitive security findings, follow [`SECURITY.md`](SECURITY.md).

## Development Checks

### Firmware

Before opening a pull request that touches `firmware/`, verify both host unit
tests and reproducible RP2350 builds:

```sh
cd firmware
./docker/build.sh --verify
```

To run just the native host unit tests locally (with AddressSanitizer and
UndefinedBehaviorSanitizer):

```sh
cd firmware
cmake -S . -B build-host -G Ninja \
    -DXORBIT_BUILD_HOST_TESTS=ON \
    -DXORBIT_ENABLE_SANITIZERS=ON \
    -DCMAKE_BUILD_TYPE=Debug
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

### Hardware (`hardware/xorbit-rng90/`)

If you modify files under `hardware/xorbit-rng90/tools/board-gen/` or `kicad/`,
re-run the full KiCad 10 verification chain:

```sh
cd hardware/xorbit-rng90/tools/board-gen
./check_all.sh
```

All checks (ERC, netlist verification, DRC with schematic parity, pad-net
verification, and component body-overlap check) must pass with zero errors and
zero warnings.

## Style & Design Guidelines

- Keep `firmware/src/entropy/` free of Pico SDK, hardware peripheral, and UI
  dependencies so the entropy core stays small, self-contained, and auditable.
- Preserve fail-closed behavior and strict separation across generation modes
  (no silent fallback between modes).
- Compile with all warning flags enabled (`-Wall -Wextra -Werror -Wconversion
  -Wshadow -fstack-protector-strong`).
- Include `SPDX-License-Identifier: BSD-3-Clause` headers on new source files
  and scripts.

## License

By contributing to xorbit, you agree that your contributions will be licensed
under the BSD 3-Clause License (see [`LICENSE`](LICENSE)).
