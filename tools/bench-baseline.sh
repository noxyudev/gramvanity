#!/usr/bin/env bash
# gramvanity - reproducible performance baseline.
#
# EN: Captures the environment, runs the same profiles as the plan's Appendix A three times, and
# EN: prints a Markdown block with medians. It never starts a real search: only --bench is used, so
# EN: no job folder, checkpoint or hit file is created.
# RU: Снимает окружение, запускает те же профили, что в приложении A плана, по три раза и печатает
# RU: Markdown-блок с медианами. Реальный поиск не запускается: используется только --bench, поэтому
# RU: папка задания, checkpoint и hit-файлы не создаются.
#
# EN: The reference baseline in docs/ui.md was measured with:
# RU: Эталонный baseline в docs/ui.md снят так:
#   tg-wallet  600 s, power 100 and 65
#   ton-24     300 s, power 100 and 65
#   three runs per point, median compared with a 99% threshold
#
# Usage / Использование:
#   tools/bench-baseline.sh [options]
#
# EN: Run from anywhere; the script finds the repository root from its own location.
# RU: Запускать можно из любого каталога; корень репозитория скрипт находит по своему пути.

set -u
set -o pipefail 2>/dev/null || true

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd) || {
    printf 'ERROR: cannot locate the repository root\n' >&2
    exit 1
}

LANG_CODE="${GRAMVANITY_LANG:-en}"
RUNS=3
SECONDS_OVERRIDE=''
MODES='tg-wallet ton-24'
MODE_GIVEN=0
POWERS='100 65'
DEVICE=''
THREADS=''
OUT=''
DRY_RUN=0
KEEP=0
FAILED=0
BIN=''
TMP_DIR=''
REPORT=''
SUMMARY=()

case "$(uname -s 2>/dev/null || echo unknown)" in
    MINGW*|MSYS*|CYGWIN*) DEFAULT_BIN="$ROOT/opencl/gramvanity.exe" ;;
    *) DEFAULT_BIN="$ROOT/opencl/gramvanity" ;;
esac
BIN="${GRAMVANITY_BIN:-$DEFAULT_BIN}"

msg() {
    if [ "$LANG_CODE" = ru ]; then printf '%s' "${2-}"; else printf '%s' "$1"; fi
}
say() { msg "$1" "${2-}"; printf '\n'; }
warn() { printf '%s\n' "$(msg "$1" "${2-}")" >&2; }
fail() {
    FAILED=1
    printf '\nERROR: %s\n' "$(msg "$1" "${2-}")" >&2
    exit 1
}

usage() {
    if [ "$LANG_CODE" = ru ]; then
        cat <<'EOF'
Использование:
  tools/bench-baseline.sh [--runs N] [--seconds N] [--mode MODE] [--power LIST]
                           [--device N] [--threads N] [--binary PATH] [--out FILE]
                           [--dry-run] [--keep] [--lang en|ru] [--help]

  --runs N        число прогонов на точку (по умолчанию 3; для baseline нужно 3)
  --seconds N     переопределить длительность всех точек (не baseline; для быстрой проверки)
  --mode MODE     только один режим: tg-wallet, bip39-12 или ton-24
                  (по умолчанию tg-wallet и ton-24)
  --power LIST    уровни power через пробел или запятую (по умолчанию "100 65")
  --device N      передать --device N (по умолчанию движок использует 0)
  --threads N     передать --threads N (по умолчанию все логические CPU)
  --binary PATH   путь к gramvanity(.exe) (по умолчанию opencl/gramvanity[.exe])
  --out FILE      сохранить Markdown-отчёт в FILE
  --dry-run       показать окружение и команды, не запуская --bench
  --keep          сохранить сырые логи в временном каталоге
  --lang en|ru    язык сообщений (по умолчанию GRAMVANITY_LANG, затем en)
  --help          показать эту справку

Длительности baseline: tg-wallet и bip39-12 — 600 с, ton-24 — 300 с.
Для каждой точки нужно три прогона; сравнивается медиана с порогом 99%.
Скрипт не создаёт папку задания, checkpoint или hit-файлы.
EOF
    else
        cat <<'EOF'
Usage:
  tools/bench-baseline.sh [--runs N] [--seconds N] [--mode MODE] [--power LIST]
                           [--device N] [--threads N] [--binary PATH] [--out FILE]
                           [--dry-run] [--keep] [--lang en|ru] [--help]

  --runs N        runs per point (default 3; a baseline needs 3)
  --seconds N     override the duration of every point (not a baseline; for a smoke test)
  --mode MODE     one mode only: tg-wallet, bip39-12 or ton-24
                  (default: tg-wallet and ton-24)
  --power LIST    power levels separated by spaces or commas (default "100 65")
  --device N      pass --device N (the engine defaults to 0)
  --threads N     pass --threads N (default: all logical CPUs)
  --binary PATH   path to gramvanity(.exe) (default: opencl/gramvanity[.exe])
  --out FILE      save the Markdown report to FILE
  --dry-run       print the environment and commands without running --bench
  --keep          keep the raw logs in the temporary directory
  --lang en|ru    message language (default: GRAMVANITY_LANG, then en)
  --help          show this help

Baseline durations: tg-wallet and bip39-12 use 600 s, ton-24 uses 300 s.
Each point needs three runs; medians are compared with a 99% threshold.
The script creates no job folder, checkpoint or hit file.
EOF
    fi
}

