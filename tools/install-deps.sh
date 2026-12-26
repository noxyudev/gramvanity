#!/bin/sh
# gramvanity - safe user-space dependency checker/installer for Linux.
#
# EN: Reads `opencl/gramvanity --probe-env --json` and offers to install ONLY missing
# EN: user-space OpenCL ICD/loader packages via apt-get, dnf, pacman, or zypper.
# EN: NEVER installs kernel GPU drivers, NEVER reboots, and NEVER edits global PATH.
# RU: Читает `opencl/gramvanity --probe-env --json` и предлагает установить ТОЛЬКО
# RU: недостающие user-space пакеты OpenCL ICD/loader через apt-get, dnf, pacman или
# RU: zypper. НИКОГДА не ставит ядерные драйверы GPU, НЕ перезагружает систему и НЕ
# RU: меняет глобальный PATH.
#
# Usage / Использование:
#   install-deps.sh [--exe PATH] [--auto-deps] [--no-deps] [--dry-run] [--lang en|ru] [--help]

set -u

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
EXE="$ROOT/opencl/gramvanity"
LANG_CODE="${GRAMVANITY_LANG:-en}"
AUTO_DEPS=0
NO_DEPS=0
DRY_RUN=0

msg() { if [ "$LANG_CODE" = "ru" ]; then printf '%s' "${2-}"; else printf '%s' "$1"; fi; }
say() { msg "$1" "${2-}"; printf '\n'; }
warn() { printf '%s\n' "$(msg "$1" "${2-}")" >&2; }
fail() { printf '\nERROR: %s\n' "$(msg "$1" "${2-}")" >&2; exit 1; }

usage() {
    if [ "$LANG_CODE" = "ru" ]; then
        cat <<'EOF'
Использование:
  install-deps.sh [--exe ПУТЬ] [--auto-deps] [--no-deps] [--dry-run] [--lang en|ru] [--help]

  --exe ПУТЬ    путь к бинарнику opencl/gramvanity
  --auto-deps   установить недостающие user-space пакеты без интерактивного подтверждения
  --no-deps     только показать рекомендации, ничего не устанавливать
  --dry-run     показать точную команду менеджера пакетов, ничего не выполняя
  --lang en|ru  язык сообщений (по умолчанию: GRAMVANITY_LANG, затем en)
  --help        показать эту справку

Скрипт устанавливает ТОЛЬКО user-space пакеты (OpenCL ICD loader / Intel / Mesa OpenCL).
Ядерные драйверы GPU (NVIDIA/AMD/Intel) не ставятся автоматически и не вызывают перезагрузку.
EOF
    else
        cat <<'EOF'
Usage:
  install-deps.sh [--exe PATH] [--auto-deps] [--no-deps] [--dry-run] [--lang en|ru] [--help]

  --exe PATH    path to the opencl/gramvanity binary
  --auto-deps   install missing user-space packages without interactive confirmation
  --no-deps     show recommendations only, do not install anything
  --dry-run     print the exact package-manager command without executing it
  --lang en|ru  message language (default: GRAMVANITY_LANG, then en)
  --help        show this help

This script installs ONLY user-space packages (OpenCL ICD loader / Intel / Mesa OpenCL).
Kernel GPU drivers (NVIDIA/AMD/Intel) are never auto-installed and no reboot is triggered.
EOF
    fi
}

while [ $# -gt 0 ]; do
    case "$1" in
        --exe)
            [ $# -ge 2 ] || fail "Option --exe requires a path." "Опция --exe требует путь."
            EXE="$2"; shift ;;
        --exe=*) EXE="${1#*=}" ;;
        --auto-deps) AUTO_DEPS=1 ;;
        --no-deps) NO_DEPS=1 ;;
        --dry-run) DRY_RUN=1 ;;
        --lang)
            [ $# -ge 2 ] || fail "Option --lang requires en or ru." "Опция --lang требует en или ru."
            LANG_CODE="$2"; shift ;;
        --lang=*) LANG_CODE="${1#*=}" ;;
        -h|--help) usage; exit 0 ;;
        *) fail "Unknown argument: $1 (see --help)" "Неизвестный аргумент: $1 (см. --help)" ;;
    esac
    shift
done

case "$LANG_CODE" in
    en|ru) ;;
    *) LANG_CODE='en' ;;
esac

if [ "$AUTO_DEPS" -eq 1 ] && [ "$NO_DEPS" -eq 1 ]; then
    fail "--auto-deps and --no-deps are mutually exclusive." "--auto-deps и --no-deps нельзя указывать одновременно."
