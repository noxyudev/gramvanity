# Security Policy

> Language: **English** | [Русский](SECURITY.ru.md)

## Reporting a Vulnerability

Because **gramvanity** generates cryptographic keys and seed phrases for TON/GRAM wallets, please
**do not** open a public GitHub issue for security vulnerabilities.

Instead, report privately via **GitHub Security Advisories** on this repository:
<https://github.com/noxyudev/gramvanity/security/advisories/new>

Please include:
- A clear description of the issue and its potential impact.
- Steps to reproduce or a minimal proof of concept (never include real seed phrases or funded keys).
- The version / commit hash, OS, and GPU/driver details if relevant.

## User Safety Guidelines

- Run searches offline whenever possible; seed phrases should never leave your machine.
- Always verify downloaded release archives against their published SHA-256 checksums.
- Treat `results/`, `data/`, hit files, and checkpoints as sensitive secrets — never commit or share
  them.
- Always verify hits with `verify-go/w5addr` before transferring funds.
- Test phrases appearing in source code or unit tests are public throwaway phrases; never send
  funds to them.
