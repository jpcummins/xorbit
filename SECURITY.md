# Security Policy

xorbit is beta software. Please do not include real recovery phrases, private
keys, or other secret material in a report.

## Routine, non-sensitive concerns

For general security questions or concerns that do not require confidential
details, open a GitHub issue:

<https://github.com/jpcummins/xorbit/issues>

Do not post seed phrases, private keys, or sensitive exploit details in a
public issue.

## Serious or sensitive concerns

If a report could put mnemonic generation or users' funds at risk, contact the
maintainer privately by email and encrypt the message with the maintainer's
GPG public key:

- **Email:** [jcummins@hey.com](mailto:jcummins@hey.com)
- **GPG fingerprint:** `C87E 0824 01B3 B897 7AA2 02FF CFDD DD71 FE60 D6AB` (`C87E082401B3B8977AA202FFCFDDDD71FE60D6AB`)
- **Public key:** [`CFDDDD71FE60D6AB-KEYS.asc`](CFDDDD71FE60D6AB-KEYS.asc)

Import the public key, verify its fingerprint, and encrypt a report with:

```sh
gpg --import CFDDDD71FE60D6AB-KEYS.asc
gpg --fingerprint C87E082401B3B8977AA202FFCFDDDD71FE60D6AB
gpg --armor --encrypt --recipient C87E082401B3B8977AA202FFCFDDDD71FE60D6AB report.txt
```

Email the resulting `report.txt.asc` file. Include the affected commit or
release, the relevant component, the impact, and steps to reproduce where safe.
Never include real mnemonics, private keys, or production secrets.

## Release binary verification

Official release `.uf2` binaries and `SHA256SUMS.txt` manifests are signed with
the same GPG key (`CFDDDD71FE60D6AB-*.asc`, full fingerprint
`C87E082401B3B8977AA202FFCFDDDD71FE60D6AB`). Verify downloaded releases with
`firmware/scripts/verify.sh` as documented in
[`README.md`](README.md#signing-and-verification).