fi

case "$(uname -s)" in
    Linux) ;;
    *) fail "install-deps.sh is for Linux. On Windows use tools/install-deps.ps1." \
            "install-deps.sh предназначен для Linux. В Windows используйте tools/install-deps.ps1." ;;
esac

[ -x "$EXE" ] || fail "Binary not found or not executable: $EXE" \
                      "Бинарник не найден или не исполняем: $EXE"

# EN: Detect supported package manager.
# RU: Определяем поддерживаемый менеджер пакетов.
PKG_MGR=''
if command -v apt-get >/dev/null 2>&1; then
    PKG_MGR='apt'
elif command -v dnf >/dev/null 2>&1; then
    PKG_MGR='dnf'
elif command -v pacman >/dev/null 2>&1; then
    PKG_MGR='pacman'
elif command -v zypper >/dev/null 2>&1; then
    PKG_MGR='zypper'
fi

SUDO=''
if [ "$(id -u)" != "0" ]; then
    if command -v sudo >/dev/null 2>&1; then
        SUDO='sudo'
    fi
fi

# EN: Run hardware & runtime probe.
# RU: Запускаем проверку железа и рантаймов.
PROBE_JSON=$("$EXE" --probe-env --json 2>/dev/null) || PROBE_JSON=''
if [ -z "$PROBE_JSON" ]; then
    warn "Could not run --probe-env --json (older binary or missing loader)." \
         "Не удалось выполнить --probe-env --json (старый бинарник или отсутствует загрузчик)."
    exit 0
fi

# EN: Parse missing_deps[] packages, URLs, commands, and dri_permission_denied.
# EN: Restrict packages to safe user-space OpenCL whitelist tokens only.
# RU: Разбираем missing_deps[]: пакеты, URL, команды и dri_permission_denied.
# RU: Пропускаем только безопасные user-space пакеты OpenCL из белого списка.
SAFE_PKGS=''
MANUAL_BY_MGR=''
HINTS=''
DRI_DENIED=0

if command -v python3 >/dev/null 2>&1; then
    PARSED=$(printf '%s' "$PROBE_JSON" | python3 - "$PKG_MGR" <<'PYEOF'
import json, re, sys
mgr = sys.argv[1]
SAFE_BY_MGR = {
    "apt": {"ocl-icd-libopencl1", "intel-opencl-icd", "mesa-opencl-icd", "clinfo"},
    "dnf": {"ocl-icd", "intel-compute-runtime", "mesa-libOpenCL", "clinfo"},
    "pacman": {"ocl-icd", "intel-compute-runtime", "opencl-mesa", "clinfo"},
    "zypper": {"libOpenCL1", "intel-opencl", "Mesa-libOpenCL", "clinfo"},
}
data = json.load(sys.stdin)
pkgs = []
seen = set()
by_mgr = {k: [] for k in SAFE_BY_MGR}
print("DRI=" + ("1" if data.get("dri_permission_denied") else "0"))
for d in data.get("missing_deps", []):
    pkg_map = d.get("packages") or {}
    for m, allow in SAFE_BY_MGR.items():
        for tok in (pkg_map.get(m, "") or "").split():
            if tok in allow and re.fullmatch(r"[A-Za-z0-9._+-]+", tok):
                if tok not in by_mgr[m]:
                    by_mgr[m].append(tok)
                if m == mgr and tok not in seen:
                    seen.add(tok)
                    pkgs.append(tok)
    code = d.get("code", "")
    sev = d.get("severity", "warn")
    summary = d.get("summary", "")
    url = d.get("url", "")
    cmd = d.get("command", "")
    extra = ""
    if url:
        extra += f" | {url}"
    if cmd:
        extra += f" | {cmd}"
    print(f"HINT=[{sev}] {code}: {summary}{extra}")
print("PKGS=" + " ".join(pkgs))
manual_parts = [f"{m}: {' '.join(v)}" for m, v in by_mgr.items() if v]
print("MANUAL=" + " | ".join(manual_parts))
PYEOF
) || PARSED=''
    if [ -n "$PARSED" ]; then
        DRI_DENIED=$(printf '%s\n' "$PARSED" | sed -n 's/^DRI=//p' | head -n 1)
        SAFE_PKGS=$(printf '%s\n' "$PARSED" | sed -n 's/^PKGS=//p' | head -n 1)
        MANUAL_BY_MGR=$(printf '%s\n' "$PARSED" | sed -n 's/^MANUAL=//p' | head -n 1)
        HINTS=$(printf '%s\n' "$PARSED" | sed -n 's/^HINT=//p')
    fi