is_uint() {
    case "${1-}" in
        ''|*[!0-9]*) return 1 ;;
        *) return 0 ;;
    esac
}

mode_seconds() {
    case "$1" in
        tg-wallet|bip39-12) printf '600' ;;
        ton-24) printf '300' ;;
        *) return 1 ;;
    esac
}

validate_mode() {
    case "$1" in
        tg-wallet|bip39-12|ton-24) return 0 ;;
        *) return 1 ;;
    esac
}

median() {
    printf '%s\n' "$@" | LC_ALL=C sort -n | LC_ALL=C awk '
        { a[NR] = $1 }
        END {
            if (NR == 0) { print ""; exit }
            if (NR % 2) printf "%.0f\n", a[(NR + 1) / 2];
            else printf "%.1f\n", (a[NR / 2] + a[NR / 2 + 1]) / 2;
        }'
}

md_cell() {
    printf '%s' "${1-}" | sed 's/|/\\|/g'
}

cpu_name() {
    if [ -r /proc/cpuinfo ]; then
        LC_ALL=C awk -F': ' '/model name|Hardware|Processor/ { print $2; exit }' /proc/cpuinfo
    elif command -v sysctl >/dev/null 2>&1; then
        sysctl -n machdep.cpu.brand_string 2>/dev/null || sysctl -n hw.model 2>/dev/null
    elif command -v powershell.exe >/dev/null 2>&1; then
        powershell.exe -NoProfile -Command \
            '(Get-CimInstance Win32_Processor | Select-Object -First 1).Name' 2>/dev/null |
            tr -d '\r'
    elif command -v wmic >/dev/null 2>&1; then
        wmic cpu get name /value 2>/dev/null | sed -n 's/^Name=//p' | head -n 1 | tr -d '\r'
    fi
}

logical_cpus() {
    if command -v nproc >/dev/null 2>&1; then
        nproc 2>/dev/null
    elif command -v getconf >/dev/null 2>&1; then
        getconf _NPROCESSORS_ONLN 2>/dev/null
    elif command -v sysctl >/dev/null 2>&1; then
        sysctl -n hw.ncpu 2>/dev/null
    fi
}

binary_size() {
    if stat -c %s "$BIN" >/dev/null 2>&1; then
        stat -c %s "$BIN"
    elif stat -f %z "$BIN" >/dev/null 2>&1; then
        stat -f %z "$BIN"
    else
        wc -c <"$BIN" | tr -d ' '
    fi
}

binary_sha256() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$BIN" | awk '{ print $1 }'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$BIN" | awk '{ print $1 }'
    elif command -v certutil >/dev/null 2>&1; then
        certutil -hashfile "$BIN" SHA256 2>/dev/null | sed -n '2p' | tr -d ' \r'
    elif command -v openssl >/dev/null 2>&1; then
        openssl dgst -sha256 "$BIN" | awk '{ print $NF }'
    else
        printf 'unavailable'
    fi
}

