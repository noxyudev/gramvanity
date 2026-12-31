# Как внести вклад в gramvanity

> Language: [English](CONTRIBUTING.md) | **Русский**

Спасибо за интерес к развитию **gramvanity**!

## Перед началом работы

- Прочитайте [AGENTS.ru.md](AGENTS.ru.md): там описаны структура репозитория, правила сборки и
  безопасности.
- Прочитайте [docs/architecture.ru.md](docs/architecture.ru.md), если изменение затрагивает
  несколько модулей или блокировки.
- Поддерживайте двуязычную документацию: английские и русские `.ru.md` пары обновляются вместе.

## Сборка

### Linux

```bash
make -C opencl
go build -o verify-go/w5addr ./verify-go
```

### Windows (MSYS2 UCRT64)

```bash
bash ./tools/build-windows.sh --check
```

## Проверки перед Pull Request

```bash
# C / OpenCL (GPU не требуется)
./opencl/gramvanity --selftest-det

# Go-верификатор
go vet ./verify-go
go test -count=1 ./verify-go

# Двуязычная документация и форматы tr()
python3 tools/check_i18n.py
python3 tools/check_tr.py
```

Если менялись `opencl/kernel.cl`, `opencl/ed25519_gpu.cl`, `opencl/sha512_consts.h` или
`opencl/english.txt`, перегенерируйте встроенный заголовок и включите diff в коммит:

```bash
make -C opencl embed
```

## Правила оформления PR

- Делайте изменения минимальными и сфокусированными на одной задаче.
- Никогда не коммитьте `results/`, `data/`, `logs/`, `config/`, бинарники и реальные сид-фразы.
- Опишите, что изменено, какие тесты запускались и проверялся ли GPU-путь.
- Отправляя изменения, вы соглашаетесь, что ваш вклад распространяется под лицензией проекта **PolyForm Noncommercial License 1.0.0** ([LICENSE](LICENSE)).