else
    printf '%s' "$PROBE_JSON" | grep -q '"dri_permission_denied"[[:space:]]*:[[:space:]]*true' && DRI_DENIED=1
    HINTS=$(printf '%s' "$PROBE_JSON" | grep -oE '"summary"[[:space:]]*:[[:space:]]*"[^"]*"' | sed 's/.*: *"//; s/"$//')
    if printf '%s' "$PROBE_JSON" | grep -qE '"code"[[:space:]]*:[[:space:]]*"(opencl_icd_loader_missing|intel_opencl_icd_missing|amd_opencl_icd_missing)"'; then
        MANUAL_BY_MGR='apt: ocl-icd-libopencl1 | dnf: ocl-icd | pacman: ocl-icd | zypper: libOpenCL1'
        warn "python3 is not available; install OpenCL user-space packages manually ($MANUAL_BY_MGR)." \
             "python3 недоступен; установите user-space пакеты OpenCL вручную ($MANUAL_BY_MGR)."
    fi
fi

if [ -n "$HINTS" ]; then
    say "Environment findings:" "Результаты проверки окружения:"
    printf '%s\n' "$HINTS" | while IFS= read -r line; do
        [ -n "$line" ] && printf '  %s\n' "$line"
    done
fi

if [ "${DRI_DENIED:-0}" = "1" ]; then
    say '' ''
    warn "Permission denied on /dev/dri/renderD*. Run manually and re-login:" \
         "Нет доступа к /dev/dri/renderD*. Выполните вручную и перезайдите в сессию:"
    say "  sudo usermod -aG render,video \"${USER:-your_user}\"" \
        "  sudo usermod -aG render,video \"${USER:-your_user}\""
fi

if [ -z "$SAFE_PKGS" ]; then
    if [ -n "$MANUAL_BY_MGR" ]; then
        if [ -z "$PKG_MGR" ]; then
            warn "Unsupported package manager. Install these OpenCL user-space packages manually: $MANUAL_BY_MGR" \
                 "Менеджер пакетов не поддерживается. Установите user-space пакеты OpenCL вручную: $MANUAL_BY_MGR"
        fi
    else
        say "No automatic user-space package installations needed." \
            "Автоматическая установка user-space пакетов не требуется."
    fi
    exit 0
fi

if [ -z "$PKG_MGR" ]; then
    warn "Unsupported package manager. Install these OpenCL packages manually: ${MANUAL_BY_MGR:-$SAFE_PKGS}" \
         "Менеджер пакетов не поддерживается. Установите пакеты OpenCL вручную: ${MANUAL_BY_MGR:-$SAFE_PKGS}"
    exit 0
fi

case "$PKG_MGR" in
    apt)    INSTALL_CMD="${SUDO:+$SUDO }apt-get install -y $SAFE_PKGS" ;;
    dnf)    INSTALL_CMD="${SUDO:+$SUDO }dnf install -y $SAFE_PKGS" ;;
    pacman) INSTALL_CMD="${SUDO:+$SUDO }pacman -S --needed --noconfirm $SAFE_PKGS" ;;
    zypper) INSTALL_CMD="${SUDO:+$SUDO }zypper --non-interactive install $SAFE_PKGS" ;;
esac

say '' ''
say "Recommended user-space packages ($PKG_MGR): $SAFE_PKGS" \
    "Рекомендуемые user-space пакеты ($PKG_MGR): $SAFE_PKGS"

if [ "$DRY_RUN" -eq 1 ]; then
    if [ "$PKG_MGR" = "apt" ]; then
        say "DRY RUN - would run: ${SUDO:+$SUDO }apt-get update && $INSTALL_CMD" \
            "DRY RUN - выполнил бы: ${SUDO:+$SUDO }apt-get update && $INSTALL_CMD"
    else
        say "DRY RUN - would run: $INSTALL_CMD" "DRY RUN - выполнил бы: $INSTALL_CMD"
    fi
    exit 0
fi

if [ "$NO_DEPS" -eq 1 ]; then
    say "Skipping installation (--no-deps). To install manually, run:" \
        "Установка пропущена (--no-deps). Чтобы установить вручную, выполните:"
    say "  $INSTALL_CMD" "  $INSTALL_CMD"
    exit 0
fi