driver_info() {
    if command -v nvidia-smi >/dev/null 2>&1; then
        nvidia-smi --query-gpu=name,driver_version --format=csv,noheader 2>/dev/null |
            tr -d '\r' | tr '\n' ';' | sed 's/;$/ /; s/;/; /g'
    fi
}

# EN: F7b: on a failed or interrupted run (FAILED=1), copy the partial report to --out before
# EN: the script exits. Best effort: skipped silently when --out was not given or the report
# EN: was not created; a copy failure prints a single warning and never masks the original
# EN: error or exit code. The success path copies the report itself (FAILED=0 skips this).
# RU: F7b: при отказе или прерывании прогона (FAILED=1) частичный отчёт копируется в --out до
# RU: выхода из скрипта. Best effort: без --out или без созданного отчёта копия молча
# RU: пропускается; неудача копии даёт одно предупреждение и не маскирует исходную ошибку
# RU: и код выхода. Успешный путь копирует отчёт сам (при FAILED=0 эта копия не делается).
save_partial_report() {
    [ "$FAILED" = 1 ] || return 0
    [ -n "$OUT" ] || return 0
    [ -f "$REPORT" ] || return 0
    local out_dir
    out_dir=$(dirname -- "$OUT")
    [ -d "$out_dir" ] || mkdir -p -- "$out_dir" 2>/dev/null || true
    if cp -- "$REPORT" "$OUT" 2>/dev/null; then
        say "partial report written to $OUT" "частичный отчёт записан в $OUT"
    else
        warn "cannot write the partial report: $OUT" "не удалось записать частичный отчёт: $OUT"
    fi
}

cleanup() {
    if [ -z "$TMP_DIR" ] || [ ! -d "$TMP_DIR" ]; then
        return
    fi
    if [ "$KEEP" = 1 ] || [ "$FAILED" = 1 ]; then
        warn "raw logs kept in $TMP_DIR" "сырые логи сохранены в $TMP_DIR"
    else
        rm -rf "$TMP_DIR"
    fi
}

trap 'save_partial_report; cleanup' EXIT
trap 'FAILED=1; exit 130' INT
trap 'FAILED=1; exit 143' TERM

# ---------------------------------------------------------------- parse arguments

while [ "$#" -gt 0 ]; do
    case "$1" in
        --runs)
            [ "$#" -ge 2 ] || fail "missing value for --runs" "нет значения для --runs"
            RUNS=$2
            shift 2
            ;;
        --seconds)
            [ "$#" -ge 2 ] || fail "missing value for --seconds" "нет значения для --seconds"
            SECONDS_OVERRIDE=$2
            shift 2
            ;;
        --mode)
            [ "$#" -ge 2 ] || fail "missing value for --mode" "нет значения для --mode"
            MODES=$2
            MODE_GIVEN=1
            shift 2
            ;;
        --power)
            [ "$#" -ge 2 ] || fail "missing value for --power" "нет значения для --power"
            POWERS=$2
            shift 2
            ;;
        --device)
            [ "$#" -ge 2 ] || fail "missing value for --device" "нет значения для --device"
            DEVICE=$2
            shift 2
            ;;
        --threads)
            [ "$#" -ge 2 ] || fail "missing value for --threads" "нет значения для --threads"
            THREADS=$2
            shift 2
            ;;
        --binary)
            [ "$#" -ge 2 ] || fail "missing value for --binary" "нет значения для --binary"
            BIN=$2
            shift 2
            ;;
        --out)
            [ "$#" -ge 2 ] || fail "missing value for --out" "нет значения для --out"
            OUT=$2
            shift 2
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        --keep)
            KEEP=1
            shift
            ;;
        --lang)
            [ "$#" -ge 2 ] || {
                printf 'ERROR: missing value for --lang\n' >&2
                exit 1
            }
            LANG_CODE=$2
            shift 2
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            usage >&2
            fail "unknown option: $1" "неизвестный флаг: $1"
            ;;
    esac
done

