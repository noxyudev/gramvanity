#requires -Version 5.1
<#
 gramvanity - safe dependency/driver advisor for Windows.

 EN: Runs `opencl\gramvanity.exe --probe-env --json` and inspects Win32_VideoController
 EN: to report missing or degraded GPU drivers and missing w5addr.exe.
 EN: NEVER triggers hidden UAC prompts, NEVER auto-installs kernel GPU drivers, and NEVER
 EN: reboots the machine.
 RU: Запускает `opencl\gramvanity.exe --probe-env --json` и проверяет Win32_VideoController,
 RU: чтобы сообщить об отсутствующих/сломанных драйверах GPU и отсутствии w5addr.exe.
 RU: НИКОГДА не вызывает скрытый UAC, НЕ ставит ядерные драйверы GPU и НЕ перезагружает ПК.

 Usage / Использование:
   powershell -ExecutionPolicy Bypass -File tools\install-deps.ps1 [-ExePath <path>] [-AutoDeps] [-NoDeps] [-DryRun] [-Lang en|ru]
#>
param(
    [string]$ExePath = "",
    [string]$Lang = "",
    [switch]$AutoDeps,
    [switch]$NoDeps,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'

if (-not $Lang) { $Lang = $env:GRAMVANITY_LANG }
if ($Lang -ne 'ru') { $Lang = 'en' }

function msg([string]$en, [string]$ru) { if ($Lang -eq 'ru') { $ru } else { $en } }
function say([string]$en, [string]$ru) { Write-Host (msg $en $ru) }
function warn([string]$en, [string]$ru) { Write-Host (msg $en $ru) -ForegroundColor Yellow }
function fail([string]$en, [string]$ru) {
    Write-Host ''
    Write-Host ('ERROR: ' + (msg $en $ru)) -ForegroundColor Red
    exit 1
}

if ($AutoDeps -and $NoDeps) {
    fail "-AutoDeps and -NoDeps are mutually exclusive." "-AutoDeps и -NoDeps нельзя указывать одновременно."
}
if ($AutoDeps) {
    say "Note: on Windows, kernel GPU drivers are never installed automatically; this script runs in read-only advisor mode." `
        "Примечание: в Windows драйверы GPU ядра никогда не ставятся автоматически; скрипт работает в режиме рекомендаций."
}

if (-not $ExePath) {
    $root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
    $ExePath = Join-Path $root 'opencl\gramvanity.exe'
}

if (-not (Test-Path $ExePath)) {
    fail "Binary not found: $ExePath" "Бинарник не найден: $ExePath"
}

if ($DryRun) {
    say "DRY RUN - would run '$ExePath --probe-env --json' and inspect Win32_VideoController (read-only; no UAC, no driver install)." `
        "DRY RUN - запустил бы '$ExePath --probe-env --json' и проверил Win32_VideoController (только чтение; без UAC и установки драйверов)."
    exit 0
}

$probeOut = ''
$probeRc = 0
try {
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ('gramvanity-probe-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $tmp | Out-Null
    try {
        $outF = Join-Path $tmp 'out.txt'
        $errF = Join-Path $tmp 'err.txt'
        $p = Start-Process -FilePath $ExePath -ArgumentList @('--probe-env', '--json') -PassThru -NoNewWindow `
             -RedirectStandardOutput $outF -RedirectStandardError $errF
        $null = $p.Handle
        $p.WaitForExit()
        $probeRc = $p.ExitCode
        if (Test-Path $outF) { $probeOut = Get-Content $outF -Raw -Encoding UTF8 -ErrorAction SilentlyContinue }
    } finally {
        Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
    }
} catch {
    $probeRc = -1
}

$parsed = $null
if ($probeRc -eq 0 -and $probeOut) {
    try { $parsed = $probeOut | ConvertFrom-Json } catch { $parsed = $null }
}

$reportedBasic = $false
if ($parsed) {
    say ("CPU: $($parsed.cpu.cores) threads, SIMD: $($parsed.cpu.best_simd)") `
        ("CPU: $($parsed.cpu.cores) потоков, SIMD: $($parsed.cpu.best_simd)")
    say ("OpenCL ICD count: $($parsed.icd_count), w5addr: $(if ($parsed.w5addr.ok) { 'ok' } else { 'missing' })") `
        ("OpenCL ICD: $($parsed.icd_count), w5addr: $(if ($parsed.w5addr.ok) { 'ok' } else { 'отсутствует' })")
    if ($parsed.missing_deps -and $parsed.missing_deps.Count -gt 0) {
        say '' ''
        say "Recommendations:" "Рекомендации:"
        foreach ($d in $parsed.missing_deps) {
            if ($d.code -eq 'basic_display_adapter') { $reportedBasic = $true }
            $line = "  [$($d.severity)] $($d.code): $($d.summary)"
            if ($d.url) { $line += " | $($d.url)" }
            if ($d.command) { $line += " | $($d.command)" }
            if ($d.severity -eq 'warn' -or $d.severity -eq 'error') {
                Write-Host $line -ForegroundColor Yellow
            } else {
                Write-Host $line
            }
        }
    } else {
        say "No missing dependencies detected." "Недостающие зависимости не обнаружены."
    }
} else {
    warn "Could not parse --probe-env --json output (older binary?)." `
         "Не удалось разобрать вывод --probe-env --json (старый бинарник?)."
}

# EN: Read-only Win32_VideoController inspection for Basic Display Adapter or broken driver code.
# RU: Проверка Win32_VideoController только на чтение: базовый адаптер или ошибка драйвера.
$adapters = @()
try {
    $adapters = @(Get-CimInstance -ClassName Win32_VideoController -ErrorAction Stop)
} catch {
    try { $adapters = @(Get-WmiObject -Class Win32_VideoController -ErrorAction Stop) } catch { $adapters = @() }
}

foreach ($a in $adapters) {
    $name = [string]$a.Name
    $errCode = 0
    try { $errCode = [int]$a.ConfigManagerErrorCode } catch {}
    $isBasic = ($name -match 'Microsoft Basic Display') -or ([string]$a.PNPDeviceID -match 'VEN_1414')
    if (($isBasic -and -not $reportedBasic) -or $errCode -ne 0) {
        warn "Display adapter issue: $name (ConfigManagerErrorCode=$errCode)" `
             "Проблема с видеоадаптером: $name (ConfigManagerErrorCode=$errCode)"
        say "  Install the official vendor GPU driver manually (no automatic kernel-driver install is performed):" `
            "  Установите официальный драйвер GPU вручную (автоматическая установка драйверов ядра не выполняется):"
        say "    NVIDIA: https://www.nvidia.com/drivers" "    NVIDIA: https://www.nvidia.com/drivers"
        say "    AMD:    https://www.amd.com/support" "    AMD:    https://www.amd.com/support"
        say "    Intel:  https://www.intel.com/download-center" "    Intel:  https://www.intel.com/download-center"
    }
}

exit 0