if [ "$(id -u)" != "0" ] && [ -z "$SUDO" ]; then
    warn "sudo is not available. Run as root or install manually: $INSTALL_CMD" \
         "sudo недоступен. Выполните от root или установите вручную: $INSTALL_CMD"
    exit 0
fi

DO_INSTALL="$AUTO_DEPS"
if [ "$DO_INSTALL" -eq 0 ]; then
    PROMPT=$(msg "Install these user-space OpenCL packages now? ($INSTALL_CMD) [Y/n]: " \
                 "Установить эти user-space пакеты OpenCL сейчас? ($INSTALL_CMD) [Y/n]: ")
    ANS=''
    if [ -t 0 ]; then
        printf '%s' "$PROMPT"
        read -r ANS || ANS='n'
    elif [ -r /dev/tty ]; then
        printf '%s' "$PROMPT" > /dev/tty
        read -r ANS < /dev/tty || ANS='n'
    else
        ANS='n'
        say "No terminal available; skipping package install (pass --auto-deps to opt in)." \
            "Нет терминала; установка пакетов пропущена (передайте --auto-deps для автоустановки)."
    fi
    case "$ANS" in
        ''|y|Y|yes|YES|д|Д|да|ДА) DO_INSTALL=1 ;;
        *) DO_INSTALL=0 ;;
    esac
fi

if [ "$DO_INSTALL" -eq 1 ]; then
    if [ "$PKG_MGR" = "apt" ]; then
        say "Updating apt package index..." "Обновляем индекс пакетов apt..."
        if [ -n "$SUDO" ]; then "$SUDO" apt-get update || warn "apt-get update failed." "apt-get update завершился с ошибкой."
        else apt-get update || warn "apt-get update failed." "apt-get update завершился с ошибкой."; fi
    fi
    say "Running: $INSTALL_CMD" "Выполняем: $INSTALL_CMD"
    # shellcheck disable=SC2086
    case "$PKG_MGR" in
        apt)
            if [ -n "$SUDO" ]; then "$SUDO" apt-get install -y $SAFE_PKGS; else apt-get install -y $SAFE_PKGS; fi ;;
        dnf)
            if [ -n "$SUDO" ]; then "$SUDO" dnf install -y $SAFE_PKGS; else dnf install -y $SAFE_PKGS; fi ;;
        pacman)
            if [ -n "$SUDO" ]; then "$SUDO" pacman -S --needed --noconfirm $SAFE_PKGS; else pacman -S --needed --noconfirm $SAFE_PKGS; fi ;;
        zypper)
            if [ -n "$SUDO" ]; then "$SUDO" zypper --non-interactive install $SAFE_PKGS; else zypper --non-interactive install $SAFE_PKGS; fi ;;
    esac
    if [ $? -ne 0 ]; then
        warn "Package installation failed; continuing with CPU fallback." \
             "Установка пакетов не удалась; поиск остаётся доступен на CPU."
        exit 1
    fi
    say '' ''
    say "-- post-install verification --" "-- проверка после установки --"
    if ! "$EXE" --selftest-det; then
        warn "SELF-TEST FAILED after installing dependencies; do not search on this machine until resolved." \
             "САМОТЕСТ ПРОВАЛЕН после установки зависимостей; не запускайте поиск до выяснения причины."
        exit 1
    fi
    LIST_JSON=$("$EXE" --list-devices --json 2>/dev/null) || LIST_JSON=''
    if [ -n "$LIST_JSON" ]; then
        printf '%s\n' "$LIST_JSON"
        GPU_IDX=''
        if command -v python3 >/dev/null 2>&1; then
            GPU_IDX=$(printf '%s' "$LIST_JSON" | python3 -c 'import json,sys; d=json.load(sys.stdin); g=[x["index"] for x in d.get("devices",[]) if x.get("type") in ("dgpu","igpu")]; print(g[0] if g else "")' 2>/dev/null) || GPU_IDX=''
        fi
        if [ -n "$GPU_IDX" ]; then
            say "Running quick GPU compute check (--device $GPU_IDX --bench 2)..." \
                "Выполняем быструю проверку GPU (--device $GPU_IDX --bench 2)..."
            "$EXE" --device "$GPU_IDX" --mode bip39-12 --bench 2 || \
                warn "GPU compute check failed; inspect the output above (CPU search remains available)." \
                     "Проверка вычислений на GPU не удалась; см. вывод выше (поиск на CPU доступен)."
        fi
    fi
else
    say "Skipped. You can install later with: $INSTALL_CMD" \
        "Пропущено. Вы можете установить позже командой: $INSTALL_CMD"
fi
exit 0