case "$LANG_CODE" in
    en|ru) ;;
    *) fail "--lang must be en or ru" "--lang должен быть en или ru" ;;
esac

is_uint "$RUNS" || fail "--runs must be a positive integer" "--runs должен быть положительным целым"
[ "$RUNS" -ge 1 ] || fail "--runs must be at least 1" "--runs должен быть не меньше 1"

if [ -n "$SECONDS_OVERRIDE" ]; then
    is_uint "$SECONDS_OVERRIDE" ||
        fail "--seconds must be a positive integer" "--seconds должен быть положительным целым"
    [ "$SECONDS_OVERRIDE" -ge 1 ] ||
        fail "--seconds must be at least 1" "--seconds должен быть не меньше 1"
fi

if [ -n "$DEVICE" ]; then
    is_uint "$DEVICE" || fail "--device must be a non-negative integer" "--device должен быть неотрицательным целым"
fi

if [ -n "$THREADS" ]; then
    is_uint "$THREADS" && [ "$THREADS" -ge 1 ] ||
        fail "--threads must be a positive integer" "--threads должен быть положительным целым"
fi

POWERS=$(printf '%s' "$POWERS" | tr ',' ' ')
[ -n "$POWERS" ] || fail "--power needs at least one level" "--power требует хотя бы один уровень"
for p in $POWERS; do
    is_uint "$p" && [ "$p" -ge 1 ] && [ "$p" -le 100 ] ||
        fail "--power values must be integers in [1,100]: $p" "--power: целые числа в [1,100]: $p"
done

if [ "$MODE_GIVEN" = 1 ]; then
    validate_mode "$MODES" || fail "unknown --mode: $MODES" "неизвестный --mode: $MODES"
else
    for m in $MODES; do
        validate_mode "$m" || fail "internal error: bad default mode $m" "внутренняя ошибка: плохой режим по умолчанию $m"
    done
fi

if [ -n "$SECONDS_OVERRIDE" ]; then
    warn "custom --seconds: the results are not the Appendix A baseline" \
         "задан --seconds: результат не является baseline из приложения A"
fi
if [ "$RUNS" -lt 3 ]; then
    warn "fewer than 3 runs: this is not a baseline measurement" \
         "меньше 3 прогонов: это не измерение baseline"
fi

[ -f "$BIN" ] || fail "binary not found: $BIN (build it first)" "бинарник не найден: $BIN (сначала соберите его)"
case "$(uname -s 2>/dev/null || echo unknown)" in
    MINGW*|MSYS*|CYGWIN*) ;;
    *) [ -x "$BIN" ] || fail "binary is not executable: $BIN" "бинарник не исполняемый: $BIN" ;;
esac

TMP_DIR=$(mktemp -d "${TMPDIR:-/tmp}/gramvanity-baseline.XXXXXX" 2>/dev/null) ||
    fail "cannot create a temporary directory" "не удалось создать временный каталог"
REPORT="$TMP_DIR/report.md"
: >"$REPORT"

# ---------------------------------------------------------------- environment

report_line() {
    printf '%s\n' "$*" >>"$REPORT"
    printf '%s\n' "$*"
}

