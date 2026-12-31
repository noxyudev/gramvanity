# Contributing to gramvanity

> Language: **English** | [Русский](CONTRIBUTING.ru.md)

Thank you for your interest in contributing to **gramvanity**!

## Before You Start

- Read [AGENTS.md](AGENTS.md) for the repository layout, build rules, and security guidelines.
- Read [docs/architecture.md](docs/architecture.md) if your change touches multiple modules or
  locking.
- Keep documentation bilingual: English and Russian `.ru.md` pairs must be updated together.

## Development Setup & Build

### Linux

```bash
make -C opencl
go build -o verify-go/w5addr ./verify-go
```

### Windows (MSYS2 UCRT64)

```bash
bash ./tools/build-windows.sh --check
```

## Verification Checks

Run the checks relevant to your changes before opening a pull request:

```bash
# C / OpenCL (no GPU required)
./opencl/gramvanity --selftest-det

# Go verifier
go vet ./verify-go
go test -count=1 ./verify-go

# Bilingual docs & printf parity
python3 tools/check_i18n.py
python3 tools/check_tr.py
```

If you edit `opencl/kernel.cl`, `opencl/ed25519_gpu.cl`, `opencl/sha512_consts.h`, or
`opencl/english.txt`, regenerate the embedded header and include its diff:

```bash
make -C opencl embed
```

## Pull Request Guidelines

- Keep changes minimal and focused on one task.
- Never commit `results/`, `data/`, `logs/`, `config/`, binaries, or real seed phrases.
- Describe what changed, how it was tested, and whether GPU-specific checks were run.
- By submitting a contribution, you agree that it is licensed under the project's **PolyForm Noncommercial License 1.0.0** ([LICENSE](LICENSE)).
