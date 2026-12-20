## Summary

<!-- Briefly describe what this PR changes and why. -->

## Verification

- [ ] Firmware host unit tests pass (`ctest` with ASan + UBSan)
- [ ] Reproducible Docker build passes (`cd firmware && ./docker/build.sh --verify`) *(if firmware or Docker files changed)*
- [ ] Hardware verification chain passes (`cd hardware/xorbit-rng90/tools/board-gen && ./check_all.sh`) *(if hardware files changed)*
- [ ] Documentation updated to match any behavioral changes
- [ ] Confirmed no real seed phrases, private keys, or local paths are included