capture_environment() {
    local gpu_text gpu_json gpu_error=0 has_gpu=0
    if gpu_text=$(GRAMVANITY_LANG=en LC_ALL=C "$BIN" --list-devices 2>&1); then
        gpu_text=$(printf '%s' "$gpu_text" | tr -d '\r')
    else
        if [ "$DRY_RUN" = 0 ]; then
            fail "cannot list compute devices: $gpu_text" "не удалось получить список вычислительных устройств: $gpu_text"
        fi
        gpu_error=1
    fi
    if [ "$gpu_error" = 0 ]; then
        if gpu_json=$(GRAMVANITY_LANG=en LC_ALL=C "$BIN" --list-devices --json 2>/dev/null); then
            if command -v python3 >/dev/null 2>&1; then
                if printf '%s' "$gpu_json" | python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if any(x.get("type") in ("dgpu","igpu") for x in d.get("devices",[])) else 1)' 2>/dev/null; then
                    has_gpu=1
                fi
            elif printf '%s' "$gpu_json" | grep -qE '"type"[[:space:]]*:[[:space:]]*"(dgpu|igpu)"'; then
                has_gpu=1
            fi
        fi
        if [ "$has_gpu" = 0 ]; then
            if [ "$DRY_RUN" = 0 ]; then
                fail "no GPU (CUDA/OpenCL) found; a GPU baseline needs a GPU" \
                     "GPU (CUDA/OpenCL) не найден; для baseline нужен GPU"
            fi
            gpu_error=1
        fi
    fi
    if [ "$gpu_error" = 1 ]; then
        gpu_text='(not available in dry-run)'
    fi

    local cpu cpus size sha driver gpu_one_line
    cpu=$(cpu_name | sed 's/[[:space:]]*$//')
    [ -n "$cpu" ] || cpu='unknown'
    cpus=$(logical_cpus)
    [ -n "$cpus" ] || cpus='unknown'
    size=$(binary_size)
    sha=$(binary_sha256)
    driver=$(driver_info | sed 's/[[:space:]]*$//')
    [ -n "$driver" ] || driver='not detected (nvidia-smi is optional)'
    gpu_one_line=$(printf '%s' "$gpu_text" | tr '\n' ';' | sed 's/;$/ /; s/;/; /g' | sed 's/[[:space:]]*$//')

    report_line "## gramvanity baseline"
    report_line ""
    report_line "### Environment"
    report_line ""
    report_line "| Item | Value |"
    report_line "|---|---|"
    report_line "| Date (UTC) | $(date -u '+%Y-%m-%dT%H:%M:%SZ') |"
    report_line "| Host | $(md_cell "$(hostname 2>/dev/null || uname -n 2>/dev/null || echo unknown)") |"
    report_line "| OS | $(md_cell "$(uname -a 2>/dev/null || echo unknown)") |"
    report_line "| CPU | $(md_cell "$cpu") |"
    report_line "| Logical CPUs | $(md_cell "$cpus") |"
    report_line "| Binary | \`$(md_cell "$BIN")\` |"
    report_line "| Binary size | $size bytes |"
    report_line "| SHA-256 | \`$sha\` |"
    report_line "| GPU devices | $(md_cell "$gpu_one_line") |"
    report_line "| NVIDIA driver | $(md_cell "$driver") |"
    report_line "| Device flag | $(md_cell "${DEVICE:-default (0)}") |"
    report_line "| Threads flag | $(md_cell "${THREADS:-default (all logical CPUs)}") |"
    report_line "| Runs per point | $RUNS |"
    report_line "| Duration | $(if [ -n "$SECONDS_OVERRIDE" ]; then printf '%s s (custom)' "$SECONDS_OVERRIDE"; else printf 'mode-specific (600 s / 300 s)'; fi) |"
    if [ "$DRY_RUN" = 1 ]; then
        report_line "| Mode | dry run: no benchmark was executed |"
    fi
    report_line ""
}

# ---------------------------------------------------------------- runs

display_command() {
    local mode=$1 power=$2 seconds=$3
    local cmd
    cmd=$(printf '%q --bench %s --suffix %q --count 50 --power %s --mode %s' \
        "$BIN" "$seconds" '__[Aa]VE' "$power" "$mode")
    if [ -n "$DEVICE" ]; then cmd="$cmd --device $DEVICE"; fi
    if [ -n "$THREADS" ]; then cmd="$cmd --threads $THREADS"; fi
    printf '%s' "$cmd"
}

run_profile() {
    local mode=$1 power=$2 seconds=$3
    local rates=() i log rate median_value min max spread
    local -a args

    report_line "### $mode, power $power, ${seconds} s"
    report_line ""

    if [ "$DRY_RUN" = 1 ]; then
        report_line '```bash'
        report_line "$(display_command "$mode" "$power" "$seconds")"
        report_line '```'
        report_line ""
        report_line "_Dry run: this command was not executed._"
        report_line ""
        return 0
    fi

    report_line "| Run | Phrases/s |"
    report_line "|---:|---:|"

    i=1
    while [ "$i" -le "$RUNS" ]; do
        log="$TMP_DIR/${mode}-p${power}-r${i}.log"
        args=(--bench "$seconds" --suffix '__[Aa]VE' --count 50 --power "$power" --mode "$mode")
        [ -n "$DEVICE" ] && args+=(--device "$DEVICE")
        [ -n "$THREADS" ] && args+=(--threads "$THREADS")

        printf '%s %s/%s: %s\n' "$(msg 'run' 'прогон')" "$i" "$RUNS" \
            "$(display_command "$mode" "$power" "$seconds")" >&2

        if ! GRAMVANITY_LANG=en LC_ALL=C "$BIN" "${args[@]}" >"$log" 2>&1; then
            report_line "| $i | **FAILED** |"
            report_line ""
            tail -n 20 "$log" | sed 's/^/    /' >>"$REPORT"
            fail "bench failed for $mode, power $power; see $log" \
                 "bench упал для $mode, power $power; см. $log"
        fi

        rate=$(sed -n 's/.*: \([0-9][0-9]*\) phrases\/s over .*/\1/p' "$log" | tail -n 1)
        if [ -z "$rate" ]; then
            report_line "| $i | **NO RATE** |"
            report_line ""
            tail -n 20 "$log" | sed 's/^/    /' >>"$REPORT"
            fail "cannot parse the rate from $log" "не удалось разобрать rate из $log"
        fi

        rates+=("$rate")
        report_line "| $i | $rate |"
        i=$((i + 1))
    done

    median_value=$(median "${rates[@]}")
    min=$(printf '%s\n' "${rates[@]}" | LC_ALL=C sort -n | head -n 1)
    max=$(printf '%s\n' "${rates[@]}" | LC_ALL=C sort -n | tail -n 1)
    spread=$(LC_ALL=C awk -v min="$min" -v max="$max" \
        'BEGIN { if (min > 0) printf "%.2f%%", 100 * (max - min) / min; else print "n/a" }')

    report_line ""
    report_line "Median: **$median_value phrases/s** (min $min, max $max, spread $spread)"
    report_line ""
    SUMMARY+=("$mode|$power|$seconds|$RUNS|$median_value|$min|$max|$spread")
}

capture_environment

for mode in $MODES; do
    if [ -n "$SECONDS_OVERRIDE" ]; then
        seconds=$SECONDS_OVERRIDE
    else
        seconds=$(mode_seconds "$mode") || fail "no default duration for $mode" "нет длительности по умолчанию для $mode"
    fi
    for power in $POWERS; do
        run_profile "$mode" "$power" "$seconds"
    done
done

# ---------------------------------------------------------------- report

report_line "## Summary"
report_line ""
if [ "${#SUMMARY[@]}" -eq 0 ]; then
    report_line "_Dry run: no benchmark results._"
    report_line ""
else
    report_line "| Mode | Power | Duration | Runs | Median phrases/s | Min | Max | Spread |"
    report_line "|---|---:|---:|---:|---:|---:|---:|---:|"
    for row in "${SUMMARY[@]}"; do
        IFS='|' read -r mode power seconds runs median_value min max spread <<<"$row"
        report_line "| \`$mode\` | $power | ${seconds} s | $runs | $median_value | $min | $max | $spread |"
    done
    report_line ""

    report_line "### Appendix A block"
    report_line ""
    report_line "| Режим | Power | Длительность | Фраз/с | Прогонов |"
    report_line "|---|---:|---:|---:|---:|"
    for row in "${SUMMARY[@]}"; do
        IFS='|' read -r mode power seconds runs median_value _ _ _ <<<"$row"
        report_line "| \`$mode\` | $power | ${seconds} с | $median_value | $runs |"
    done
    report_line ""
fi

if [ -n "$OUT" ]; then
    out_dir=$(dirname -- "$OUT")
    [ -d "$out_dir" ] || mkdir -p -- "$out_dir" ||
        fail "cannot create the output directory: $out_dir" "не удалось создать каталог отчёта: $out_dir"
    cp -- "$REPORT" "$OUT" ||
        fail "cannot write the report: $OUT" "не удалось записать отчёт: $OUT"
    say "report written to $OUT" "отчёт записан в $OUT"
fi
