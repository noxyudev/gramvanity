// EN: gramvanity (OpenCL): finds seed phrases whose TON wallet addresses match target patterns.
// EN: Wallets:
// EN:   w5         W5 = v5r1 (Keeper, My Wallet): the phrase is one BIP39 or TON mnemonic.
// EN:   tg-wallet  WalletTg (Telegram Wallet): the phrase is 24 words = two independent BIP39-12
// EN:              halves; words 1-12 ("anchor") define the address and are the key the contract is
// EN:              deployed with, words 13-24 ("signing") are the key Telegram Wallet signs with;
// EN:              wallets are activated (deploy + key rotation) with verify-go/w5addr activate.
// RU: gramvanity (OpenCL): ищет seed-фразы, адреса кошельков TON которых совпадают с шаблонами.
// RU: Кошельки:
// RU:   w5         W5 = v5r1 (Keeper, My Wallet): фраза — одна мнемоника BIP39 или TON.
// RU:   tg-wallet  WalletTg (Telegram Wallet): фраза из 24 слов = две независимые половины BIP39-12;
// RU:              слова 1-12 ("якорь") задают адрес и являются ключом, с которым разворачивается
// RU:              контракт, слова 13-24 ("подпись") — ключ, которым подписывает Telegram Wallet;
// RU:              кошельки активируются (deploy + смена ключа) через verify-go/w5addr activate.
// EN:
// EN: Platforms: Linux and Windows with any OpenCL 1.2 GPU (NVIDIA, AMD, Intel).
// EN: GPU: PBKDF2-HMAC-SHA512 (+ SLIP-10 m/44'/607'/0' for BIP39) in kernel.cl, Ed25519 public keys
// EN:      in ed25519_gpu.cl (fixed-base scalar multiplication, ref10 field arithmetic).
// EN: CPU: wallet address and target check on all threads; every hit is derived again on the CPU
// EN:      (Monocypher + ed25519-donna) and both keys must match the GPU result.
// RU: Платформы: Linux и Windows с любым GPU OpenCL 1.2 (NVIDIA, AMD, Intel).
// RU: GPU: PBKDF2-HMAC-SHA512 (+ SLIP-10 m/44'/607'/0' для BIP39) в kernel.cl, публичные ключи
// RU:      Ed25519 в ed25519_gpu.cl (умножение на фиксированную базу, арифметика поля ref10).
// RU: CPU: адрес кошелька и проверка целей на всех потоках; каждый хит заново выводится на CPU
// RU:      (Monocypher + ed25519-donna), и оба ключа должны совпасть с результатом GPU.
// EN:
// EN: Targets: one run can search several target blocks. A target matches when one of its prefix
// EN: patterns (if any) matches right after the form tag AND one of its suffix patterns (if any)
// EN: matches at the end (--match or accepts a match in either group). Runs without --target have
// EN: one implicit target. --mode/--form/--net are global.
// RU: Цели: один запуск может искать несколько блоков целей. Цель совпадает, когда один из её
// RU: шаблонов префикса (если есть) совпадает сразу после тега формы И один из её шаблонов окончания
// RU: (если есть) совпадает в конце (--match or принимает совпадение в любой группе). Запуск без
// RU: --target имеет одну неявную цель. --mode/--form/--net глобальны.
// EN:
// EN: Two search modes:
// EN:   random (--random):       every candidate gets fresh entropy from the OS CSPRNG.
// EN:   deterministic (default): index -> entropy = HMAC-SHA512(searchKey, "svDET1"|mode|be64 index).
// EN:     The 32-byte searchKey comes from the OS CSPRNG and lives only in the checkpoint file
// EN:     (mode 600), never in argv or logs. Same key + same index = same candidate, so a search can
// EN:     be stopped (Ctrl+C, console close, crash) and resumed with --resume without gaps or lost
// EN:     work. In tg-wallet mode the signing half of a hit uses a separate entropy domain.
// RU: Два режима поиска:
// RU:   случайный (--random):             каждый кандидат получает свежую энтропию от CSPRNG ОС.
// RU:   детерминированный (по умолчанию): индекс -> энтропия = HMAC-SHA512(ключ, "svDET1"|режим|be64).
// RU:     32-байтовый ключ поиска берётся из CSPRNG ОС и живёт только в файле checkpoint (режим 600),
// RU:     никогда в argv или логах. Тот же ключ + индекс = тот же кандидат, поэтому поиск можно
// RU:     остановить (Ctrl+C, закрытие консоли, крэш) и продолжить через --resume без пропусков и
// RU:     потери работы. В режиме tg-wallet подписывающая половина хита использует отдельный домен.
// EN:
// EN: Results: every run gets one job folder (default ../results/job-<date>-<time>/) that holds the
// EN: hit files, the checkpoint and the stop report. A hit file is named
// EN: hit-<target>[-<target>...]-<index>.txt. Seed phrases are never printed to stdout; in the
// EN: default deterministic mode even the hit files store the search key + index instead of the
// EN: phrase (recover it with --derive/--reveal). Use --random to opt out of deterministic search;
// EN: such a run stores the phrase in its hit files and cannot resume.
// RU: Результаты: каждый запуск получает одну папку задания (по умолчанию ../results/job-<дата>-<время>/),
// RU: в которой лежат hit-файлы, checkpoint и stop-отчёт. Hit-файл называется
// RU: hit-<цель>[-<цель>...]-<индекс>.txt. Seed-фразы никогда не печатаются в stdout; в
// RU: детерминированном режиме по умолчанию даже hit-файлы хранят ключ поиска и индекс вместо фразы
// RU: (восстановить её можно через --derive/--reveal). --random отключает детерминированный поиск:
// RU: такой запуск хранит фразу в hit-файлах и не может быть продолжен.
// EN:
// EN: This file ties the modules together: option parsing and validation, the CPU-only utility modes
// EN: (--checkpoint-info, --checkpoint-fix, --reveal, --derive), the search setup and the batch loop.
// RU: Этот файл связывает модули: разбор и проверку параметров, служебные режимы только на CPU
// RU: (--checkpoint-info, --checkpoint-fix, --reveal, --derive), подготовку поиска и цикл пакетов.

#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "pattern.h"
#include "crypto.h"
#include "detsearch.h"
#include "addresses.h"
#include "backend.h"
#include "device.h"
#include "hwprobe.h"
#include "gpulock.h"
#include "stats.h"
#include "checkpoint.h"
#include "hits.h"
#include "json.h"
#include "status.h"
#include "control.h"
#include "runlock.h"
#include "worker_pool.h"
#include "scheduler.h"
#include "search.h"
#include "selftest.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "third_party/monocypher/monocypher.h"

typedef struct {
    int slot;
    int dev_idx;
    PhysicalDevice phys;
    const ComputeBackend *be;
    ComputeContext *ctx;
    BackendDeviceDesc live;
    int is_gpu;
    int has_err;
    char err_msg[512];
    uint32_t batch_n;
    uint64_t phrases;
    double last_iter_time;
    thread_t thread;
    int started;
} WorkerCtx;

static const ComputeBackend *g_be = &g_backend_opencl;
static ComputeContext *g_ctx;
static BackendDeviceDesc g_dev;
static PhysicalDevice g_phys;
static PhysicalDevice g_all_pdevs[MAX_PHYS_DEVICES];
static int g_all_npdevs;
static int g_sel_idx[MAX_PHYS_DEVICES];
static int g_n_sel;
static GpuLock g_glocks[MAX_PHYS_DEVICES];
static char g_gpu_lock_paths[MAX_PHYS_DEVICES][4096];
static WorkerCtx g_workers[MAX_WORKERS];
static int g_n_workers;
static int g_n_gpu_workers;
static int g_feeder_threads = 1;
static int g_cpu_worker_threads = 1;
static HostPool *g_feeder_pool;
static RangeScheduler g_sched;
static int g_workers_stopped;
static ProbeReport g_probes;
static int g_start_be_idx;
static int g_real_search;
static char g_devkey[512];

// EN: Per-worker power limit: after `busy` seconds of work, sleep in 100 ms slices so the
// EN: device stays busy opt.power percent of wall time while keeping stop signals responsive.
// RU: Поворкерное ограничение мощности: после `busy` с работы спим срезами по 100 мс, чтобы
// RU: устройство было занято opt.power процентов времени и быстро реагировало на остановку.
static void worker_power_pause(double busy) {
    if (busy <= 0) return;
    double slept = 0.0;
    while (!g_stop && !g_ctrl_stop && !sched_stop_requested(&g_sched)) {
        int cur_p = __atomic_load_n(&opt.power, __ATOMIC_RELAXED);
        if (cur_p >= 100) break;
        if (cur_p < 1) cur_p = 1;
        double target_idle = busy * (100.0 - (double)cur_p) / (double)cur_p;
        double rem = target_idle - slept;
        if (rem <= 0.0) break;
        double s = rem > 0.1 ? 0.1 : rem;
        sleep_ms((int)(s * 1000.0 + 0.5));
        slept += s;
    }
}

// ---------------------------------------------------------------- command line

// EN: Pre-scan for --lang so that even the messages of option validation and --help use the
// EN: language the user asked for, wherever --lang appears on the line.
// RU: Предварительный поиск --lang, чтобы даже сообщения проверки параметров и --help использовали
// RU: запрошенный язык, где бы --lang ни стоял в командной строке.
static void lang_prescan(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--lang") && i + 1 < argc) lang_set(argv[++i]);
        else if (!strncmp(argv[i], "--lang=", 7)) lang_set(argv[i] + 7);
    }
}

// EN: Parses argv into opt and the target/pattern tables. Every option keeps its exact CLI position
// EN: semantics: target options inside a --target block modify that target, outside it they set the
// EN: global defaults (which targets_prepare() applies to every target without own values).
// RU: Разбирает argv в opt и таблицы целей/шаблонов. Каждый параметр сохраняет свою позиционную
// RU: семантику: параметры внутри блока --target меняют эту цель, вне его задают глобальные значения
// RU: по умолчанию (их targets_prepare() применяет ко всем целям без собственных значений).
static void parse_args(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
#define NEXT() (i + 1 < argc ? argv[++i] : \
    (die(tr("missing value for %s", "не указано значение для %s"), a), ""))
        if (!strcmp(a, "--target")) {
            Target *t = new_target();
            targets_declared = 1;
            cur_target = n_targets - 1;
            if (i + 1 < argc && argv[i + 1][0] && argv[i + 1][0] != '-') {
                const char *name = argv[++i];
                target_label_normalize(name, t->label, sizeof t->label);
                target_slug(t->label, t->given_name, sizeof t->given_name);
                t->name_given = 1;
            }
        } else if (!strcmp(a, "--suffix")) {
            if (cur_target >= 0) target_add_patterns(&targets[cur_target], 0, NEXT());
            else { strlist_add_csv(&g_suffix, NEXT()); opt.set_suffix = 1; }
        } else if (!strcmp(a, "--prefix")) {
            if (cur_target >= 0) target_add_patterns(&targets[cur_target], 1, NEXT());
            else { strlist_add_csv(&g_prefix, NEXT()); opt.set_prefix = 1; }
        } else if (!strcmp(a, "--exclude")) {
            if (cur_target >= 0) target_add_excludes(&targets[cur_target], NEXT());
            else { strlist_add_csv(&g_exclude, NEXT()); opt.set_exclude = 1; }
        } else if (!strcmp(a, "--mode")) {
            const char *m = NEXT();
            if (!strcmp(m, "bip39-12")) opt.mode = BIP12;
            else if (!strcmp(m, "bip39-24")) opt.mode = BIP24;
            else if (!strcmp(m, "ton-24")) opt.mode = TON24;
            else if (!strcmp(m, "tg-wallet")) opt.mode = TG;
            else die(tr("mode: bip39-12 | bip39-24 | ton-24 | tg-wallet",
                        "режим: bip39-12 | bip39-24 | ton-24 | tg-wallet"));
            opt.set_mode = 1;
        } else if (!strcmp(a, "--net")) {
            const char *v = NEXT();
            if (!strcmp(v, "mainnet")) opt.testnet = 0;
            else if (!strcmp(v, "testnet")) opt.testnet = 1;
            else die(tr("net: mainnet | testnet", "сеть: mainnet | testnet"));
            opt.set_net = 1;
        } else if (!strcmp(a, "--form")) {
            const char *f = NEXT();
            if (!strcmp(f, "uq")) opt.form = FORM_UQ;
            else if (!strcmp(f, "eq")) opt.form = FORM_EQ;
            else if (!strcmp(f, "both")) opt.form = FORM_BOTH;
            else die(tr("form: uq | eq | both", "форма: uq | eq | both"));
            opt.set_form = 1;
        } else if (!strcmp(a, "--lang")) {
            const char *l = NEXT();
            if (!lang_set(l))
                die(tr("unsupported language '%s' (expected en or ru)",
                       "неподдерживаемый язык '%s' (ожидается en или ru)"), l);
        } else if (!strncmp(a, "--lang=", 7)) {
            if (!lang_set(a + 7))
                die(tr("unsupported language '%s' (expected en or ru)",
                       "неподдерживаемый язык '%s' (ожидается en или ru)"), a + 7);
        } else if (!strcmp(a, "--ignore-case")) {
            if (cur_target >= 0) {
                targets[cur_target].ignore_case_given = 1;
                targets[cur_target].ignore_case = 1;
            } else {
                opt.ignore_case = 1;
                opt.set_case = 1;
            }
        } else if (!strcmp(a, "--match")) {
            const char *m = NEXT();
            int orv;
            if (!strcmp(m, "and")) orv = 0;
            else if (!strcmp(m, "or")) orv = 1;
            else die(tr("match: and | or", "сопоставление: and | or"));
            if (cur_target >= 0) {
                targets[cur_target].match_given = 1;
                targets[cur_target].match_or = orv;
            } else {
                opt.match_or = orv;
                opt.set_match = 1;
            }
        } else if (!strcmp(a, "--threads")) {
            uint64_t nv = 0;
            if (parse_u64(NEXT(), &nv) || nv > 1024)
                die_reason("usage_error", tr("--threads: expected an integer in 0..1024",
                                             "--threads: ожидается целое число в диапазоне 0..1024"));
            opt.threads = (int)nv;
        }
        else if (!strcmp(a, "--all-patterns")) {
            if (cur_target >= 0) {
                targets[cur_target].all_patterns_given = 1;
                targets[cur_target].all_patterns = 1;
            } else {
                opt.all_patterns = 1;
                opt.set_all_patterns = 1;
            }
        }
        else if (!strcmp(a, "--power")) {
            uint64_t nv = 0;
            if (parse_u64(NEXT(), &nv) || nv < 1 || nv > 100)
                die_reason("usage_error", tr("--power: expected 1..100 (percent, 100 = no limit)",
                                             "--power: ожидается 1..100 (проценты, 100 = без ограничения)"));
            opt.power = (int)nv;
        }
        else if (!strcmp(a, "--priority")) {
            const char *ps = NEXT();
            int pr = platform_parse_priority(ps);
            if (pr < 0)
                die_reason("usage_error", tr("--priority: expected below, normal, above or high",
                                             "--priority: ожидается below, normal, above или high"));
            opt.priority = pr;
            opt.set_priority = 1;
        }
        else if (!strcmp(a, "--count")) {
            uint64_t nv;
            if (parse_u64(NEXT(), &nv) || !nv)
                die(tr("--count must be a positive number", "--count должен быть положительным числом"));
            if (cur_target >= 0) {
                targets[cur_target].count_given = 1;
                targets[cur_target].count = nv;
            } else {
                opt.count_given = 1;
                opt.count = nv;
            }
        } else if (!strcmp(a, "--out")) {
            const char *d = NEXT();
            if (cur_target >= 0) {
                snprintf(targets[cur_target].out_dir, sizeof targets[cur_target].out_dir, "%s", d);
                targets[cur_target].out_given = 1;
                opt.set_any_target_out = 1;
            } else {
                snprintf(opt.out_dir, sizeof opt.out_dir, "%s", d);
                opt.out_given = 1;
            }
        } else if (!strcmp(a, "--bench")) {
            const char *bs = NEXT();
            unsigned char b0 = (unsigned char)bs[0];
            int bad_head = !((b0 >= '0' && b0 <= '9') || b0 == '.') ||
                           (b0 == '0' && (bs[1] == 'x' || bs[1] == 'X'));
            char *end = NULL;
            errno = 0;
            double bv = bad_head ? 0.0 : strtod(bs, &end);
            if (bad_head || !end || *end != 0 || errno == ERANGE || !isfinite(bv) || bv <= 0.0)
                die_reason("usage_error", tr("--bench: expected a positive number of seconds",
                                             "--bench: ожидается положительное число секунд"));
            opt.bench = bv;
            opt.set_bench = 1;
        }
        else if (!strcmp(a, "--dump")) {
            uint64_t nv = 0;
            if (parse_u64(NEXT(), &nv) || nv == 0 || nv > (uint64_t)INT_MAX)
                die_reason("usage_error", tr("--dump: expected a positive integer count",
                                             "--dump: ожидается положительное целое число"));
            opt.dump = (int)nv;
            snprintf(opt.dump_file, sizeof opt.dump_file, "%s", NEXT());
            opt.set_dump = 1;
        }
        else if (!strcmp(a, "--verify")) opt.verify = 1;
        else if (!strcmp(a, "--no-verify")) opt.verify = 0;
        else if (!strcmp(a, "--device")) {
            uint64_t nv = 0;
            if (parse_u64(NEXT(), &nv) || nv > 1024)
                die_reason("usage_error", tr("--device: expected a non-negative integer index",
                                             "--device: ожидается неотрицательный целый индекс"));
            opt.device = (int)nv;
            opt.set_device = 1;
        }
        else if (!strcmp(a, "--devices")) {
            const char *ds = NEXT();
            if (!ds[0] || strlen(ds) >= sizeof opt.devices_spec)
                die_reason("usage_error", tr("--devices: empty or too-long specification",
                                             "--devices: пустой или слишком длинный список устройств"));
            snprintf(opt.devices_spec, sizeof opt.devices_spec, "%s", ds);
            opt.set_devices = 1;
        } else if (!strcmp(a, "--cpu-threads")) {
            uint64_t ct = 0;
            if (parse_u64(NEXT(), &ct) || ct > 1024)
                die_reason("usage_error", tr("--cpu-threads: expected an integer in 0..1024",
                                             "--cpu-threads: ожидается целое число в диапазоне 0..1024"));
            opt.cpu_threads = (int)ct;
            opt.set_cpu_threads = 1;
        } else if (!strcmp(a, "--no-cpu-fallback")) {
            opt.no_cpu_fallback = 1;
        } else if (!strcmp(a, "--backend")) {
            const char *bn = NEXT();
            int bk = device_parse_backend(bn);
            if (bk < 0)
                die_reason("usage_error", tr("--backend: expected auto, cuda, opencl or cpu",
                                             "--backend: ожидается auto, cuda, opencl или cpu"));
            opt.backend = bk;
            opt.set_backend = 1;
        } else if (!strcmp(a, "--probe-backend")) {
            opt.probe_backend = 1;
            snprintf(opt.probe_backend_name, sizeof opt.probe_backend_name, "%s", NEXT());
        } else if (!strcmp(a, "--probe-env")) opt.probe_env = 1;
        else if (!strcmp(a, "--list-devices")) opt.list_devices = 1;
        // EN: --run-lock is an accepted no-op (docs/ui.md section 4): kept for CLI
        // EN: compatibility, it neither enables nor disables the OS GPU lock or the
        // EN: best-effort <job>/run.lock snapshot, which every real search writes anyway.
        // EN: set_run_lock is still recorded so --pattern-info rejects it explicitly.
        // RU: --run-lock принимается как no-op (docs/ui.md раздел 4): оставлен для
        // RU: совместимости CLI, он не включает и не выключает ни блокировку GPU на уровне
        // RU: ОС, ни best-effort snapshot <job>/run.lock, который каждый реальный поиск
        // RU: пишет и так. set_run_lock фиксируется, чтобы --pattern-info отклонял его явно.
        else if (!strcmp(a, "--run-lock")) opt.set_run_lock = 1;
        else if (!strcmp(a, "--status")) {
            const char *p = NEXT();
            if (!p[0] || strlen(p) >= sizeof opt.status_path)
                die_reason("usage_error", tr("--status: empty or too-long path",
                                             "--status: пустой или слишком длинный путь"));
            snprintf(opt.status_path, sizeof opt.status_path, "%s", p);
            opt.set_status = 1;
        } else if (!strcmp(a, "--status-interval")) {
            uint64_t iv;
            if (parse_u64(NEXT(), &iv) || iv < 100 || iv > 3600000)
                die_reason("usage_error", tr("--status-interval: expected an integer in 100..3600000 (ms)",
                                             "--status-interval: ожидается целое число в диапазоне 100..3600000 (мс)"));
            opt.status_interval = (int)iv;
            opt.status_interval_given = 1;
        } else if (!strcmp(a, "--control")) {
            const char *p = NEXT();
            if (!p[0] || strlen(p) >= sizeof opt.control_path)
                die_reason("usage_error", tr("--control: empty or too-long path",
                                             "--control: пустой или слишком длинный путь"));
            snprintf(opt.control_path, sizeof opt.control_path, "%s", p);
            opt.set_control = 1;
        } else if (!strcmp(a, "--targets-file")) {
            const char *p = NEXT();
            if (!p[0] || strlen(p) >= sizeof opt.targets_file)
                die_reason("usage_error", tr("--targets-file: empty or too-long path",
                                             "--targets-file: пустой или слишком длинный путь"));
            snprintf(opt.targets_file, sizeof opt.targets_file, "%s", p);
            opt.set_targets_file = 1;
        } else if (!strcmp(a, "--pattern-info")) opt.pattern_info = 1;
        else if (!strcmp(a, "--json")) opt.json = 1;
        else if (!strcmp(a, "--start-offset")) {
            if (parse_u64(NEXT(), &opt.start_offset))
                die(tr("--start-offset must be a number in [0, 2^64-1]",
                       "--start-offset должен быть числом в диапазоне [0, 2^64-1]"));
            opt.start_given = 1;
        } else if (!strcmp(a, "--tries")) {
            if (parse_u64(NEXT(), &opt.tries) || !opt.tries)
                die(tr("--tries must be a positive number", "--tries должен быть положительным числом"));
            opt.tries_given = 1;
        } else if (!strcmp(a, "--checkpoint")) { snprintf(opt.checkpoint, sizeof opt.checkpoint, "%s", NEXT()); opt.set_checkpoint = 1; }
        else if (!strcmp(a, "--resume")) { snprintf(opt.resume, sizeof opt.resume, "%s", NEXT()); opt.set_resume = 1; }
        else if (!strcmp(a, "--checkpoint-interval")) {
            uint64_t nv = 0;
            if (parse_u64(NEXT(), &nv) || nv < 1 || nv > 86400ULL * 365ULL)
                die_reason("usage_error", tr("--checkpoint-interval: expected an integer in 1..31536000 (seconds)",
                                             "--checkpoint-interval: ожидается целое число в диапазоне 1..31536000 (секунды)"));
            opt.checkpoint_interval = (int)nv;
            opt.set_checkpoint_interval = 1;
        } else if (!strcmp(a, "--stop-after")) {
            if (parse_u64(NEXT(), &opt.stop_after) || !opt.stop_after)
                die(tr("--stop-after must be a positive number", "--stop-after должен быть положительным числом"));
            opt.set_stop_after = 1;
        } else if (!strcmp(a, "--random")) opt.random_mode = 1;
        else if (!strcmp(a, "--derive")) {
            snprintf(opt.derive_key, sizeof opt.derive_key, "%s", NEXT());
            if (parse_u64(NEXT(), &opt.derive_index))
                die(tr("--derive index must be a number", "индекс --derive должен быть числом"));
            opt.set_derive = 1;
        } else if (!strcmp(a, "--reveal")) {
            snprintf(opt.reveal_file, sizeof opt.reveal_file, "%s", NEXT());
            if (parse_u64(NEXT(), &opt.reveal_index))
                die(tr("--reveal index must be a number", "индекс --reveal должен быть числом"));
            opt.set_reveal = 1;
        } else if (!strcmp(a, "--checkpoint-info")) { opt.checkpoint_info = 1; snprintf(opt.checkpoint, sizeof opt.checkpoint, "%s", NEXT()); }
        else if (!strcmp(a, "--checkpoint-fix")) { opt.checkpoint_fix = 1; snprintf(opt.checkpoint, sizeof opt.checkpoint, "%s", NEXT()); }
        else if (!strcmp(a, "--checkpoint-merge")) opt.checkpoint_merge = 1;
        else if (!strcmp(a, "--in")) {
            const char *v = NEXT();
            if (opt.n_merge_ins >= CHECKPOINT_MERGE_MAX_IN)
                die(tr("too many --in inputs (max 64)", "слишком много входов --in (максимум 64)"));
            opt.merge_ins[opt.n_merge_ins++] = v;
        }
        else if (!strcmp(a, "--selftest-det")) opt.selftest_det = 1;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) usage(0);
        else usage(1);
#undef NEXT
    }
}

// EN: Fail-closed ASCII path validation (docs/ui.md section 7.1).
// RU: Fail-closed проверка ASCII-путей (docs/ui.md раздел 7.1).
static void check_path_ascii(const char *path, const char *flag) {
    if (path && path[0] && !gpulock_path_ascii(path))
        die_reason("usage_error", tr("non-ASCII path for %s: %s", "не-ASCII путь для %s: %s"), flag, path);
}

// EN: Cross-option validation after parsing (before any state is built).
// RU: Проверка сочетаний параметров после разбора (до создания какого-либо состояния).
static void validate_args(void) {
    if (opt.threads < 1) opt.threads = 1;
    if (opt.power < 1 || opt.power > 100)
        die_reason("usage_error", tr("--power: expected 1..100 (percent, 100 = no limit)",
                                     "--power: ожидается 1..100 (проценты, 100 = без ограничения)"));
    if (opt.status_interval_given && !opt.set_status)
        die_reason("usage_error", tr("--status-interval requires --status",
                                     "--status-interval требует --status"));
    if (opt.set_device && opt.set_devices)
        die_reason("usage_error", tr("--device and --devices are mutually exclusive",
                                     "--device и --devices нельзя указывать одновременно"));
    if (opt.probe_backend) {
        if (opt.probe_env || opt.pattern_info || opt.selftest_det || opt.list_devices || opt.checkpoint_info ||
            opt.checkpoint_fix || opt.checkpoint_merge || opt.n_merge_ins || opt.set_reveal ||
            opt.set_derive || opt.set_resume || opt.set_status || opt.status_interval_given ||
            opt.set_control || opt.set_targets_file || opt.set_priority || opt.set_run_lock || opt.set_bench || opt.set_dump ||
            opt.random_mode || opt.tries_given || opt.set_stop_after || opt.start_given ||
            opt.out_given || opt.set_any_target_out || opt.set_checkpoint ||
            opt.set_checkpoint_interval || opt.set_backend || opt.set_device ||
            opt.set_devices || opt.set_cpu_threads || opt.no_cpu_fallback)
            die_reason("usage_error",
                       tr("--probe-backend cannot be combined with run or other utility flags",
                          "--probe-backend нельзя сочетать с флагами запуска или других служебных режимов"));
    }
    if (opt.probe_env) {
        if (opt.probe_backend || opt.pattern_info || opt.selftest_det || opt.list_devices || opt.checkpoint_info ||
            opt.checkpoint_fix || opt.checkpoint_merge || opt.n_merge_ins || opt.set_reveal ||
            opt.set_derive || opt.set_resume || opt.set_status || opt.status_interval_given ||
            opt.set_control || opt.set_targets_file || opt.set_priority || opt.set_run_lock || opt.set_bench || opt.set_dump ||
            opt.random_mode || opt.tries_given || opt.set_stop_after || opt.start_given ||
            opt.out_given || opt.set_any_target_out || opt.set_checkpoint ||
            opt.set_checkpoint_interval || opt.set_backend || opt.set_device ||
            opt.set_devices || opt.set_cpu_threads || opt.no_cpu_fallback ||
            opt.set_mode || opt.set_form || opt.set_net || opt.set_prefix || opt.set_suffix || opt.set_exclude ||
            opt.set_case || opt.set_match || opt.set_all_patterns || opt.count_given || targets_declared)
            die_reason("usage_error",
                       tr("--probe-env cannot be combined with run or other utility flags",
                          "--probe-env нельзя сочетать с флагами запуска или других служебных режимов"));
    }
    if (opt.pattern_info) {
        // EN: docs/ui.md section 4.1: every run-only or other-utility flag is rejected when
        // EN: explicitly supplied, even if its value equals a default (--json is a no-op).
        // RU: docs/ui.md раздел 4.1: все флаги запуска и других служебных режимов отклоняются,
        // RU: если явно указаны, даже со значением по умолчанию (--json — no-op).
        if (opt.set_resume || opt.set_status || opt.status_interval_given || opt.set_control ||
            opt.set_targets_file || opt.set_priority ||
            opt.set_run_lock || opt.set_bench || opt.set_dump || opt.list_devices ||
            opt.random_mode || opt.tries_given || opt.set_stop_after || opt.start_given ||
            opt.out_given || opt.set_any_target_out || opt.set_checkpoint ||
            opt.set_checkpoint_interval || opt.checkpoint_info || opt.checkpoint_fix ||
            opt.checkpoint_merge || opt.n_merge_ins || opt.set_reveal || opt.set_derive ||
            opt.selftest_det || opt.probe_backend || opt.probe_env || opt.set_backend ||
            opt.set_devices || opt.set_cpu_threads || opt.no_cpu_fallback)
            die_reason("usage_error",
                       tr("--pattern-info cannot be combined with run or other utility flags",
                          "--pattern-info нельзя сочетать с флагами запуска или других служебных режимов"));
    }
    int cpu_util = opt.selftest_det || opt.checkpoint_info || opt.checkpoint_fix ||
                   opt.checkpoint_merge || opt.n_merge_ins || opt.set_reveal ||
                   opt.set_derive || opt.pattern_info || opt.probe_backend || opt.probe_env;
    if (opt.set_targets_file && !opt.set_control)
        die_reason("usage_error", tr("--targets-file requires --control",
                                     "--targets-file требует --control"));
    if ((opt.set_status || opt.set_control || opt.set_targets_file) &&
        (opt.set_bench || opt.set_dump || opt.random_mode || opt.list_devices || cpu_util))
        die_reason("usage_error",
                   tr("--status, --control and --targets-file are only supported for a normal deterministic search",
                      "--status, --control и --targets-file поддерживаются только для обычного детерминированного поиска"));
    if (opt.json && (!opt.list_devices && !opt.checkpoint_info && !opt.set_reveal &&
                     !opt.set_derive && !opt.pattern_info && !opt.probe_backend && !opt.probe_env))
        die_reason("usage_error",
                   tr("--json is only supported with --list-devices, --probe-backend, --probe-env, --checkpoint-info, --reveal, --derive or --pattern-info",
                      "--json поддерживается только с --list-devices, --probe-backend, --probe-env, --checkpoint-info, --reveal, --derive или --pattern-info"));
    if (opt.json && (opt.selftest_det || opt.checkpoint_fix || opt.checkpoint_merge ||
                     opt.set_bench || opt.set_dump || opt.random_mode || opt.set_resume))
        die_reason("usage_error",
                   tr("--json cannot be combined with non-JSON modes",
                      "--json нельзя сочетать с режимами без JSON-вывода"));
    if (opt.random_mode && (opt.start_given || opt.tries_given || opt.checkpoint[0] || opt.resume[0]))
        die_reason("usage_error", tr("--random cannot be combined with --start-offset, --tries, --checkpoint or --resume",
                                     "--random нельзя сочетать с --start-offset, --tries, --checkpoint или --resume"));
    if (opt.random_mode && opt.stop_after)
        die_reason("usage_error", tr("--random cannot be combined with --stop-after (it counts deterministic indices)",
                                     "--random нельзя сочетать с --stop-after (он считает детерминированные индексы)"));
    // EN: --in belongs to --checkpoint-merge only; a lone flag must not be silently ignored
    // RU: --in принадлежит только --checkpoint-merge; одиночный флаг не должен молча игнорироваться
    if (opt.n_merge_ins && !opt.checkpoint_merge)
        die_reason("usage_error", tr("--in is only valid together with --checkpoint-merge",
                                     "--in допустим только вместе с --checkpoint-merge"));
    if (opt.checkpoint_merge && !opt.n_merge_ins)
        die_reason("usage_error", tr("--checkpoint-merge needs at least one --in input (see --help)",
                                     "--checkpoint-merge нужен хотя бы один вход --in (см. --help)"));
    if (opt.testnet && opt.mode != TG && !opt.resume[0])
        die_reason("usage_error", tr("--net testnet is only supported for --mode tg-wallet",
                                     "--net testnet поддерживается только с --mode tg-wallet"));
    // EN: ASCII check for explicit CLI paths (docs/ui.md section 7.1)
    // RU: проверка ASCII для явно заданных путей CLI (docs/ui.md раздел 7.1)
    if (opt.out_given) check_path_ascii(opt.out_dir, "--out");
    for (int i = 0; i < n_targets; i++)
        if (targets[i].out_given) check_path_ascii(targets[i].out_dir, "--out");
    if (opt.checkpoint[0])
        check_path_ascii(opt.checkpoint, opt.checkpoint_info ? "--checkpoint-info"
                                         : opt.checkpoint_fix ? "--checkpoint-fix"
                                                              : "--checkpoint");
    if (opt.resume[0]) check_path_ascii(opt.resume, "--resume");
    if (opt.dump_file[0]) check_path_ascii(opt.dump_file, "--dump");
    if (opt.reveal_file[0]) check_path_ascii(opt.reveal_file, "--reveal");
    if (opt.set_status) check_path_ascii(opt.status_path, "--status");
    if (opt.set_control) check_path_ascii(opt.control_path, "--control");
    if (opt.set_targets_file) check_path_ascii(opt.targets_file, "--targets-file");
    for (int i = 0; i < opt.n_merge_ins; i++)
        check_path_ascii(opt.merge_ins[i], "--in");
}

// ---------------------------------------------------------------- CPU-only utility modes

// EN: --pattern-info: CPU-only JSON estimate of the parsed targets (docs/ui.md section 4.1).
// EN: No GPU, no GPU lock, no job folder, no checkpoint, no run.lock or status.json.
// EN: Unreachable prefixes yield possible=false rather than calling die().
// RU: --pattern-info: JSON-оценка разобранных целей только на CPU (docs/ui.md раздел 4.1).
// RU: Без GPU, блокировки GPU, папки задания, checkpoint, run.lock и status.json.
// RU: Недостижимые префиксы дают possible=false вместо вызова die().
static int cmd_pattern_info(void) {
    if (n_targets == 0 && g_prefix.n == 0 && g_suffix.n == 0)
        die_reason("usage_error", tr("--suffix or --prefix is required (see --help)",
                                     "нужен --suffix или --prefix (см. --help)"));
    if (n_targets == 0) new_target();
    targets_prepare();
    JsonBuf jb;
    jb_init(&jb);
    jb_printf(&jb, "{\"ok\":true,\"v\":1,\"mode\":");
    jb_string(&jb, MODE_NAME[opt.mode]);
    jb_printf(&jb, ",\"form\":\"%s\",\"net\":\"%s\",\"targets\":[",
              form_id(), opt.testnet ? "testnet" : "mainnet");
    int certain = 0;
    double log_miss = 0.0;
    for (int i = 0; i < n_targets; i++) {
        const Target *t = &targets[i];
        if (t->n_excl > 0 && (t->match_or || t->all_patterns || !t->n_pre || !t->n_suf))
            die_reason("usage_error",
                       tr("target \"%s\": --exclude requires both --prefix and --suffix with --match and (without --all-patterns)",
                          "цель \"%s\": --exclude требует одновременно --prefix и --suffix в режиме --match and (без --all-patterns)"),
                       t->name);
        int possible = 1;
        for (int k = 0; k < t->n_pre; k++)
            if (!pattern_possible(&t->pre[k])) { possible = 0; break; }
        double p = target_probability(t);
        if (p <= 0.0) possible = 0;
        double e = target_expected(t);
        if (p >= 1.0) certain = 1;
        else if (p > 0.0) log_miss += log1p(-p);
        jb_printf(&jb, "%s{\"id\":", i ? "," : "");
        jb_string(&jb, t->name);
        jb_printf(&jb, ",\"label\":");
        jb_string(&jb, t->label);
        jb_printf(&jb, ",\"prefix\":[");
        for (int k = 0; k < t->n_pre; k++) {
            if (k) jb_printf(&jb, ",");
            jb_string(&jb, t->pre[k].str);
        }
        jb_printf(&jb, "],\"suffix\":[");
        for (int k = 0; k < t->n_suf; k++) {
            if (k) jb_printf(&jb, ",");
            jb_string(&jb, t->suf[k].str);
        }
        if (t->n_excl > 0) {
            jb_printf(&jb, "],\"exclude\":[");
            for (int k = 0; k < t->n_excl; k++) {
                if (k) jb_printf(&jb, ",");
                jb_string(&jb, t->excl[k].str);
            }
        }
        jb_printf(&jb, "],\"ignore_case\":%s,\"match\":\"%s\",\"possible\":%s,\"probability\":%.6g,\"expected\":",
                  t->ignore_case ? "true" : "false", t->match_or ? "or" : "and",
                  possible ? "true" : "false", p);
        if (p > 0 && isfinite(e)) jb_printf(&jb, "%.0f", e);
        else jb_printf(&jb, "null");
        jb_printf(&jb, "}");
    }
    double combined = certain ? 1.0 : (log_miss < 0.0 ? -1.0 / expm1(log_miss) : INFINITY);
    jb_printf(&jb, "],\"combined_expected\":");
    if (isfinite(combined) && combined > 0) jb_printf(&jb, "%.0f}", combined);
    else jb_printf(&jb, "null}");
    if (!jb_ok(&jb)) {
        jb_free(&jb);
        die(tr("out of memory", "не хватает памяти"));
    }
    printf("%s\n", jb_text(&jb));
    jb_free(&jb);
    return 0;
}

// EN: --checkpoint-info: dump of a checkpoint file (without the secret key). The field labels stay
// EN: English on purpose: this output is machine-readable and is parsed by tests and scripts.
// RU: --checkpoint-info: дамп файла checkpoint (без секретного ключа). Названия полей намеренно
// RU: остаются английскими: этот вывод машиночитаем, его разбирают тесты и скрипты.
static int cmd_checkpoint_info(void) {
    struct Checkpoint in;
    char err[256];
    if (checkpoint_load(opt.checkpoint, &in, err, sizeof err)) die("%s: %s", opt.checkpoint, err);
    if (opt.json) {
        JsonBuf jb;
        jb_init(&jb);
        jb_printf(&jb, "{\"v\":1,\"mode\":");
        jb_string(&jb, MODE_NAME[in.mode]);
        jb_printf(&jb, ",\"form\":\"%s\",\"net\":\"%s\",\"job_dir\":",
                  form_id_from_flags(in.flags), (in.flags & 2) ? "testnet" : "mainnet");
        if (in.job_dir[0]) jb_string(&jb, in.job_dir);
        else jb_printf(&jb, "null");
        jb_printf(&jb, ",\"start\":\"%llu\",\"next\":\"%llu\",\"s1_next\":\"%llu\",\"end\":",
                  (unsigned long long)in.start, (unsigned long long)in.next,
                  (unsigned long long)in.s1_next);
        if (in.end) jb_printf(&jb, "\"%llu\"", (unsigned long long)in.end);
        else jb_printf(&jb, "null");
        jb_printf(&jb, ",\"done\":\"%llu\",\"unique_hits\":\"%llu\",\"verified\":\"%llu\",\"targets\":[",
                  (unsigned long long)in.done, (unsigned long long)in.unique_hits,
                  (unsigned long long)in.verified);
        for (uint32_t t = 0; t < in.n_targets; t++) {
            const CheckpointTarget *ct = &in.targets[t];
            jb_printf(&jb, "%s{\"id\":", t ? "," : "");
            jb_string(&jb, ct->name);
            jb_printf(&jb, ",\"label\":");
            jb_string(&jb, ct->label[0] ? ct->label : ct->name);
            jb_printf(&jb, ",\"count\":");
            if (ct->flags & 2) jb_printf(&jb, "\"%llu\"", (unsigned long long)ct->count);
            else jb_printf(&jb, "null");
            jb_printf(&jb, ",\"hits\":\"%llu\",\"out\":", (unsigned long long)ct->hits);
            if (ct->out[0]) jb_string(&jb, ct->out);
            else jb_printf(&jb, "null");
            jb_printf(&jb, ",\"ignore_case\":%s,\"match\":\"%s\",\"all_patterns\":%s,\"prefix\":[",
                      (ct->flags & 1) ? "true" : "false", (ct->flags & 4) ? "or" : "and",
                      (ct->flags & 8) ? "true" : "false");
            for (uint32_t k = 0; k < ct->n_prefix; k++) {
                jb_printf(&jb, "%s{\"pattern\":", k ? "," : "");
                jb_string(&jb, ct->prefix[k]);
                if (ct->pre_hits) jb_printf(&jb, ",\"hits\":\"%llu\"}", (unsigned long long)ct->pre_hits[k]);
                else jb_printf(&jb, ",\"hits\":null}");
            }
            jb_printf(&jb, "],\"suffix\":[");
            for (uint32_t k = 0; k < ct->n_suffix; k++) {
                jb_printf(&jb, "%s{\"pattern\":", k ? "," : "");
                jb_string(&jb, ct->suffix[k]);
                if (ct->suf_hits) jb_printf(&jb, ",\"hits\":\"%llu\"}", (unsigned long long)ct->suf_hits[k]);
                else jb_printf(&jb, ",\"hits\":null}");
            }
            if (ct->n_exclude > 0) {
                jb_printf(&jb, "],\"exclude\":[");
                for (uint32_t k = 0; k < ct->n_exclude; k++) {
                    if (k) jb_printf(&jb, ",");
                    jb_string(&jb, ct->exclude[k]);
                }
            }
            jb_printf(&jb, "]}");
        }
        jb_printf(&jb, "]}");
        checkpoint_free(&in);
        if (!jb_ok(&jb)) {
            jb_free(&jb);
            die(tr("out of memory", "не хватает памяти"));
        }
        printf("%s\n", jb_text(&jb));
        jb_free(&jb);
        return 0;
    }
    printf("checkpoint: %s\n  job folder: %s\n  mode %s, form %s%s\n", opt.checkpoint,
           in.job_dir[0] ? in.job_dir : "(not stored)", MODE_NAME[in.mode],
           form_name_from_flags(in.flags),
           in.mode == TG ? ((in.flags & 2) ? ", testnet" : ", mainnet") : "");
    printf("  targets (%u):\n", in.n_targets);
    for (uint32_t t = 0; t < in.n_targets; t++) {
        const CheckpointTarget *ct = &in.targets[t];
        printf("    %s: %llu hit(s), %s\n", ct->name, (unsigned long long)ct->hits,
               (ct->flags & 2) ? "count reached/limited" : "no count limit");
        if (ct->label[0] && strcmp(ct->label, ct->name)) printf("      label: %s\n", ct->label);
        if (ct->flags & 2) printf("      count: %llu\n", (unsigned long long)ct->count);
        if (ct->out[0]) printf("      out: %s\n", ct->out);
        if (ct->flags & 1) printf("      ignore case\n");
        if (ct->flags & 4) printf("      prefix OR suffix (--match or)\n");
        if (ct->flags & 8) printf("      --all-patterns (--count per pattern)\n");
        if (ct->n_prefix) {
            printf("      prefixes:");
            const char *isep = "";
            for (uint32_t k = 0; k < ct->n_prefix; k++) {
                char h[32] = "";
                if (ct->pre_hits) snprintf(h, sizeof h, " (%llu hit(s))", (unsigned long long)ct->pre_hits[k]);
                printf("%s \"%s\"%s", isep, ct->prefix[k], h);
                isep = ",";
            }
            printf("\n");
        }
        if (ct->n_suffix) {
            printf("      endings:");
            const char *isep = "";
            for (uint32_t k = 0; k < ct->n_suffix; k++) {
                char h[32] = "";
                if (ct->suf_hits) snprintf(h, sizeof h, " (%llu hit(s))", (unsigned long long)ct->suf_hits[k]);
                printf("%s \"%s\"%s", isep, ct->suffix[k], h);
                isep = ",";
            }
            printf("\n");
        }
        if (ct->n_exclude) {
            printf("      exclusions:");
            for (uint32_t k = 0; k < ct->n_exclude; k++)
                printf("%s \"%s\"", k ? "," : "", ct->exclude[k]);
            printf("\n");
        }
    }
    printf("  start index %llu, next index %llu (resume point), stage-1 frontier %llu\n",
           (unsigned long long)in.start, (unsigned long long)in.next, (unsigned long long)in.s1_next);
    if (in.end) printf("  range end: %llu (exclusive)\n", (unsigned long long)in.end);
    else printf("  range end: unlimited\n");
    if (in.mode == TG)
        printf("  wallet: WalletTg (Telegram Wallet) %s subwallet 0x%08X\n",
               (in.flags & 2) ? "testnet" : "mainnet",
               (in.flags & 2) ? TG_SUBWALLET_TESTNET : TG_SUBWALLET_MAINNET);
    printf("  candidates done %llu, unique hits %llu, verified hits %llu\n",
           (unsigned long long)in.done, (unsigned long long)in.unique_hits,
           (unsigned long long)in.verified);
    checkpoint_free(&in);
    return 0;
}

// EN: --checkpoint-fix FILE: validate a hand-edited checkpoint (every field check, but not the
// EN: checksum) and rewrite it with a fresh checksum, normalized quoting, comments and line endings.
// RU: --checkpoint-fix FILE: проверить отредактированный вручную checkpoint (все проверки полей, кроме
// RU: контрольной суммы) и перезаписать его с новой суммой, нормализованными кавычками, комментариями
// RU: и концами строк.
static int cmd_checkpoint_fix(void) {
    struct Checkpoint in;
    char err[256];
    if (checkpoint_fix(opt.checkpoint, &in, err, sizeof err)) die("%s: %s", opt.checkpoint, err);
    printf("checkpoint fixed: %s\n", opt.checkpoint);
    printf("  mode %s, %u target(s), next index %llu, %llu unique hit(s)\n",
           MODE_NAME[in.mode], in.n_targets, (unsigned long long)in.next,
           (unsigned long long)in.unique_hits);
    checkpoint_free(&in);
    return 0;
}

// EN: --checkpoint-merge --in CKPT [--in ...] [--out DIR]: build a new checkpoint from the
// EN: unfinished targets of one or more checkpoints. The output is a new job folder (default
// EN: results/job-<UTC timestamp>, or --out exactly as given) with job.checkpoint inside; the
// EN: merged file stores no job_dir, so its own folder is the job folder on resume. The summary
// EN: is human prose; the machine-readable dump of the result is --checkpoint-info.
// RU: --checkpoint-merge --in CKPT [--in ...] [--out DIR]: собрать новый checkpoint из
// RU: невыполненных целей одного или нескольких checkpoint. Результат — новая папка задания
// RU: (по умолчанию results/job-<UTC-метка> или --out ровно как задан) с job.checkpoint внутри;
// RU: объединённый файл не хранит job_dir, поэтому его собственная папка и есть папка задания
// RU: при продолжении. Сводка — человекочитаемый текст; машиночитаемый дамп результата даёт
// RU: --checkpoint-info.
static int cmd_checkpoint_merge(void) {
    // EN: a --in value may be a job folder: it then points at the job.checkpoint inside
    // RU: значение --in может быть папкой задания: тогда оно указывает на job.checkpoint внутри
    const char *ins[CHECKPOINT_MERGE_MAX_IN];
    static char in_paths[CHECKPOINT_MERGE_MAX_IN][4096];
    for (int i = 0; i < opt.n_merge_ins; i++) {
        ins[i] = opt.merge_ins[i];
        if (dir_exists(opt.merge_ins[i])) {
            snprintf(in_paths[i], sizeof in_paths[i], "%s%cjob.checkpoint", opt.merge_ins[i], PATH_SEP);
            ins[i] = in_paths[i];
        }
    }
    struct Checkpoint out;
    int dropped = 0, renamed = 0;
    char err[256];
    if (checkpoint_merge_build(ins, opt.n_merge_ins, &out, &dropped, &renamed, err, sizeof err))
        die("%s", err);
    job_dir_make(); // EN: --out as given, else results/job-<UTC timestamp> | RU: --out как задан, иначе results/job-<UTC-метка>
    char out_path[4096];
    snprintf(out_path, sizeof out_path, "%s%cjob.checkpoint", job_dir, PATH_SEP);
    if (checkpoint_merge_write(out_path, &out, err, sizeof err))
        die("%s", err);
    printf(tr("checkpoint merged: %s\n", "checkpoint собран: %s\n"), out_path);
    printf(tr("  mode %s, %u target(s) kept, %d done target(s) dropped\n",
              "  режим %s, целей сохранено: %u, выполненных отброшено: %d\n"),
           MODE_NAME[out.mode], out.n_targets, dropped);
    for (uint32_t t = 0; t < out.n_targets; t++) {
        const CheckpointTarget *ct = &out.targets[t];
        if (ct->flags & 2)
            printf(tr("  %s: %llu hit(s), count %llu\n", "  %s: %llu хит(ов), count %llu\n"),
                   ct->name, (unsigned long long)ct->hits, (unsigned long long)ct->count);
        else
            printf(tr("  %s: %llu hit(s), no count limit\n", "  %s: %llu хит(ов), без лимита\n"),
                   ct->name, (unsigned long long)ct->hits);
    }
    if (renamed)
        printf(tr("  %d duplicated target name(s) with other patterns renamed with -2, -3...\n",
                  "  %d повторившихся имён целей с другими шаблонами получили суффиксы -2, -3...\n"),
               renamed);
    printf(tr("  fresh search key, the search restarts from index 0; the hits of the dropped done\n"
              "  targets stay recoverable only from their original checkpoints (--reveal)\n",
              "  ключ поиска новый, поиск начнётся с индекса 0; хиты отброшенных выполненных целей\n"
              "  остаются восстановимыми только из их исходных checkpoint (--reveal)\n"));
    printf(tr("  resume with: ./gramvanity --resume \"%s\"\n",
              "  продолжение: ./gramvanity --resume \"%s\"\n"), out_path);
    checkpoint_free(&out);
    return 0;
}

// EN: One --derive/--reveal result block (phrase, keys, addresses, replay hints). The two utility
// EN: modes share this printing; only their header lines and the TON validity note differ. The field
// EN: labels stay English: users copy this block and the tests parse it.
// RU: Один блок результата --derive/--reveal (фраза, ключи, адреса, подсказки для повтора). Оба
// RU: служебных режима используют эту печать; различаются только строки заголовка и примечание о
// RU: проверке TON. Названия полей остаются английскими: пользователи копируют этот блок, а тесты
// RU: его разбирают.
static void print_derived(const Derived *d) {
    char uq[49], eq[49], ph[65], sph[65];
    friendly(d->id, 0, uq);
    friendly(d->id, 1, eq);
    hexs(d->pub, 32, ph);
    printf("phrase (SECRET, do not share): %s\n", d->phrase);
    printf("public key: %s\naddress %s: %s\naddress %s: %s\n", ph,
           opt.testnet ? "0Q" : "UQ", uq, opt.testnet ? "kQ" : "EQ", eq);
    if (opt.mode == TG) {
        hexs(d->spub, 32, sph);
        printf("signing public key (words 13-24): %s\n", sph);
        printf(tr("note: words 1-12 (anchor) define the address, words 13-24 are the key Telegram Wallet signs with;\n"
                  "activate the wallet before importing it: " W5ADDR_CLI " activate --phrase \"<the 24 words>\"%s --send\n",
                  "примечание: слова 1-12 (якорь) задают адрес, слова 13-24 — ключ, которым подписывает\n"
                  "Telegram Wallet; активируйте кошелёк перед импортом: " W5ADDR_CLI " activate --phrase \"<24 слова>\"%s --send\n"),
               opt.testnet ? " --net testnet" : "");
    }
}

// EN: JSON output shared by --reveal --json and --derive --json (docs/ui.md section 4.2).
// EN: Wipes the JsonBuf heap memory before freeing so the secret phrase does not linger.
// RU: JSON-вывод, общий для --reveal --json и --derive --json (docs/ui.md раздел 4.2).
// RU: Затирает буфер JsonBuf в куче перед освобождением, чтобы секретная фраза не оставалась в памяти.
static void print_derived_json(const Derived *d, uint64_t index) {
    char uq[49], eq[49], ph[65], sph[65];
    friendly(d->id, 0, uq);
    friendly(d->id, 1, eq);
    hexs(d->pub, 32, ph);
    JsonBuf jb;
    jb_init(&jb);
    // EN: preallocate so realloc() never frees an unwiped copy of d->phrase
    // RU: заранее выделяем место, чтобы realloc() не освободил незатёртую копию d->phrase
    jb_reserve(&jb, 1024);
    jb_printf(&jb, "{\"v\":1,\"mode\":");
    jb_string(&jb, MODE_NAME[opt.mode]);
    jb_printf(&jb, ",\"index\":\"%llu\",\"phrase\":", (unsigned long long)index);
    jb_string(&jb, d->phrase);
    jb_printf(&jb, ",\"pub\":\"%s\",\"spub\":", ph);
    if (opt.mode == TG) {
        hexs(d->spub, 32, sph);
        jb_printf(&jb, "\"%s\"", sph);
    } else {
        jb_printf(&jb, "null");
    }
    jb_printf(&jb, ",\"uq\":\"%s\",\"eq\":\"%s\",\"net\":\"%s\"}",
              uq, eq, opt.testnet ? "testnet" : "mainnet");
    if (!jb_ok(&jb)) {
        if (jb.buf) crypto_wipe(jb.buf, jb.cap);
        jb_free(&jb);
        die(tr("out of memory", "не хватает памяти"));
    }
    printf("%s\n", jb_text(&jb));
    if (jb.buf) crypto_wipe(jb.buf, jb.cap);
    jb_free(&jb);
}

// EN: --reveal CHECKPOINT INDEX: derive and print the candidate stored at an index of a checkpoint.
// RU: --reveal CHECKPOINT INDEX: вывести и напечатать кандидата, сохранённого под индексом checkpoint.
static int cmd_reveal(void) {
    struct Checkpoint in;
    char err[256];
    if (checkpoint_load(opt.reveal_file, &in, err, sizeof err)) die("%s: %s", opt.reveal_file, err);
    if (opt.set_net && (!!(in.flags & 2)) != !!opt.testnet)
        die(tr("--reveal: --net conflicts with the checkpoint", "--reveal: --net конфликтует с checkpoint"));
    opt.mode = (int)in.mode;
    opt.testnet = (in.flags & 2) ? 1 : 0;
    Derived d;
    derive_candidate(in.key, opt.mode, opt.reveal_index, &d);
    if (opt.json) {
        print_derived_json(&d, opt.reveal_index);
    } else {
        printf("mode: %s, index %llu of checkpoint %s\n", MODE_NAME[opt.mode], (unsigned long long)opt.reveal_index, opt.reveal_file);
        print_derived(&d);
        if (opt.mode == TON24)
            printf(tr("note: indices whose phrase fails the TON basic-seed check were skipped by the search; "
                      "this one %s the check\n",
                      "примечание: индексы, чья фраза не проходит проверку basic-seed TON, поиском пропускались; "
                      "этот её %s\n"),
                   ton_valid(d.phrase, d.phrase_len) ? tr("passes", "проходит") : tr("does NOT pass", "НЕ проходит"));
    }
    crypto_wipe(&d, sizeof d);
    checkpoint_free(&in);
    return 0;
}

// EN: --derive KEYHEX INDEX: derive and print the candidate for an explicit search key.
// RU: --derive KEYHEX INDEX: вывести и напечатать кандидата для явно заданного ключа поиска.
static int cmd_derive(void) {
    uint8_t key[32];
    if (strlen(opt.derive_key) != 64)
        die(tr("--derive KEYHEX must be 64 hex characters",
               "--derive KEYHEX должен состоять из 64 шестнадцатеричных символов"));
    for (int i = 0; i < 32; i++) {
        char hex[3] = {opt.derive_key[2 * i], opt.derive_key[2 * i + 1], 0};
        char *e;
        unsigned long v = strtoul(hex, &e, 16);
        if (*e || e == hex) die(tr("--derive KEYHEX must be hex", "--derive KEYHEX должен быть шестнадцатеричным"));
        key[i] = (uint8_t)v;
    }
    Derived d;
    derive_candidate(key, opt.mode, opt.derive_index, &d);
    if (opt.json) {
        print_derived_json(&d, opt.derive_index);
    } else {
        printf("mode: %s, index %llu\n", MODE_NAME[opt.mode], (unsigned long long)opt.derive_index);
        print_derived(&d);
    }
    crypto_wipe(&d, sizeof d);
    crypto_wipe(key, sizeof key);
    return 0;
}

// ---------------------------------------------------------------- search setup

// EN: Builds the target table, the job folder and the deterministic state (fresh or from --resume).
// RU: Собирает таблицу целей, папку задания и детерминированное состояние (новое или из --resume).
static void setup_search(int real_search) {
    // EN: the target table for a fresh run is built and validated in real_main, before the GPU
    // EN: lock: a usage error must not take the lock or create any application data. The resume
    // EN: branch rebuilds its targets from the checkpoint here (docs/ui.md section 1.3, step 6);
    // EN: bench/dump --resume also take this branch for CLI compatibility and drop the targets
    // EN: right after the rebuild (the pre-PR-1 behavior, kept deliberately).
    // RU: таблица целей нового запуска строится и проверяется в real_main до GPU-блокировки:
    // RU: ошибка параметров не должна брать блокировку или создавать данные приложения.
    // RU: ветка resume восстанавливает свои цели из checkpoint здесь (docs/ui.md раздел 1.3,
    // RU: шаг 6); --resume с bench/dump тоже проходит через эту ветку ради совместимости CLI
    // RU: и сбрасывает цели сразу после восстановления (прежнее поведение до PR 1 сохранено
    // RU: намеренно).
    if (opt.resume[0]) {
        struct Checkpoint in;
        char err[256];
        if (checkpoint_load(opt.resume, &in, err, sizeof err)) die("%s: %s", opt.resume, err);
        if (opt.set_mode && (int)in.mode != opt.mode) {
            int in_mode = (int)in.mode;
            checkpoint_free(&in);
            die(tr("--resume: --mode %s conflicts with the checkpoint (%s)",
                   "--resume: --mode %s конфликтует с checkpoint (%s)"),
                MODE_NAME[opt.mode], MODE_NAME[in_mode]);
        }
        if (opt.set_form && form_from_flags(in.flags) != opt.form) {
            checkpoint_free(&in);
            die(tr("--resume: --form conflicts with the checkpoint",
                   "--resume: --form конфликтует с checkpoint"));
        }
        if (opt.set_net && ((in.flags & 2) != 0) != !!opt.testnet) {
            checkpoint_free(&in);
            die(tr("--resume: --net conflicts with the checkpoint",
                   "--resume: --net конфликтует с checkpoint"));
        }
        opt.mode = (int)in.mode;
        opt.form = form_from_flags(in.flags);
        opt.testnet = (in.flags & 2) != 0;
        if (opt.mode != TON24 && in.s1_next != in.next) {
            checkpoint_free(&in);
            die(tr("%s: inconsistent checkpoint (stage cursors differ in a single-stage mode)",
                   "%s: несогласованный checkpoint (курсоры стадий различаются в одностадийном режиме)"),
                opt.resume);
        }
        if (opt.start_given && opt.start_offset != in.start) {
            uint64_t in_start = in.start;
            checkpoint_free(&in);
            die(tr("--resume: --start-offset %llu differs from the checkpoint (%llu)",
                   "--resume: --start-offset %llu отличается от checkpoint (%llu)"),
                (unsigned long long)opt.start_offset, (unsigned long long)in_start);
        }
        job_dir_from_checkpoint(&in, opt.resume);
        resume_apply_target_overrides(&in);
        targets_from_checkpoint(&in);
        targets_validate();
        if (!real_search) n_targets = 0;
        det.enabled = 1;
        memcpy(det.key, in.key, 32);
        det.start = in.start;
        det.next = in.next;
        det.s1_next = in.s1_next;
        det.cursor = in.s1_next;
        det.end = in.end;
        det.has_end = in.end != 0;
        if (opt.mode == TON24 && in.s1_next > in.next) { // EN: survivors of an interrupted run regenerate deterministically
            det.backfill_base = in.next;                 // RU: выжившие прерванного запуска восстанавливаются детерминированно
            det.backfill_end = in.s1_next;
        }
        snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", opt.checkpoint[0] ? opt.checkpoint : opt.resume);
        total_done = (double)in.done;
        hits_found = (int)in.unique_hits;
        verified = (int)in.verified;
        checkpoint_free(&in);
        // EN: --tries on resume re-scopes the remaining range: end = next + tries
        // RU: --tries при resume задаёт остаток диапазона: end = next + tries
        if (opt.tries_given) {
            uint64_t e;
            if (add_ovf_u64(det.next, opt.tries, &e))
                die(tr("--resume: next index + --tries overflows 2^64",
                       "--resume: следующий индекс + --tries переполняет 2^64"));
            det.end = e;
            det.has_end = 1;
            // EN: the end must not fall behind the stage-1 frontier: the ton-24 survivors of
            // [next, s1_next) regenerate past a smaller end, their hits are counted, and then
            // ton_step rewinds det.next to the end - the work in [end, s1_next) is forgotten and
            // re-searched (duplicate hit files) on the next extension. parse_text enforces
            // s1_next <= end for the stored file; the re-scoped end must obey the same invariant.
            // RU: конец не должен оказаться позади границы стадии 1: выжившие ton-24 из
            // [next, s1_next) восстанавливаются за меньшим end, их хиты засчитываются, а затем
            // ton_step откатывает det.next к концу - работа из [end, s1_next) забывается и при
            // будущем расширении ищется заново (дубликаты hit-файлов). parse_text требует
            // s1_next <= end для сохранённого файла; переопределённый end обязан соблюдать
            // тот же инвариант.
            if (det.s1_next > det.end)
                die(tr("--resume: --tries %llu ends before the stage-1 frontier %llu "
                       "(resume with a larger --tries or without it)",
                       "--resume: --tries %llu заканчивается раньше границы стадии 1 %llu "
                       "(возьмите больший --tries или продолжите без него)"),
                    (unsigned long long)opt.tries, (unsigned long long)det.s1_next);
        }
        // EN: docs/ui.md section 7.1: validate job_dir and per-target out paths loaded from
        // EN: the checkpoint BEFORE mkdir_p or any write; fail closed leaving the checkpoint
        // EN: unchanged.
        // RU: docs/ui.md раздел 7.1: проверяем job_dir и пути out целей, загруженные из
        // RU: checkpoint, ДО mkdir_p и любых записей; fail closed без изменения checkpoint.
        if (!gpulock_path_ascii(job_dir))
            die_reason("usage_error",
                       tr("non-ASCII job folder in checkpoint: %s",
                          "не-ASCII папка задания в checkpoint: %s"),
                       job_dir);
        for (int i = 0; i < n_targets; i++) {
            if (targets[i].out_dir[0] && !gpulock_path_ascii(targets[i].out_dir))
                die_reason("usage_error",
                           tr("non-ASCII target output path in checkpoint: %s",
                              "не-ASCII путь вывода цели в checkpoint: %s"),
                           targets[i].out_dir);
        }
        if (real_search) {
            mkdir_p(job_dir);
            if (!dir_exists(job_dir))
                die_reason("io_error", tr("cannot create job folder %s", "не удалось создать папку задания %s"), job_dir);
        }
        printf(tr("resuming %s search from index %llu (started at %llu, end %s)\n",
                  "продолжаем поиск %s с индекса %llu (начало %llu, конец %s)\n"),
               MODE_NAME[opt.mode], (unsigned long long)det.next, (unsigned long long)det.start,
               det.has_end ? tr("at the value below", "см. значение ниже") : tr("unlimited", "без ограничения"));
    } else {
        if (!real_search) n_targets = 0; // EN: bench/dump/list-devices: no hit handling
                                         // RU: bench/dump/list-devices: обработка хитов не нужна
        // EN: Deterministic, resumable search is the default. --random keeps the old behavior: fresh
        // EN: OS randomness for every candidate, no search key and no checkpoint.
        // RU: Детерминированный возобновляемый поиск — по умолчанию. --random сохраняет старое
        // RU: поведение: свежая случайность ОС для каждого кандидата, без ключа поиска и checkpoint.
        if (!opt.random_mode) {
            det.enabled = 1;
            random_bytes(det.key, 32); // EN: the secret search key: OS CSPRNG, stored only in the checkpoint
                                       // RU: секретный ключ поиска: CSPRNG ОС, хранится только в checkpoint
            det.start = opt.start_offset;
            det.next = det.s1_next = det.cursor = opt.start_offset;
            if (opt.tries_given) {
                uint64_t e;
                if (add_ovf_u64(det.start, opt.tries, &e))
                    die(tr("--start-offset + --tries overflows 2^64",
                           "--start-offset + --tries переполняет 2^64"));
                det.end = e;
                det.has_end = 1;
            }
        }
        if (opt.checkpoint[0])
            snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", opt.checkpoint);
        if (real_search) {
            job_dir_make();
            targets_bind_out_dirs();
            if (det.enabled && !opt.checkpoint[0])
                snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s%cjob.checkpoint", job_dir, PATH_SEP);
        }
    }
    // EN: targets are final here (parsed, or restored from the checkpoint): build the fast all-targets
    // EN: matching tables used by finish()
    // RU: цели здесь окончательны (разобраны или восстановлены из checkpoint): строим быстрые таблицы
    // RU: сопоставления по всем целям для finish()
    targets_match_build();


    // EN: A resumed checkpoint may already hold every requested hit. Without this check every new hit
    // EN: would be dropped and the search would never stop. Unlimited targets keep the job running.
    // RU: Возобновлённый checkpoint может уже содержать все запрошенные хиты. Без этой проверки
    // RU: каждый новый хит отбрасывался бы и поиск никогда не остановился. Цели без лимита
    // RU: продолжают задание.
    if (real_search && opt.resume[0] && all_targets_done()) {
        printf(tr("nothing to do: every target has reached its --count; raise one with\n"
                  "  ./gramvanity --resume \"%s\" [--target NAME] --count N\n",
                  "делать нечего: все цели достигли своего --count; увеличьте его:\n"
                  "  ./gramvanity --resume \"%s\" [--target ИМЯ] --count N\n"), opt.resume);
        exit(0);
    }

    if (det.enabled && det.has_end && det.next >= det.end)
        die(tr("nothing to do: the checkpoint's range is already complete (next index %llu, end %llu); "
               "extend it with --resume FILE --tries N or start a new job",
               "делать нечего: диапазон checkpoint уже завершён (следующий индекс %llu, конец %llu); "
               "расширьте его через --resume FILE --tries N или начните новое задание"),
            (unsigned long long)det.next, (unsigned long long)det.end);
}

// ---------------------------------------------------------------- startup output

// EN: GPU context, kernel build and the startup self-test that gates every run. The device
// EN: is already selected and the GPU lock is already held when this runs (docs/ui.md 1.3,
// EN: step 10).
// RU: Контекст GPU, сборка ядер и стартовый self-test, который проверяется перед каждым
// RU: запуском. Устройство уже выбрано и GPU-блокировка уже захвачена к этому моменту
// RU: (docs/ui.md 1.3, шаг 10).
static int try_init_on_device_out(const PhysicalDevice *pd, int start_be, int auto_mode,
                                  int cpu_threads, WorkerCtx *out_w,
                                  char *last_err, size_t last_err_cap) {
    int end = auto_mode ? pd->n_backends : start_be + 1;
    for (int i = start_be; i < end; i++) {
        BackendKind kind = pd->backends[i].backend;
        const char *bname = device_backend_name(kind);
        const ProbeStatus *ps = device_probe_status(&g_probes, kind);
        if (!ps || !ps->available) {
            snprintf(last_err, last_err_cap, "%s: %s", bname,
                     ps && ps->error[0] ? ps->error : "backend unavailable");
            if (auto_mode && i + 1 < end) {
                fprintf(stderr, tr("warning: backend %s unavailable on %s (%s), trying fallback\n",
                                   "предупреждение: бэкенд %s недоступен на %s (%s), пробуем запасной\n"),
                        bname, pd->name, last_err);
                continue;
            }
            return -1;
        }
        const ComputeBackend *be = device_backend_by_kind(kind);
        if (!be) continue;
        BackendDeviceDesc live;
        if (!device_resolve_live_desc(pd, kind, &live)) {
            snprintf(last_err, last_err_cap, "%s: device disappeared after probe", bname);
            if (auto_mode && i + 1 < end) {
                fprintf(stderr, tr("warning: %s, trying fallback backend on %s\n",
                                   "предупреждение: %s, пробуем запасной бэкенд на %s\n"),
                        last_err, pd->name);
                continue;
            }
            return -1;
        }
        int cthreads = (kind == BACKEND_CPU) ? cpu_threads : opt.threads;
        char cerr[4096] = "";
        ComputeContext *ctx = be->ctx_create(&live, cthreads, cerr, sizeof cerr);
        if (!ctx) {
            snprintf(last_err, last_err_cap, "%s", cerr[0] ? cerr : "compute context creation failed");
            if (auto_mode && i + 1 < end) {
                fprintf(stderr, tr("warning: backend %s init failed on %s (%s), trying fallback\n",
                                   "предупреждение: бэкенд %s не запустился на %s (%s), пробуем запасной\n"),
                        bname, pd->name, last_err);
                continue;
            }
            return -1;
        }
        double t0 = now_sec();
        char serr[512] = "";
        if (self_test_try(be, ctx, serr, sizeof serr) != 0) {
            be->ctx_destroy(ctx);
            snprintf(last_err, last_err_cap, "%s", serr[0] ? serr : "SELF-TEST FAILED");
            if (auto_mode && i + 1 < end) {
                fprintf(stderr, tr("warning: backend %s self-test failed on %s (%s), trying fallback\n",
                                   "предупреждение: self-test бэкенда %s не прошёл на %s (%s), пробуем запасной\n"),
                        bname, pd->name, last_err);
                continue;
            }
            return -1;
        }
        out_w->phys = *pd;
        out_w->be = be;
        out_w->ctx = ctx;
        out_w->live = live;
        out_w->is_gpu = (pd->kind != DEV_TYPE_CPU && be->kind != BACKEND_CPU);
        printf(tr("Device %s [%s, %s]; self-test OK (PBKDF2, SLIP-10 and Ed25519 == CPU, W5 v5r1 and WalletTg addresses == @ton/ton reference vectors) in %.1f s\n",
                  "Устройство %s [%s, %s]; self-test пройден (PBKDF2, SLIP-10 и Ed25519 == CPU, адреса W5 v5r1 и WalletTg == эталонные векторы @ton/ton) за %.1f с\n"),
               live.name, be->name, live.runtime_ver, now_sec() - t0);
        return i;
    }
    return -1;
}

static void init_gpu_and_selftest(void) {
    int auto_mode = (opt.backend == BACKEND_NONE);
    memset(g_workers, 0, sizeof g_workers);
    g_n_workers = 0;
    g_n_gpu_workers = 0;

    int n_gpu_sel = 0, has_cpu_sel = 0;
    for (int s = 0; s < g_n_sel; s++) {
        if (g_all_pdevs[g_sel_idx[s]].kind == DEV_TYPE_CPU) has_cpu_sel = 1;
        else n_gpu_sel++;
    }
    hostpool_compute_budget(opt.threads, n_gpu_sel, has_cpu_sel, opt.cpu_threads,
                            &g_feeder_threads, &g_cpu_worker_threads);
    if (g_feeder_threads < 1) g_feeder_threads = 1;
    if (g_cpu_worker_threads < 1) g_cpu_worker_threads = 1;

    char last_err[4096] = "";
    if (g_n_sel == 1) {
        int allow_dev_fallback = auto_mode && !opt.set_device && !opt.set_devices;
        WorkerCtx *w = &g_workers[0];
        w->slot = 0;
        w->dev_idx = opt.device;
        int chosen_cpu_t = (g_phys.kind == DEV_TYPE_CPU && opt.cpu_threads > 0) ? opt.cpu_threads : opt.threads;
        int be_i = try_init_on_device_out(&g_phys, g_start_be_idx, auto_mode, chosen_cpu_t, w,
                                          last_err, sizeof last_err);
        int fell_back_dev = 0;
        if (be_i < 0 && allow_dev_fallback) {
            for (int next_idx = opt.device + 1; next_idx < g_all_npdevs; next_idx++) {
                const PhysicalDevice *cand = &g_all_pdevs[next_idx];
                if (opt.no_cpu_fallback && cand->kind == DEV_TYPE_CPU) {
                    fprintf(stderr, tr("warning: device %d (%s) failed (%s); skipping Host CPU fallback (--no-cpu-fallback)\n",
                                       "предупреждение: устройство %d (%s) не запустилось (%s); пропускаем откат на Host CPU (--no-cpu-fallback)\n"),
                            opt.device, g_phys.name, last_err);
                    continue;
                }
                fprintf(stderr, tr("warning: device %d (%s) failed (%s), trying fallback device %d (%s)\n",
                                   "предупреждение: устройство %d (%s) не запустилось (%s), пробуем запасное устройство %d (%s)\n"),
                        opt.device, g_phys.name, last_err, next_idx, cand->name);
                GpuLock next_lock = {-1};
                char next_path[4096] = "";
                if (gpulock_acquire(root_dir, cand->device_key, next_idx, cand->name,
                                    &next_lock, next_path, sizeof next_path) != 0) {
                    fprintf(stderr, tr("warning: fallback device %d (%s) is unavailable, skipping\n",
                                       "предупреждение: запасное устройство %d (%s) недоступно, пропускаем\n"),
                            next_idx, cand->name);
                    continue;
                }
                gpulock_release(&g_glocks[0]);
                g_glocks[0] = next_lock;
                snprintf(g_gpu_lock_paths[0], sizeof g_gpu_lock_paths[0], "%s", next_path);
                opt.device = next_idx;
                g_sel_idx[0] = next_idx;
                g_phys = *cand;
                snprintf(g_devkey, sizeof g_devkey, "%s", g_phys.device_key);
                w->dev_idx = next_idx;
                int ct = (cand->kind == DEV_TYPE_CPU && opt.cpu_threads > 0) ? opt.cpu_threads : opt.threads;
                be_i = try_init_on_device_out(&g_phys, 0, 1, ct, w, last_err, sizeof last_err);
                if (be_i >= 0) { fell_back_dev = 1; break; }
            }
        }
        if (be_i < 0)
            die_reason("gpu_error", "%s", last_err[0] ? last_err : tr("compute backend initialization failed", "не удалось инициализировать вычислительный бэкенд"));
        g_n_workers = 1;
        g_n_gpu_workers = w->is_gpu ? 1 : 0;
        g_be = w->be;
        g_ctx = w->ctx;
        g_dev = w->live;
        search_set_context(g_be, g_ctx);
        status_set_device_info(g_dev.name, g_dev.runtime_ver);
        status_set_backend(g_be->name);
        runlock_set_backend(g_be->name, g_dev.runtime_ver);
        hits_set_device_name(g_dev.name);
        hits_set_backend_name(g_be->name);
        if (be_i != g_start_be_idx || fell_back_dev) {
            if (g_real_search && g_devkey[0])
                runlock_init(job_dir, g_dev.name, g_devkey);
            if (status_is_active())
                status_force();
        }
        return;
    }

    // EN: Multi-device: every selected device must pass ctx_create and full self_test() (fail-closed).
    // RU: Многоустройственный режим: каждое выбранное устройство обязано пройти ctx_create и полный self_test() (fail-closed).
    for (int s = 0; s < g_n_sel; s++) {
        const PhysicalDevice *pd = &g_all_pdevs[g_sel_idx[s]];
        int start_be = device_find_backend(pd, (BackendKind)opt.backend);
        WorkerCtx *w = &g_workers[s];
        w->slot = s;
        w->dev_idx = g_sel_idx[s];
        int ct = (pd->kind == DEV_TYPE_CPU) ? g_cpu_worker_threads : opt.threads;
        if (start_be < 0 || try_init_on_device_out(pd, start_be, auto_mode, ct, w, last_err, sizeof last_err) < 0) {
            for (int r = s - 1; r >= 0; r--) {
                if (g_workers[r].ctx && g_workers[r].be) g_workers[r].be->ctx_destroy(g_workers[r].ctx);
                g_workers[r].ctx = NULL;
            }
            for (int r = 0; r < g_n_sel; r++) gpulock_release(&g_glocks[r]);
            die_reason("gpu_error", tr("device %d (%s) initialization failed: %s",
                                       "не удалось инициализировать устройство %d (%s): %s"),
                       g_sel_idx[s], pd->name, last_err[0] ? last_err : "unknown error");
        }
        if (w->is_gpu) g_n_gpu_workers++;
    }
    g_n_workers = g_n_sel;
    g_be = g_workers[0].be;
    g_ctx = g_workers[0].ctx;
    g_dev = g_workers[0].live;
    g_phys = g_workers[0].phys;
    search_set_context(g_be, g_ctx);
    status_set_device_info(g_dev.name, g_dev.runtime_ver);
    status_set_backend(g_be->name);
    runlock_set_backend(g_be->name, g_dev.runtime_ver);
    hits_set_device_name(g_dev.name);
    hits_set_backend_name(g_be->name);
}

// EN: Startup banner: targets, odds, the deterministic range and the first checkpoint save.
// RU: Стартовый баннер: цели, шансы, детерминированный диапазон и первое сохранение checkpoint.
static void print_banner(int real_search, double expected, int expected_active) {
    if (opt.dump) {
        dump_fp = fopen_new_secret(opt.dump_file);
        if (!dump_fp) die(tr("cannot open %s", "не удалось открыть %s"), opt.dump_file);
        return;
    }
    if (opt.bench) return;
    printf(tr("search in %s form, mode %s, %s, %d CPU threads, power %d%%\n",
              "поиск в форме %s, режим %s, %s, потоков CPU: %d, мощность %d%%\n"),
           form_name(), MODE_NAME[opt.mode], wallet_desc(), opt.threads, opt.power);
    printf(tr("targets (%d):\n", "цели (%d):\n"), n_targets);
    for (int i = 0; i < n_targets; i++) {
        const Target *t = &targets[i];
        char desc[8192], disp[MAX_TARGET_LABEL + MAX_TARGET_NAME + 4];
        target_desc(t, desc, sizeof desc, 0);
        target_display(t, disp, sizeof disp);
        printf(tr("  %s: %s%s; %s; out %s\n", "  %s: %s%s; %s; папка %s\n"), disp, desc,
               t->ignore_case ? tr(", ignore case", ", без учёта регистра") : "",
               t->count_given ? tr("count limit set", "счётчик задан") : tr("no count limit", "без счётчика"),
               t->out_dir);
        if (t->count_given)
            printf(tr("    stop after %llu hit(s)%s\n", "    остановить после %llu хит(ов)%s\n"),
                   (unsigned long long)t->count,
                   t->all_patterns ? tr(" per pattern (--all-patterns)", " на шаблон (--all-patterns)") : "");
    }
    printf(tr("job folder: %s (hit files%s; phrases are never printed)\n",
              "папка задания: %s (hit-файлы%s; фразы никогда не печатаются)\n"), job_dir,
           det.enabled ? tr(", stop report and checkpoint", ", stop-отчёт и checkpoint")
                       : tr(" and stop report", " и stop-отчёт"));
    if (det.enabled) {
        printf(tr("deterministic range: [%llu, %s), checkpoint %s, autosave every %d s; stop with Ctrl+C and resume with --resume\n",
                  "детерминированный диапазон: [%llu, %s), checkpoint %s, автосохранение каждые %d с; остановить Ctrl+C, продолжить через --resume\n"),
               (unsigned long long)det.start, det.has_end ? tr("end below", "конец ниже") : tr("unlimited", "без ограничения"),
               det.checkpoint_path, opt.checkpoint_interval);
        if (det.has_end)
            printf(tr("range end (exclusive): %llu (%.4g candidates to do)\n",
                      "конец диапазона (не включая): %llu (осталось кандидатов: %.4g)\n"),
                   (unsigned long long)det.end, (double)(det.end - det.next));
    } else if (real_search) {
        printf(tr("random mode: fresh OS randomness, no checkpoint; this search cannot be resumed (--random)\n",
                  "случайный режим: свежая случайность ОС, без checkpoint; этот поиск нельзя продолжить (--random)\n"));
    }
    if (n_targets > 0 && expected_active > 0 && isfinite(expected)) {
        if (expected_active == n_targets)
            printf(tr("expected ~%.3g phrases until the first hit across all targets\n",
                      "ожидается ~%.3g фраз до первого хита по всем целям\n"), expected);
        else
            printf(tr("expected ~%.3g phrases until the first hit across the %d remaining target(s)\n",
                      "ожидается ~%.3g фраз до первого хита по %d оставшимся целям\n"),
                   expected, expected_active);
    }
    // EN: persist the search key before any work, so the job is resumable from now on
    // RU: сохраняем ключ поиска до начала работы, чтобы задание было возобновляемым
    if (checkpoint_save()) checkpoint_save_warn();
}

// ---------------------------------------------------------------- search loop

// EN: Loop-scoped state: batch sizing, the double buffer and the progress printer cursors.
// RU: Состояние цикла: размер пакета, двойной буфер и курсоры печати прогресса.
typedef struct {
    double start, last_print, last_done;
    uint64_t session_start_index;
    uint32_t n;            // EN: current batch size | RU: текущий размер пакета
    uint32_t last_batch_n; // EN: size of the batch processed in the current iteration
                           // RU: размер пакета, обработанного в текущей итерации
} LoopState;

// EN: The 30-second progress line.
// RU: Строка прогресса раз в 30 секунд.
static void print_progress(const LoopState *st, double done, double now) {
    double rate = (done - st->last_done) / (now - st->last_print);
    char clk[16];
    clock_str(clk, sizeof clk);
    printf(tr("[%s] %.2fM phrases, %.0f/s", "[%s] %.2fM фраз, %.0f/с"), clk, done / 1e6, rate);
    // EN: Snapshot counters and det cursors in one short stat_lock section (F2 closed),
    // EN: then release before any computation or printf.
    // RU: Снимаем счётчики и курсоры det одной короткой секцией stat_lock (F2 закрыта),
    // RU: затем отпускаем её до любых вычислений и printf.
    mutex_lock(&stat_lock);
    uint64_t s1_now = det.enabled ? det.s1_next : 0;
    uint64_t next_now = det.enabled ? det.next : 0;
    double saved_at = det.enabled ? det.last_save : 0;
    int hits_now = hits_found;
    int ver_now = verified;
    mutex_unlock(&stat_lock);
    if (det.enabled) {
        printf(tr(", index %llu", ", индекс %llu"), (unsigned long long)s1_now);
        if (s1_now > next_now)
            printf(tr(" (confirmed %llu)", " (подтверждено %llu)"), (unsigned long long)next_now);
        if (det.has_end) {
            double pct = 100.0 * (double)(s1_now - det.start) / (double)(det.end - det.start);
            printf("/%llu (%.2f%%)", (unsigned long long)det.end, pct);
        }
    }
    printf(tr(", %d hit(s)", ", хитов: %d"), hits_now);
    if (hits_now > ver_now)
        printf(tr(" (%d unverified)", " (%d неподтверждённых)"), hits_now - ver_now);
    if (det.enabled && saved_at > 0)
        printf(tr(", checkpoint saved %.0f s ago", ", checkpoint сохранён %.0f с назад"), now - saved_at);
    if (n_targets > 0) {
        int active = 0;
        double expected_now = expected_tries_remaining(&active);
        if (active > 0 && isfinite(expected_now))
            printf(tr(", %.2f%% of expected, chance found by now %.2f%%",
                      ", %.2f%% от ожидаемого, вероятность находки к этому моменту %.2f%%"),
                   100 * done / expected_now, 100 * (1 - exp(-done / expected_now)));
        else if (active > 0)
            printf(tr(", no possible hit remains", ", возможных хитов не осталось"));
        else
            printf(tr(", all targets reached", ", все цели достигнуты"));
    }
    printf("\n");
}

// EN: One-time estimate of the wait to the first hit, from the speed measured in this session.
// RU: Разовая оценка ожидания первого хита по скорости, измеренной в этой сессии.
static void print_wait_estimate(LoopState *st, double tb, double done) {
    double el2 = now_sec() - session_start_time;
    if (el2 < 4.0) return;
    double it = now_sec() - tb;
    double c = done - session_start_done;
    double rate = 0;
    if (opt.mode != TON24 && st->last_batch_n && it >= 0.5) {
        rate = (double)st->last_batch_n / it; // EN: steady rate of the batch just done, pause included
                                              // RU: установившаяся скорость последнего пакета, с паузой
    } else if (c > 0) {
        rate = c / el2; // EN: ton-24: full derivations per second, after the first stage-2 batch
                        // RU: ton-24: полных выводов в секунду, после первого пакета стадии 2
    }
    if (rate <= 0) return;
    char tbuf[32], desc[8192];
    printf(tr("average wait to a hit (approximate, %.0f phrases/s measured):\n",
              "среднее ожидание хита (приблизительно, измерено %.0f фраз/с):\n"), rate);
    int active = 0;
    double miss = 1;
    for (int i = 0; i < n_targets; i++) {
        mutex_lock(&stat_lock);
        int done_t = target_done_locked(&targets[i]);
        mutex_unlock(&stat_lock);
        if (done_t) continue;
        active++;
        double p = target_probability(&targets[i]);
        miss *= 1 - p;
        double e = target_expected(&targets[i]);
        target_desc(&targets[i], desc, sizeof desc, 0);
        char disp[MAX_TARGET_LABEL + MAX_TARGET_NAME + 4];
        target_display(&targets[i], disp, sizeof disp);
        if (isfinite(e)) {
            fmt_wait(e / rate, tbuf, sizeof tbuf);
            printf(tr("  target %s (%s): ~%.3g phrases, ~%s\n", "  цель %s (%s): ~%.3g фраз, ~%s\n"),
                   disp, desc, e, tbuf);
        } else {
            printf(tr("  target %s (%s): no possible hit\n", "  цель %s (%s): возможных хитов нет\n"),
                   disp, desc);
        }
    }
    if (active > 1 && miss < 1) {
        double exp_active = 1 / (1 - miss);
        fmt_wait(exp_active / rate, tbuf, sizeof tbuf);
        printf(tr("  first hit on any of the %d remaining targets: ~%.3g phrases, ~%s\n",
                  "  первый хит по любой из %d оставшихся целей: ~%.3g фраз, ~%s\n"),
               active, exp_active, tbuf);
    }
    wait_printed = 1;
}

// EN: Worker error helper (written under stat_lock to keep coordinator reads race-free).
// RU: Фиксация ошибки воркера (под stat_lock для бесконфликтного чтения координатором).
static void worker_set_error(WorkerCtx *w, const char *msg) {
    mutex_lock(&stat_lock);
    w->has_err = 1;
    snprintf(w->err_msg, sizeof w->err_msg, "%s", msg ? msg : "compute worker error");
    uint64_t wp = w->phrases;
    uint32_t wb = w->batch_n;
    mutex_unlock(&stat_lock);
    status_update_device(w->slot, wp, wb, "failed");
    sched_request_stop(&g_sched);
}

static uint32_t adapt_batch_n(uint32_t cur_n, uint32_t min_n, uint32_t max_n, double elapsed) {
    if (elapsed <= 0) return cur_n;
    // EN: Hysteresis keeps batch_n targeting ~0.5..1.5 s without oscillating.
    // RU: Гистерезис удерживает длительность пакета в ~0.5..1.5 с без осцилляций.
    if (elapsed < 0.5 && cur_n < max_n) {
        uint32_t grown = cur_n > max_n / 2 ? max_n : cur_n * 2;
        return grown;
    }
    if (elapsed > 1.5 && cur_n > min_n) {
        uint32_t shrunk = cur_n / 2;
        return shrunk < min_n ? min_n : shrunk;
    }
    return cur_n;
}

static void worker_bip_loop(WorkerCtx *w) {
    BipBatch *cur = NULL;
    int cur_slot = -1;
    uint32_t init_n = 16384u, max_n = (1u << 20);
    w->be->batch_bounds(w->ctx, opt.mode, &init_n, &max_n);
    if (!init_n) init_n = 16384u;
    if (max_n && init_n > max_n) init_n = max_n;
    uint32_t min_n = w->is_gpu ? (init_n < 4096u ? init_n : 4096u) : (init_n < 128u ? init_n : 128u);
    if (max_n && min_n > max_n) min_n = max_n;
    w->batch_n = init_n;

    for (;;) {
        double tb = now_sec();
        if (!cur) {
            uint64_t b0 = 0;
            uint32_t g0 = 0;
            if (!sched_alloc_bip(&g_sched, w->batch_n, &cur_slot, &b0, &g0))
                break;
            char berr[256] = "";
            cur = bip_new_ex(w->be, w->ctx, g0, b0, berr, sizeof berr);
            if (!cur) {
                sched_cancel_bip(&g_sched, cur_slot);
                worker_set_error(w, berr[0] ? berr : "bip_new_ex failed");
                break;
            }
        }

        BipBatch *next = NULL;
        int next_slot = -1;
        if (__atomic_load_n(&opt.power, __ATOMIC_RELAXED) >= 100 && !g_stop && !g_ctrl_stop && !sched_stop_requested(&g_sched)) {
            uint64_t bn = 0;
            uint32_t gn = 0;
            if (sched_alloc_bip(&g_sched, w->batch_n, &next_slot, &bn, &gn)) {
                char berr[256] = "";
                next = bip_new_ex(w->be, w->ctx, gn, bn, berr, sizeof berr);
                if (!next) {
                    sched_cancel_bip(&g_sched, next_slot);
                    sched_cancel_bip(&g_sched, cur_slot);
                    bip_free_ex(w->be, w->ctx, cur);
                    worker_set_error(w, berr[0] ? berr : "bip_new_ex failed");
                    break;
                }
            }
        }

        int wrc = w->be->job_wait(w->ctx, cur->job, NULL);
        if (wrc == GV_JOB_CANCELLED) {
            sched_cancel_bip(&g_sched, cur_slot);
            bip_free_ex(w->be, w->ctx, cur);
            if (next) {
                sched_cancel_bip(&g_sched, next_slot);
                bip_free_ex(w->be, w->ctx, next);
            }
            break;
        }
        if (wrc != 0) {
            sched_cancel_bip(&g_sched, cur_slot);
            bip_free_ex(w->be, w->ctx, cur);
            if (next) {
                sched_cancel_bip(&g_sched, next_slot);
                bip_free_ex(w->be, w->ctx, next);
            }
            worker_set_error(w, tr("compute job wait failed", "ошибка ожидания вычислительного задания"));
            break;
        }
        PendingHit *phits = NULL;
        uint32_t n_phits = 0;
        if (bip_collect_hits(cur, g_feeder_threads, &phits, &n_phits) != 0) {
            sched_cancel_bip(&g_sched, cur_slot);
            bip_free_ex(w->be, w->ctx, cur);
            if (next) {
                sched_cancel_bip(&g_sched, next_slot);
                bip_free_ex(w->be, w->ctx, next);
            }
            worker_set_error(w, tr("out of memory", "не хватает памяти"));
            break;
        }
        double elapsed = now_sec() - tb;
        w->be->tune_chunk(w->ctx, 2048, cur->n, elapsed);
        sched_complete_bip_hits(&g_sched, cur_slot, cur->n, phits, n_phits);

        mutex_lock(&stat_lock);
        w->phrases += cur->n;
        uint64_t wp = w->phrases;
        mutex_unlock(&stat_lock);
        status_update_device(w->slot, wp, w->batch_n, "searching");

        bip_free_ex(w->be, w->ctx, cur);
        cur = next;
        cur_slot = next_slot;

        w->batch_n = adapt_batch_n(w->batch_n, min_n, max_n, elapsed);
        if (getenv("GRAMVANITY_DEBUG")) {
            uint32_t cur_chunk = 0;
            double cur_cost = 0, cur_iter_time = 0;
            w->be->get_tuning(w->ctx, &cur_chunk, &cur_cost, &cur_iter_time);
            fprintf(stderr, "worker[%d:%s]: n=%u loop %.3f s, profiled/iter %.2e s, chunk %u\n",
                    w->slot, w->be->name, w->batch_n, elapsed, cur_iter_time, cur_chunk);
        }

        if (g_stop || g_ctrl_stop || sched_stop_requested(&g_sched)) {
            if (cur) {
                sched_cancel_bip(&g_sched, cur_slot);
                bip_free_ex(w->be, w->ctx, cur);
                cur = NULL;
            }
            break;
        }
        worker_power_pause(elapsed);
    }
}

static int run_ton_s2_batch(WorkerCtx *w, int slot, TonCand *cands, uint32_t n) {
    TonBatch s2 = {0};
    s2.n = n;
    s2.cand = cands;
    s2.keys = malloc((size_t)n * 128);
    s2.out = malloc((size_t)n * 32);
    s2.pub = malloc((size_t)n * 32);
    if (!s2.keys || !s2.out || !s2.pub) {
        sched_cancel_ton_s2(&g_sched, slot);
        crypto_wipe(cands, (size_t)n * sizeof(TonCand));
        free(cands);
        if (s2.keys) crypto_wipe(s2.keys, (size_t)n * 128);
        if (s2.out)  crypto_wipe(s2.out,  (size_t)n * 32);
        free(s2.keys); free(s2.out); free(s2.pub);
        worker_set_error(w, tr("out of memory", "не хватает памяти"));
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) key_block(cands[i].ent, 64, s2.keys + (size_t)i * 16);
    ComputeJob *j = NULL;
    if (w->be->job_submit(w->ctx, &j, s2.keys, n, SALT_KIND_TON_DEFAULT, TON_ITERS, 0, 4, s2.out, s2.pub) != 0) {
        sched_cancel_ton_s2(&g_sched, slot);
        crypto_wipe(cands, (size_t)n * sizeof(TonCand));
        crypto_wipe(s2.keys, (size_t)n * 128);
        crypto_wipe(s2.out, (size_t)n * 32);
        free(cands); free(s2.keys); free(s2.out); free(s2.pub);
        worker_set_error(w, tr("compute job submission failed", "не удалось отправить вычислительное задание"));
        return -1;
    }
    int wrc = w->be->job_wait(w->ctx, j, NULL);
    w->be->job_release(w->ctx, j);
    if (wrc == GV_JOB_CANCELLED) {
        sched_cancel_ton_s2(&g_sched, slot);
        crypto_wipe(cands, (size_t)n * sizeof(TonCand));
        crypto_wipe(s2.keys, (size_t)n * 128);
        crypto_wipe(s2.out, (size_t)n * 32);
        free(cands); free(s2.keys); free(s2.out); free(s2.pub);
        return -2;
    }
    if (wrc != 0) {
        sched_cancel_ton_s2(&g_sched, slot);
        crypto_wipe(cands, (size_t)n * sizeof(TonCand));
        crypto_wipe(s2.keys, (size_t)n * 128);
        crypto_wipe(s2.out, (size_t)n * 32);
        free(cands); free(s2.keys); free(s2.out); free(s2.pub);
        worker_set_error(w, tr("compute job wait failed", "ошибка ожидания вычислительного задания"));
        return -1;
    }
    PendingHit *phits = NULL;
    uint32_t n_phits = 0;
    if (ton_collect_hits(&s2, g_feeder_threads, &phits, &n_phits) != 0) {
        sched_cancel_ton_s2(&g_sched, slot);
        crypto_wipe(cands, (size_t)n * sizeof(TonCand));
        crypto_wipe(s2.keys, (size_t)n * 128);
        crypto_wipe(s2.out, (size_t)n * 32);
        free(cands); free(s2.keys); free(s2.out); free(s2.pub);
        worker_set_error(w, tr("out of memory", "не хватает памяти"));
        return -1;
    }
    sched_complete_ton_s2_hits(&g_sched, slot, n, phits, n_phits);
    mutex_lock(&stat_lock);
    w->phrases += n;
    uint64_t wp = w->phrases;
    mutex_unlock(&stat_lock);
    status_update_device(w->slot, wp, w->batch_n, "searching");
    crypto_wipe(cands, (size_t)n * sizeof(TonCand));
    crypto_wipe(s2.keys, (size_t)n * 128);
    crypto_wipe(s2.out, (size_t)n * 32);
    free(cands); free(s2.keys); free(s2.out); free(s2.pub);
    return 0;
}

static void worker_ton_loop(WorkerCtx *w) {
    uint32_t init_n = 16384u, max_n = (1u << 20);
    w->be->batch_bounds(w->ctx, opt.mode, &init_n, &max_n);
    if (!init_n) init_n = 16384u;
    if (max_n && init_n > max_n) init_n = max_n;
    uint32_t min_n = w->is_gpu ? (init_n < 4096u ? init_n : 4096u) : (init_n < 128u ? init_n : 128u);
    if (max_n && min_n > max_n) min_n = max_n;
    w->batch_n = init_n;
    uint32_t gpu_s2_def = (max_n && max_n < 16384u) ? max_n : 16384u;
    uint32_t def_s2 = w->is_gpu ? gpu_s2_def : 64u;
    uint32_t ton_stage2 = (opt.dump && (uint32_t)opt.dump < def_s2) ? (uint32_t)opt.dump : def_s2;

    for (;;) {
        if (g_stop || g_ctrl_stop || sched_stop_requested(&g_sched)) break;
        double tb = now_sec();
        int did_work = 0;

        int s2_slot = -1;
        TonCand *s2_cands = NULL;
        uint32_t s2_n = 0;
        int s2_rc = sched_alloc_ton_s2(&g_sched, ton_stage2, w->is_gpu, 0, &s2_slot, &s2_cands, &s2_n);
        if (s2_rc < 0) {
            worker_set_error(w, tr("out of memory", "не хватает памяти"));
            break;
        }
        if (s2_rc > 0) {
            int rc = run_ton_s2_batch(w, s2_slot, s2_cands, s2_n);
            if (rc != 0) break;
            worker_power_pause(now_sec() - tb);
            continue;
        }

        if (g_stop || g_ctrl_stop || sched_stop_requested(&g_sched)) break;

        int s1_slot = -1, is_bf = 0;
        uint64_t s1_base = 0;
        uint32_t s1_got = 0;
        if (sched_alloc_ton_s1(&g_sched, w->batch_n, w->is_gpu, &s1_slot, &s1_base, &s1_got, &is_bf)) {
            did_work = 1;
            double ts1 = now_sec();
            TonBatch b = {0};
            b.n = s1_got;
            b.base = s1_base;
            b.rnd = det.enabled ? NULL : malloc((size_t)s1_got * 33);
            b.cand = malloc((size_t)s1_got * sizeof(TonCand));
            b.keys = malloc((size_t)s1_got * 128);
            b.out = malloc((size_t)s1_got * 8);
            if ((!det.enabled && !b.rnd) || !b.cand || !b.keys || !b.out) {
                sched_cancel_ton_s1(&g_sched, s1_slot);
                free(b.rnd); free(b.cand); free(b.keys); free(b.out);
                worker_set_error(w, tr("out of memory", "не хватает памяти"));
                break;
            }
            if (!det.enabled) random_bytes(b.rnd, (size_t)s1_got * 33);
            hostpool_run_default(g_feeder_threads, ton_prep_fn, &b);
            ComputeJob *j = NULL;
            if (w->be->job_submit(w->ctx, &j, b.keys, s1_got, SALT_KIND_TON_VERSION, TON_BASIC_ITERS, 0, 1, b.out, NULL) != 0) {
                sched_cancel_ton_s1(&g_sched, s1_slot);
                crypto_wipe(b.cand, (size_t)s1_got * sizeof(TonCand));
                crypto_wipe(b.keys, (size_t)s1_got * 128);
                if (b.rnd) crypto_wipe(b.rnd, (size_t)s1_got * 33);
                free(b.rnd); free(b.cand); free(b.keys); free(b.out);
                worker_set_error(w, tr("compute job submission failed", "не удалось отправить вычислительное задание"));
                break;
            }
            int wrc = w->be->job_wait(w->ctx, j, NULL);
            if (wrc == GV_JOB_CANCELLED) {
                w->be->job_release(w->ctx, j);
                sched_cancel_ton_s1(&g_sched, s1_slot);
                crypto_wipe(b.cand, (size_t)s1_got * sizeof(TonCand));
                crypto_wipe(b.keys, (size_t)s1_got * 128);
                if (b.rnd) crypto_wipe(b.rnd, (size_t)s1_got * 33);
                free(b.rnd); free(b.cand); free(b.keys); free(b.out);
                break;
            }
            if (wrc != 0) {
                w->be->job_release(w->ctx, j);
                sched_cancel_ton_s1(&g_sched, s1_slot);
                crypto_wipe(b.cand, (size_t)s1_got * sizeof(TonCand));
                crypto_wipe(b.keys, (size_t)s1_got * 128);
                if (b.rnd) crypto_wipe(b.rnd, (size_t)s1_got * 33);
                free(b.rnd); free(b.cand); free(b.keys); free(b.out);
                worker_set_error(w, tr("compute job wait failed", "ошибка ожидания вычислительного задания"));
                break;
            }
            double s1_elapsed = now_sec() - ts1;
            w->be->tune_chunk(w->ctx, TON_BASIC_ITERS, s1_got, s1_elapsed);
            w->be->job_release(w->ctx, j);
            w->batch_n = adapt_batch_n(w->batch_n, min_n, max_n, s1_elapsed);

            TonCand *local_surv = NULL;
            uint32_t n_local = 0, cap_local = 0;
            for (uint32_t i = 0; i < s1_got; i++) {
                if ((b.out[i] >> 56) != 0) continue;
                if (n_local == cap_local) {
                    uint32_t ncap = cap_local ? cap_local * 2 : 64;
                    TonCand *p = malloc((size_t)ncap * sizeof(TonCand));
                    if (!p) {
                        if (local_surv) { crypto_wipe(local_surv, (size_t)n_local * sizeof(TonCand)); free(local_surv); }
                        sched_cancel_ton_s1(&g_sched, s1_slot);
                        crypto_wipe(b.cand, (size_t)s1_got * sizeof(TonCand));
                        crypto_wipe(b.keys, (size_t)s1_got * 128);
                        if (b.rnd) crypto_wipe(b.rnd, (size_t)s1_got * 33);
                        free(b.rnd); free(b.cand); free(b.keys); free(b.out);
                        worker_set_error(w, tr("out of memory", "не хватает памяти"));
                        return;
                    }
                    if (local_surv && n_local > 0)
                        memcpy(p, local_surv, (size_t)n_local * sizeof(TonCand));
                    if (local_surv) {
                        crypto_wipe(local_surv, (size_t)n_local * sizeof(TonCand));
                        free(local_surv);
                    }
                    local_surv = p;
                    cap_local = ncap;
                }
                local_surv[n_local++] = b.cand[i];
            }
            crypto_wipe(b.cand, (size_t)s1_got * sizeof(TonCand));
            crypto_wipe(b.keys, (size_t)s1_got * 128);
            if (b.rnd) crypto_wipe(b.rnd, (size_t)s1_got * 33);
            free(b.rnd); free(b.cand); free(b.keys); free(b.out);
            if (sched_complete_ton_s1(&g_sched, s1_slot, s1_got, local_surv, n_local) != 0) {
                worker_set_error(w, tr("out of memory", "не хватает памяти"));
                break;
            }
        }

        if (!did_work) {
            if (sched_ton_check_exhausted(&g_sched)) break;
            sleep_ms(25);
            continue;
        }
        worker_power_pause(now_sec() - tb);
    }
}

static void sync_devices_metadata(void) {
    StatusDevice sdevs[STATUS_DEVICES_MAX];
    RunLockDevice rdevs[RUNLOCK_DEVICES_MAX];
    int n = g_n_workers < STATUS_DEVICES_MAX ? g_n_workers : STATUS_DEVICES_MAX;
    for (int i = 0; i < n; i++) {
        const WorkerCtx *w = &g_workers[i];
        memset(&sdevs[i], 0, sizeof sdevs[i]);
        sdevs[i].index = w->dev_idx;
        snprintf(sdevs[i].device_key, sizeof sdevs[i].device_key, "%s", w->phys.device_key);
        snprintf(sdevs[i].type, sizeof sdevs[i].type, "%s", device_kind_name(w->phys.kind));
        snprintf(sdevs[i].backend, sizeof sdevs[i].backend, "%s", w->be ? w->be->name : "");
        snprintf(sdevs[i].name, sizeof sdevs[i].name, "%s", w->live.name[0] ? w->live.name : w->phys.name);
        snprintf(sdevs[i].runtime, sizeof sdevs[i].runtime, "%s", w->live.runtime_ver);
        sdevs[i].power = opt.power;
        sdevs[i].phrases = w->phrases;
        sdevs[i].batch_n = w->batch_n;
        snprintf(sdevs[i].state, sizeof sdevs[i].state, "starting");

        memset(&rdevs[i], 0, sizeof rdevs[i]);
        rdevs[i].index = sdevs[i].index;
        snprintf(rdevs[i].device_key, sizeof rdevs[i].device_key, "%s", sdevs[i].device_key);
        snprintf(rdevs[i].type, sizeof rdevs[i].type, "%s", sdevs[i].type);
        snprintf(rdevs[i].backend, sizeof rdevs[i].backend, "%s", sdevs[i].backend);
        snprintf(rdevs[i].name, sizeof rdevs[i].name, "%s", sdevs[i].name);
        snprintf(rdevs[i].runtime, sizeof rdevs[i].runtime, "%s", sdevs[i].runtime);
    }
    status_set_devices(sdevs, n);
    runlock_set_devices(rdevs, n);
}

static void publish_devices_stop_summary(void) {
    if (g_n_workers <= 0) return;
    char buf[16384];
    size_t o = 0;
    int w = snprintf(buf + o, sizeof buf - o, "%s", tr("devices:\n", "устройства:\n"));
    if (w > 0 && o + (size_t)w < sizeof buf) o += (size_t)w;
    for (int i = 0; i < g_n_workers; i++) {
        const WorkerCtx *wk = &g_workers[i];
        mutex_lock(&stat_lock);
        uint64_t phr = wk->phrases;
        mutex_unlock(&stat_lock);
        w = snprintf(buf + o, sizeof buf - o, "  [%d] %s (%s, %s): %llu %s\n",
                     wk->dev_idx,
                     wk->live.name[0] ? wk->live.name : wk->phys.name,
                     wk->be ? wk->be->name : "?",
                     wk->live.runtime_ver,
                     (unsigned long long)phr,
                     tr("phrases", "фраз"));
        if (w > 0 && o + (size_t)w < sizeof buf) o += (size_t)w;
    }
    hits_set_devices_summary(buf);
}

static void worker_main(void *arg) {
    WorkerCtx *w = (WorkerCtx *)arg;
    status_update_device(w->slot, w->phrases, w->batch_n, "searching");
    if (opt.mode != TON24) worker_bip_loop(w);
    else worker_ton_loop(w);
    mutex_lock(&stat_lock);
    int he = w->has_err;
    uint64_t wp = w->phrases;
    mutex_unlock(&stat_lock);
    status_update_device(w->slot, wp, w->batch_n, he ? "failed" : "stopped");
}

// EN: Unified teardown barrier required on EVERY exit path (--dump, --bench, --stop-after,
// EN: --tries, all_targets_done, g_stop, --control, worker error). Stops allocation, joins all
// EN: worker threads, optionally flushes pending ton-24 survivors, then destroys HostPool,
// EN: RangeScheduler and all compute contexts.
// RU: Единый барьер завершения для ВСЕХ путей выхода (--dump, --bench, --stop-after, --tries,
// RU: all_targets_done, g_stop, --control, ошибка воркера). Останавливает раздачу, джойнит все
// RU: потоки, при необходимости сбрасывает выживших ton-24, затем освобождает HostPool,
// RU: RangeScheduler и все контексты устройств.
static int workers_stop_and_join(int flush_ton_survivors, char *err_out, size_t err_cap) {
    if (err_out && err_cap) err_out[0] = 0;
    if (g_workers_stopped) return 0;
    g_workers_stopped = 1;

    sched_request_stop(&g_sched);
    for (int i = 0; i < g_n_workers; i++) {
        if (g_workers[i].started) {
            thread_join(&g_workers[i].thread);
            g_workers[i].started = 0;
        }
    }

    int any_err = 0;
    for (int i = 0; i < g_n_workers; i++) {
        mutex_lock(&stat_lock);
        int he = g_workers[i].has_err;
        if (he && !any_err) {
            any_err = 1;
            if (err_out && err_cap)
                snprintf(err_out, err_cap, "%s", g_workers[i].err_msg);
        }
        mutex_unlock(&stat_lock);
    }

    if (!any_err && flush_ton_survivors && opt.mode == TON24 && g_n_workers > 0) {
        WorkerCtx *fw = &g_workers[0];
        for (int i = 0; i < g_n_workers; i++) {
            if (g_workers[i].is_gpu) { fw = &g_workers[i]; break; }
        }
        // EN: Detach scheduler stop_flag on the flush worker so CPU-only --stop-after / exhaustion
        // EN: flush actually completes pending stage-2 survivors (g_stop / g_ctrl_stop still cancel).
        // RU: Отключаем stop_flag планировщика на воркере сброса, чтобы CPU-режим завершил
        // RU: оставшихся выживших стадии 2 (g_stop / g_ctrl_stop по-прежнему прерывают работу).
        if (fw->be && fw->be->set_cancel)
            fw->be->set_cancel(fw->ctx, NULL);
        uint32_t flush_max = 0;
        if (fw->be && fw->be->batch_bounds)
            fw->be->batch_bounds(fw->ctx, opt.mode, NULL, &flush_max);
        uint32_t flush_cap = fw->is_gpu ? 16384u : 64u;
        if (flush_max && flush_max < flush_cap) flush_cap = flush_max;
        while (sched_ton_fifo_len(&g_sched) > 0 && !g_stop && !g_ctrl_stop && !all_targets_done()) {
            int s2_slot = -1;
            TonCand *s2_cands = NULL;
            uint32_t s2_n = 0;
            int s2_rc = sched_alloc_ton_s2(&g_sched, flush_cap, 1, 1, &s2_slot, &s2_cands, &s2_n);
            if (s2_rc < 0) {
                any_err = 1;
                if (err_out && err_cap)
                    snprintf(err_out, err_cap, "%s", tr("out of memory", "не хватает памяти"));
                break;
            }
            if (s2_rc == 0) break;
            int rc = run_ton_s2_batch(fw, s2_slot, s2_cands, s2_n);
            if (rc == -1) {
                any_err = 1;
                mutex_lock(&stat_lock);
                if (err_out && err_cap)
                    snprintf(err_out, err_cap, "%s", fw->err_msg[0] ? fw->err_msg : "ton-24 flush failed");
                mutex_unlock(&stat_lock);
                break;
            }
            if (rc != 0) break;
        }
    }

    hostpool_set_default(NULL);
    hostpool_destroy(g_feeder_pool);
    g_feeder_pool = NULL;

    sched_destroy(&g_sched);

    for (int i = 0; i < g_n_workers; i++) {
        if (g_workers[i].ctx && g_workers[i].be) {
            g_workers[i].be->ctx_destroy(g_workers[i].ctx);
            g_workers[i].ctx = NULL;
        }
    }
    publish_devices_stop_summary();
    return any_err;
}

// EN: The search coordinator loop: launches one worker thread per selected device, polls stop
// EN: conditions (including --control mid-batch for CPU ton-24), prints progress, and always
// EN: runs workers_stop_and_join() before closing dump_fp, exiting bench or saving terminal state.
// RU: Цикл-координатор: запускает по потоку на каждое выбранное устройство, опрашивает условия
// RU: остановки (включая --control посреди длинных CPU ton-24 пакетов), печатает прогресс и всегда
// RU: вызывает workers_stop_and_join() до закрытия dump_fp, выхода bench и финального сохранения.
static void run_search_loop(int real_search) {
    if (!opt.dump && !opt.bench) hits_preallocate_stop_buffer();
    install_signal_handlers();
    session_start_time = now_sec();
    session_start_done = total_done;
    LoopState st = {0};
    if (det.enabled) {
        mutex_lock(&stat_lock);
        st.session_start_index = det.s1_next;
        mutex_unlock(&stat_lock);
    }
    st.start = st.last_print = now_sec();
    st.last_done = session_start_done;
    st.n = 0;
    g_workers[0].be->batch_bounds(g_workers[0].ctx, opt.mode, &st.n, NULL);
    if (!st.n) st.n = 16384u;

    // EN: Backpressure: cap in-flight lag so a slow CPU/iGPU cannot cause unbounded memory growth.
    // RU: Противодавление: ограничиваем отставание, чтобы медленный CPU/iGPU не вызвал рост памяти.
    uint64_t max_lag = 0;
    if (g_n_workers > 1 && det.enabled) {
        max_lag = opt.mode == TON24 ? (1u << 21) : (1u << 22);
    }
    sched_init(&g_sched, opt.mode == TON24, det.enabled, g_n_gpu_workers, max_lag, real_search);
    for (int i = 0; i < g_n_workers; i++) {
        if (g_workers[i].be && g_workers[i].be->set_cancel)
            g_workers[i].be->set_cancel(g_workers[i].ctx, sched_cancel_ptr(&g_sched));
    }
    g_feeder_pool = hostpool_create(g_feeder_threads, 0);
    if (!g_feeder_pool) {
        sched_destroy(&g_sched);
        die(tr("out of memory", "не хватает памяти"));
    }
    hostpool_set_default(g_feeder_pool);
    g_workers_stopped = 0;

    for (int i = 0; i < g_n_workers; i++) {
        if (thread_start(&g_workers[i].thread, worker_main, &g_workers[i], !g_workers[i].is_gpu) != 0) {
            char werr[512] = "";
            workers_stop_and_join(0, werr, sizeof werr);
            die(tr("thread start failed", "не удалось запустить поток"));
        }
        g_workers[i].started = 1;
    }

    for (;;) {
        sleep_ms(50);

        char werr[512] = "";
        int any_worker_err = 0;
        for (int i = 0; i < g_n_workers; i++) {
            mutex_lock(&stat_lock);
            if (g_workers[i].has_err) {
                any_worker_err = 1;
                snprintf(werr, sizeof werr, "%s", g_workers[i].err_msg);
            }
            mutex_unlock(&stat_lock);
            if (any_worker_err) break;
        }
        if (any_worker_err) {
            workers_stop_and_join(0, werr, sizeof werr);
            die_reason("gpu_error", "%s", werr[0] ? werr : tr("compute worker failed", "ошибка вычислительного воркера"));
        }

        if (g_stop) {
            const char *why = g_stop == 1 ? tr("interrupted (Ctrl+C)", "прервано (Ctrl+C)")
                                          : tr("console closed", "окно консоли закрыто");
            if (opt.set_status) {
                status_set_state(ST_STOPPING, "signal", why);
                status_force();
            }
            printf(tr("\nstop requested, finishing the current batch...\n",
                      "\nзапрошена остановка, завершаем текущий пакет...\n"));
            if (workers_stop_and_join(0, werr, sizeof werr) != 0)
                die_reason("gpu_error", "%s", werr[0] ? werr : tr("compute worker failed", "ошибка вычислительного воркера"));
            save_all_and_report_status(why, ST_STOPPED, "signal", 0);
        }
        if (opt.set_control) {
            static uint64_t last_reload_seq;
            static int last_failed_prio = -1;
            ControlCmd cmd = {0};
            int kind = g_ctrl_stop ? CONTROL_CMD_STOP : control_poll_ex(&cmd);
            if (kind == CONTROL_CMD_POWER && cmd.power >= 1 && cmd.power <= 100) {
                int cur_p = __atomic_load_n(&opt.power, __ATOMIC_RELAXED);
                if (cmd.power != cur_p) {
                    __atomic_store_n(&opt.power, cmd.power, __ATOMIC_RELAXED);
                    if (opt.set_status) {
                        status_set_power(cmd.power);
                        status_force();
                    }
                    printf(tr("\npower updated via control file: %d%%\n",
                              "\nмощность обновлена через файл управления: %d%%\n"), cmd.power);
                    fflush(stdout);
                }
            } else if (kind == CONTROL_CMD_PRIORITY) {
                int cur_pr = __atomic_load_n(&opt.priority, __ATOMIC_RELAXED);
                if (cmd.priority != cur_pr && cmd.priority != last_failed_prio) {
                    int prc = platform_set_process_priority(cmd.priority);
                    if (prc == 0) {
                        last_failed_prio = -1;
                        __atomic_store_n(&opt.priority, cmd.priority, __ATOMIC_RELAXED);
                        if (opt.set_status) {
                            status_set_priority(cmd.priority);
                            status_force();
                        }
                        printf(tr("\npriority updated via control file: %s\n",
                                  "\nприоритет обновлён через файл управления: %s\n"),
                               platform_priority_name(cmd.priority));
                        fflush(stdout);
                    } else if (prc == -2) {
                        last_failed_prio = cmd.priority;
                        fprintf(stderr, tr("\nwarning: cannot raise process priority to '%s' without elevated privileges\n",
                                           "\nпредупреждение: нельзя повысить приоритет процесса до '%s' без прав администратора\n"),
                                platform_priority_name(cmd.priority));
                    } else {
                        last_failed_prio = cmd.priority;
                    }
                }
            } else if (kind == CONTROL_CMD_RELOAD_TARGETS && cmd.reload_seq > last_reload_seq) {
                last_reload_seq = cmd.reload_seq;
                char *tbuf = NULL;
                size_t tlen = 0;
                char rerr[256] = "";
                if (!opt.set_targets_file) {
                    snprintf(rerr, sizeof rerr, "live target reload requires --targets-file");
                    if (opt.set_status) {
                        status_set_reload_result(cmd.reload_seq, rerr);
                        status_force();
                    }
                    fprintf(stderr, tr("\ntarget reload #%llu failed: %s\n",
                                       "\nперезагрузка целей #%llu не удалась: %s\n"),
                            (unsigned long long)cmd.reload_seq, rerr);
                } else if (control_targets_read(&tbuf, &tlen, CONTROL_TARGETS_MAX_BYTES, rerr, sizeof rerr) != 0) {
                    if (opt.set_status) {
                        status_set_reload_result(cmd.reload_seq, rerr);
                        status_force();
                    }
                    fprintf(stderr, tr("\ntarget reload #%llu failed: %s\n",
                                       "\nперезагрузка целей #%llu не удалась: %s\n"),
                            (unsigned long long)cmd.reload_seq, rerr);
                } else {
                    TargetSnapshot *next_snap = NULL;
                    int prc = targets_parse_live_text(tbuf, tlen, job_dir, &next_snap, rerr, sizeof rerr);
                    free(tbuf);
                    if (prc != 0 || !next_snap) {
                        if (opt.set_status) {
                            status_set_reload_result(cmd.reload_seq, rerr[0] ? rerr : "invalid targets file");
                            status_force();
                        }
                        fprintf(stderr, tr("\ntarget reload #%llu rejected: %s\n",
                                           "\nперезагрузка целей #%llu отклонена: %s\n"),
                                (unsigned long long)cmd.reload_seq, rerr[0] ? rerr : "invalid targets file");
                    } else {
                        if (det.enabled) checkpoint_pregrow_for_snapshot(next_snap);
                        hits_preallocate_stop_buffer_for_snapshot(next_snap);
                        mutex_lock(&stat_lock);
                        TargetSnapshot *old_snap = target_snap_swap_locked(next_snap, cmd.reload_seq);
                        int new_nt = next_snap->n_targets;
                        mutex_unlock(&stat_lock);
                        target_snap_release(old_snap);
                        if (det.enabled && checkpoint_save() != 0) checkpoint_save_warn();
                        if (opt.set_status) {
                            status_set_reload_result(cmd.reload_seq, NULL);
                            status_force();
                        }
                        printf(tr("\ntargets hot-reloaded (gen %llu, %d targets)\n",
                                  "\nцели обновлены на лету (поколение %llu, целей: %d)\n"),
                               (unsigned long long)cmd.reload_seq, new_nt);
                        fflush(stdout);
                    }
                }
            } else if (kind == CONTROL_CMD_STOP) {
                g_ctrl_stop = 1;
                const char *why = tr("stop requested via control file",
                                     "запрошена остановка через файл управления");
                if (opt.set_status) {
                    status_set_state(ST_STOPPING, "control", why);
                    status_force();
                }
                printf(tr("\nstop requested via control file, finishing the current batch...\n",
                          "\nзапрошена остановка через файл управления, завершаем текущий пакет...\n"));
                if (workers_stop_and_join(0, werr, sizeof werr) != 0)
                    die_reason("gpu_error", "%s", werr[0] ? werr : tr("compute worker failed", "ошибка вычислительного воркера"));
                save_all_and_report_status(why, ST_STOPPED, "control", 0);
            }
        }
        if (real_search && all_targets_done()) {
            if (workers_stop_and_join(0, werr, sizeof werr) != 0)
                die_reason("gpu_error", "%s", werr[0] ? werr : tr("compute worker failed", "ошибка вычислительного воркера"));
            save_all_and_report_status(tr("all target counts reached", "все счётчики целей достигнуты"),
                                       ST_COMPLETED, "all_targets_done", 0);
        }

        double now = now_sec(), el = now - st.start;
        mutex_lock(&stat_lock);
        double done = total_done;
        int dmp = dumped;
        uint64_t s1_now = det.enabled ? det.s1_next : 0;
        mutex_unlock(&stat_lock);

        if (opt.dump && dmp >= opt.dump) {
            if (workers_stop_and_join(0, werr, sizeof werr) != 0) {
                fclose(dump_fp);
                die_reason("gpu_error", "%s", werr[0] ? werr : tr("compute worker failed", "ошибка вычислительного воркера"));
            }
            fclose(dump_fp);
            printf(tr("dumped %d phrases with their addresses (%s) to %s\n",
                      "записано %d фраз с их адресами (%s) в %s\n"), dmp, wallet_desc(), opt.dump_file);
            exit(0);
        }
        if (opt.stop_after && det.enabled && !opt.dump && !opt.bench &&
            s1_now - st.session_start_index >= opt.stop_after) {
            const char *why = tr("stopped by --stop-after", "остановлено по --stop-after");
            if (opt.set_status) {
                status_set_state(ST_STOPPING, "stop_after", why);
                status_force();
            }
            if (workers_stop_and_join(1, werr, sizeof werr) != 0)
                die_reason("gpu_error", "%s", werr[0] ? werr : tr("compute worker failed", "ошибка вычислительного воркера"));
            if (real_search && all_targets_done())
                save_all_and_report_status(tr("all target counts reached", "все счётчики целей достигнуты"),
                                           ST_COMPLETED, "all_targets_done", 0);
            save_all_and_report_status(why, ST_STOPPED, "stop_after", 0);
        }
        if (opt.bench > 0 && el >= opt.bench) {
            if (workers_stop_and_join(0, werr, sizeof werr) != 0)
                die_reason("gpu_error", "%s", werr[0] ? werr : tr("compute worker failed", "ошибка вычислительного воркера"));
            el = now_sec() - st.start;
            if (el < 0.001) el = 0.001;
            mutex_lock(&stat_lock);
            done = total_done;
            mutex_unlock(&stat_lock);
            if (done <= 0) {
                printf(tr("bench %s: no batch finished in %.0f s (batch %u, power %d%%), increase --bench or --power\n",
                          "bench %s: за %.0f с не завершён ни один пакет (пакет %u, мощность %d%%), увеличьте --bench или --power\n"),
                       MODE_NAME[opt.mode], el, g_workers[0].batch_n, opt.power);
                exit(0);
            }
            printf(tr("bench %s: %.0f phrases/s over %.0f s (batch %u, power %d%%); a 5-character ending (2^30) would take ~%.1f h on average\n",
                      "bench %s: %.0f фраз/с за %.0f с (пакет %u, мощность %d%%); окончание из 5 символов (2^30) в среднем заняло бы ~%.1f ч\n"),
                   MODE_NAME[opt.mode], done / el, el, g_workers[0].batch_n, opt.power, pow(2, 30) / (done / el) / 3600);
            exit(0);
        }
        if (sched_is_exhausted(&g_sched)) {
            if (workers_stop_and_join(1, werr, sizeof werr) != 0) {
                if (opt.dump && dump_fp) fclose(dump_fp);
                die_reason("gpu_error", "%s", werr[0] ? werr : tr("compute worker failed", "ошибка вычислительного воркера"));
            }
            if (opt.dump && dump_fp) fclose(dump_fp);
            if (real_search && all_targets_done())
                save_all_and_report_status(tr("all target counts reached", "все счётчики целей достигнуты"),
                                           ST_COMPLETED, "all_targets_done", 0);
            save_all_and_report_status(det.has_end ? tr("range complete", "диапазон завершён")
                                                   : tr("index space exhausted", "пространство индексов исчерпано"),
                                       ST_COMPLETED, det.has_end ? "tries_exhausted" : "index_exhausted", 0);
        }
        if (opt.set_status) status_tick();
        if (!opt.bench && !opt.dump && now - st.last_print >= 30) {
            print_progress(&st, done, now);
            st.last_print = now;
            st.last_done = done;
        }
        if (!wait_printed && n_targets > 0 && !opt.bench && !opt.dump)
            print_wait_estimate(&st, st.start, done);
    }
}

// ---------------------------------------------------------------- main

static int real_main(int argc, char **argv) {
#ifdef _WIN32
    // EN: Harden Windows DLL search order (CWE-427): remove CWD from the search path while
    // EN: preserving default/user/application directories so non-DCH GPU ICD drivers can still
    // EN: load their sibling DLLs; dynlib_open() independently pins nvcuda.dll/OpenCL.dll to System32.
    // RU: Усиливаем порядок поиска DLL в Windows (CWE-427): убираем CWD из пути поиска,
    // RU: сохраняя стандартные каталоги, чтобы не-DCH GPU-драйверы могли подгружать свои
    // RU: вспомогательные DLL; dynlib_open() отдельно привязывает nvcuda.dll/OpenCL.dll к System32.
    SetDllDirectoryA("");
    {
        typedef BOOL (WINAPI *pfn_SetDefaultDllDirectories)(DWORD);
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        if (k32) {
            pfn_SetDefaultDllDirectories fn =
                (pfn_SetDefaultDllDirectories)(uintptr_t)GetProcAddress(k32, "SetDefaultDllDirectories");
            if (fn) fn(0x00001000u /* LOAD_LIBRARY_SEARCH_DEFAULT_DIRS */);
        }
    }
    setvbuf(stdout, NULL, _IONBF, 0); // EN: the Windows CRT treats line buffering as full buffering
                                      // RU: CRT Windows считает построчную буферизацию полной
#else
    setvbuf(stdout, NULL, _IOLBF, 0);
#endif
    opt.mode = TG;
    opt.count = 1;
    opt.verify = 1;
    opt.threads = cpu_count();
    opt.power = 65;
    opt.priority = PRIO_NORMAL;
    opt.checkpoint_interval = 30;
    opt.status_interval = 2000;
    exe_dir(root_dir, sizeof root_dir);
    { // EN: root = parent of the executable's directory | RU: корень = родитель каталога бинарника
        char *s = strrchr(root_dir, PATH_SEP);
        if (s) *s = 0; else strcpy(root_dir, "..");
    }
    // EN: The language comes from GRAMVANITY_LANG, then --lang overrides it. A bad value in the
    // EN: environment is an error; a bad --lang value is reported by parse_args().
    // RU: Язык берётся из GRAMVANITY_LANG, затем --lang его переопределяет. Неверное значение в
    // RU: окружении — ошибка; неверное значение --lang сообщает parse_args().
    const char *bad_lang = lang_init_env();
    lang_prescan(argc, argv);
    if (bad_lang)
        die(tr("GRAMVANITY_LANG: unsupported value '%s' (expected en or ru)",
               "GRAMVANITY_LANG: неподдерживаемое значение '%s' (ожидается en или ru)"), bad_lang);
    parse_args(argc, argv);
    validate_args();
    // EN: Isolated single-backend probe must run before any lock, mutex or file side effect.
    // RU: Изолированная проверка одного бэкенда запускается до любых блокировок, мьютексов и файлов.
    if (opt.probe_backend) return device_cmd_probe_backend(opt.probe_backend_name, opt.json);
    if (opt.probe_env) return hwprobe_cmd(opt.json);

    mutex_init(&hit_lock);        mutex_tag(&hit_lock, GV_LOCK_HIT);
    mutex_init(&stat_lock);       mutex_tag(&stat_lock, GV_LOCK_STAT);
    mutex_init(&checkpoint_lock); mutex_tag(&checkpoint_lock, GV_LOCK_CHECKPOINT);
    mutex_init(&finish_lock);     mutex_tag(&finish_lock, GV_LOCK_FINISH);

    // EN: CPU-only utility modes that need no GPU and no search state
    // RU: служебные режимы только на CPU, которым не нужны GPU и состояние поиска
    if (opt.selftest_det) return selftest_det();
    if (opt.pattern_info) return cmd_pattern_info();
    if (opt.checkpoint_fix) return cmd_checkpoint_fix();
    if (opt.checkpoint_merge) return cmd_checkpoint_merge();
    if (opt.checkpoint_info) return cmd_checkpoint_info();
    if (opt.set_reveal) return cmd_reveal();
    if (opt.set_derive) return cmd_derive();

    // EN: Validate and configure --control before acquiring the GPU lock or creating any job
    // EN: artifact (docs/ui.md section 5 and 7.1: fail closed on UNC/device/remote/non-ASCII).
    // RU: Проверяем и настраиваем --control до захвата GPU-блокировки и создания артефактов
    // RU: задания (docs/ui.md разделы 5 и 7.1: fail closed на UNC/device/remote/не-ASCII).
    if (opt.set_control) {
        if (control_init(opt.control_path) != 1)
            die_reason("usage_error", tr("--control: invalid or unsupported path: %s",
                                         "--control: неверный или неподдерживаемый путь: %s"),
                       opt.control_path);
    }
    if (opt.set_targets_file) {
        if (control_targets_init(opt.targets_file) != 1)
            die_reason("usage_error", tr("--targets-file: invalid or unsupported path: %s",
                                         "--targets-file: неверный или неподдерживаемый путь: %s"),
                       opt.targets_file);
    }
    if (opt.set_priority && opt.priority != PRIO_NORMAL) {
        int prc = platform_set_process_priority(opt.priority);
        if (prc == -2) {
            fprintf(stderr, tr("warning: cannot raise process priority to '%s' without elevated privileges; continuing at default priority\n",
                               "предупреждение: нельзя повысить приоритет процесса до '%s' без прав администратора; продолжаем с обычным приоритетом\n"),
                    platform_priority_name(opt.priority));
            opt.priority = PRIO_NORMAL;
        } else if (prc != 0) {
            fprintf(stderr, tr("warning: failed to set process priority to '%s'; continuing at default priority\n",
                               "предупреждение: не удалось задать приоритет процесса '%s'; продолжаем с обычным приоритетом\n"),
                    platform_priority_name(opt.priority));
            opt.priority = PRIO_NORMAL;
        }
    }
    status_set_priority(opt.priority);

    int real_search = !opt.bench && !opt.dump && !opt.list_devices;
    g_real_search = real_search;

    // EN: Step 3 of the startup order (docs/ui.md 1.3): probe backends in isolated child
    // EN: processes, deduplicate physical devices across CUDA/OpenCL/CPU and select --device.
    // EN: --list-devices prints the list and exits 0 without creating application data or locks.
    // RU: Шаг 3 порядка запуска (docs/ui.md 1.3): опрашиваем бэкенды в изолированных дочерних
    // RU: процессах, дедуплицируем физические устройства между CUDA/OpenCL/CPU и выбираем
    // RU: --device. --list-devices печатает список и выходит с кодом 0 без создания файлов и локов.
    g_all_npdevs = device_enumerate_all(g_all_pdevs, MAX_PHYS_DEVICES, &g_probes);
    if (opt.list_devices) {
        if (opt.json) {
            device_list_json(g_all_pdevs, g_all_npdevs, &g_probes);
            exit(0);
        }
        for (int i = 0; i < g_all_npdevs; i++) {
            const PhysicalDevice *pd = &g_all_pdevs[i];
            char blist[128] = "";
            size_t bo = 0;
            for (int b = 0; b < pd->n_backends; b++) {
                int w = snprintf(blist + bo, sizeof blist - bo, "%s%s",
                                 b ? "," : "", device_backend_name(pd->backends[b].backend));
                if (w > 0 && bo + (size_t)w < sizeof blist) bo += (size_t)w;
            }
            printf(tr("[%d] %s (%s, %s), %u compute units, %s%s\n",
                      "[%d] %s (%s, %s), %u вычислительных блоков, %s%s\n"),
                   i, pd->name, device_kind_name(pd->kind), blist,
                   pd->compute_units, pd->runtime_ver,
                   pd->warning[0] ? " [low_cu_igpu]" : "");
        }
        if (!g_all_npdevs)
            printf(tr("no compute device found\n", "вычислительные устройства не найдены\n"));
        exit(0);
    }
    if (!g_all_npdevs) {
        die(tr("no compute device found (cuda: %s; opencl: %s; cpu: %s)",
               "вычислительные устройства не найдены (cuda: %s; opencl: %s; cpu: %s)"),
            g_probes.cuda.error[0] ? g_probes.cuda.error : "unavailable",
            g_probes.opencl.error[0] ? g_probes.opencl.error : "unavailable",
            g_probes.cpu.error[0] ? g_probes.cpu.error : "unavailable");
    }
    if (opt.backend != BACKEND_NONE) {
        const ProbeStatus *ps = device_probe_status(&g_probes, (BackendKind)opt.backend);
        if (ps && ps->crashed)
            die_reason("gpu_error", tr("%s backend crashed during probe: %s",
                                       "бэкенд %s упал при проверке: %s"),
                       device_backend_name((BackendKind)opt.backend), ps->error);
    }
    if (opt.set_devices) {
        char serr[512] = "";
        g_n_sel = device_select_spec(g_all_pdevs, g_all_npdevs, opt.devices_spec,
                                     g_sel_idx, MAX_PHYS_DEVICES, serr, sizeof serr);
        if (g_n_sel < 0)
            die_reason("usage_error", "%s", serr[0] ? serr : tr("invalid --devices specification", "неверный список --devices"));
        for (int s = 0; s < g_n_sel; s++) {
            const PhysicalDevice *pd = &g_all_pdevs[g_sel_idx[s]];
            if (device_find_backend(pd, (BackendKind)opt.backend) < 0)
                die_reason("usage_error", tr("--backend %s is not available on device %d (%s)",
                                             "--backend %s недоступен на устройстве %d (%s)"),
                           device_backend_name((BackendKind)opt.backend), g_sel_idx[s], pd->name);
        }
    } else {
        char serr[512] = "";
        int chosen_idx = 0;
        int drc = device_select_default(g_all_pdevs, g_all_npdevs,
                                        opt.device, opt.set_device,
                                        (BackendKind)opt.backend, opt.no_cpu_fallback,
                                        &chosen_idx, serr, sizeof serr);
        if (drc != 0)
            die_reason(drc == -2 ? "gpu_error" : "usage_error", "%s",
                       serr[0] ? serr : tr("cannot select compute device",
                                           "не удалось выбрать вычислительное устройство"));
        g_sel_idx[0] = chosen_idx;
        g_n_sel = 1;
    }
    int chosen_idx = g_sel_idx[0];
    opt.device = chosen_idx; // EN: keep run.lock / status.json in sync | RU: синхронно с run.lock / status.json
    g_phys = g_all_pdevs[chosen_idx];
    g_start_be_idx = device_find_backend(&g_phys, (BackendKind)opt.backend);
    if (g_start_be_idx < 0)
        die_reason("usage_error", tr("--backend %s is not available on device %d (%s)",
                                     "--backend %s недоступен на устройстве %d (%s)"),
                   device_backend_name((BackendKind)opt.backend), chosen_idx, g_phys.name);
    g_be = device_backend_by_kind(g_phys.backends[g_start_be_idx].backend);
    if (!g_be)
        die_reason("gpu_error", tr("unsupported backend on device %d", "неподдерживаемый бэкенд на устройстве %d"), chosen_idx);
    status_set_device_info(g_phys.name, g_phys.backends[g_start_be_idx].runtime_ver);
    status_set_backend(g_be->name);
    runlock_set_backend(g_be->name, g_phys.backends[g_start_be_idx].runtime_ver);
    hits_set_device_name(g_phys.name);
    hits_set_backend_name(g_be->name);

    // EN: Step 4: the canonical backend-independent device keys (docs/ui.md 1.2).
    // RU: Шаг 4: канонические ключи устройств без имени бэкенда (docs/ui.md 1.2).
    char devkey[512];
    GpuLockTarget lock_targets[MAX_PHYS_DEVICES];
    for (int s = 0; s < g_n_sel; s++) {
        const PhysicalDevice *pd = &g_all_pdevs[g_sel_idx[s]];
        if (!pd->device_key[0])
            die(tr("cannot derive the device identity key for device %d",
                   "не удалось вычислить ключ идентичности устройства %d"), g_sel_idx[s]);
        lock_targets[s].device_key = pd->device_key;
        lock_targets[s].device_index = g_sel_idx[s];
        lock_targets[s].device_name = pd->name;
    }
    snprintf(devkey, sizeof devkey, "%s", g_phys.device_key);
    snprintf(g_devkey, sizeof g_devkey, "%s", g_phys.device_key);

    // EN: The target table of a fresh run is built and validated before the lock: a usage
    // EN: error must exit 1 with no GPU lock and no application data (docs/ui.md 3.1).
    // RU: Таблица целей нового запуска строится и проверяется до блокировки: ошибка параметров
    // RU: должна завершать запуск с кодом 1 без GPU-блокировки и данных приложения
    // RU: (docs/ui.md 3.1).
    if (real_search && !opt.resume[0]) {
        if (n_targets == 0 && g_prefix.n == 0 && g_suffix.n == 0)
            die(tr("--suffix or --prefix is required (see --help)",
                   "нужен --suffix или --prefix (см. --help)"));
        if (n_targets == 0) new_target(); // EN: the implicit single target of a plain --suffix/--prefix run
                                          // RU: неявная единственная цель запуска с одним --suffix/--prefix
        targets_prepare();
        targets_validate();
    }

    // EN: Step 5: the mandatory atomic per-device OS locks (sorted by device_key, all-or-nothing).
    // EN: On failure gpulock_acquire_many releases everything it took and prints the error: exit 1
    // EN: with no job folder, no run.lock, no status and no checkpoint.
    // RU: Шаг 5: обязательные атомарные OS-блокировки устройств (по порядку device_key, всё или
    // RU: ничего). При отказе gpulock_acquire_many освобождает всё взятое и печатает ошибку: выход
    // RU: с кодом 1 без папки задания, run.lock, статуса и checkpoint.
    for (int s = 0; s < MAX_PHYS_DEVICES; s++) g_glocks[s].handle = -1;
    if (gpulock_acquire_many(root_dir, lock_targets, g_n_sel, g_glocks, g_gpu_lock_paths))
        exit(1);

    setup_search(real_search);
    // EN: the Windows console-close handler saves state from its own thread once the paths are
    // EN: known; the handler itself is installed later, in run_search_loop().
    // RU: обработчик закрытия консоли Windows сохраняет состояние из своего потока, когда пути
    // RU: уже известны; сам обработчик ставится позже, в run_search_loop().
    set_emergency_save(save_all_and_report);

    // EN: step 8 of the startup order (docs/ui.md 1.3): the diagnostic <job>/run.lock snapshot is
    // EN: written for every real search (--bench/--dump/--list-devices write none; --random and
    // EN: --resume are real searches) once the GPU lock is held and the job folder exists. The
    // EN: fields come from devs[opt.device].name, devkey and opt; the run id comes from
    // EN: status_run(). The call precedes install_signal_handlers() in run_search_loop()
    // EN: (main.c:958 -> platform.c:554): until the handler is registered, console events
    // EN: terminate the process by default and no removal path exists in that window.
    // RU: шаг 8 порядка запуска (docs/ui.md 1.3): диагностический snapshot <job>/run.lock пишется
    // RU: для каждого реального поиска (--bench/--dump/--list-devices не пишут; --random и
    // RU: --resume - реальные поиски) после захвата GPU-блокировки и создания папки задания.
    // RU: Поля берутся из devs[opt.device].name, devkey и opt; run-id - из status_run(). Вызов
    // RU: предшествует install_signal_handlers() в run_search_loop() (main.c:958 ->
    // RU: platform.c:554): до регистрации обработчика console events завершают процесс по
    // RU: умолчанию, пути удаления в этом окне нет.
    if (real_search)
        runlock_init(job_dir, g_phys.name, devkey);

    // EN: step 9 of the startup order (docs/ui.md 1.3): write the initial status.json as
    // EN: `starting` when --status is active, then register the fatal-status hook only if
    // EN: status_init succeeded (rc == 1), before step 10 so startup self-test failures record
    // EN: failed/gpu_error. rc == 0 means the initial write failed (warned once, disabled,
    // EN: search continues); rc == -1 means unusable path (fail closed, exit 1).
    // RU: шаг 9 порядка запуска (docs/ui.md 1.3): пишем начальный status.json как `starting`
    // RU: при активном --status, затем регистрируем фатальный хук только при успехе
    // RU: status_init (rc == 1), до шага 10, чтобы сбой стартового self-test записался как
    // RU: failed/gpu_error. rc == 0 — сбой начальной записи (предупреждение, статус отключён,
    // RU: поиск продолжается); rc == -1 — непригодный путь (fail closed, выход 1).
    if (opt.set_status) {
        int st_rc = status_init(opt.status_path, opt.status_interval);
        if (st_rc < 0) exit(1);
        if (st_rc == 1) set_fatal_hook(status_fatal_hook);
    }

    // EN: step 10 of the startup order: the OpenCL context, the kernels and the startup
    // EN: self-test come after the lock, the resume load and the job folder.
    // RU: шаг 10 порядка запуска: контекст OpenCL, ядра и стартовый self-test идут после
    // RU: блокировки, загрузки resume и папки задания.
    init_gpu_and_selftest();
    sync_devices_metadata();
    if (g_real_search && g_devkey[0])
        runlock_init(job_dir, g_dev.name, g_devkey);

    int expected_active = 0;
    double expected = expected_tries_remaining(&expected_active);
    print_banner(real_search, expected, expected_active);

    if (opt.set_status) {
        status_set_state(ST_SEARCHING, NULL, "");
        status_force();
    }

    run_search_loop(real_search);
    return 0;
}

// EN: Windows converts the Unicode command line to the active ANSI code page before main() sees
// EN: argv, so names like "Паша" can arrive as "????" on a non-Cyrillic system. Rebuild argv as UTF-8
// EN: from the wide command line instead. Other platforms pass their byte arguments through unchanged.
// RU: Windows преобразует Unicode-командную строку в активную ANSI-кодовую страницу до того, как
// RU: main() увидит argv, поэтому имена вроде "Паша" на не-кириллической системе могут прийти как
// RU: "????". Поэтому argv заново собирается как UTF-8 из широкой командной строки. Другие
// RU: платформы передают свои байтовые аргументы без изменений.
#ifdef _WIN32
int main(int argc, char **argv) {
    SetConsoleOutputCP(CP_UTF8); // EN: labels and messages are UTF-8, and so is --help
                                 // RU: метки и сообщения в UTF-8, как и --help
    SetConsoleCP(CP_UTF8);
    int wargc = 0;
    wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (!wargv || wargc <= 0) return real_main(argc, argv);
    char **uargv = calloc((size_t)wargc + 1, sizeof *uargv);
    if (!uargv) { LocalFree(wargv); return real_main(argc, argv); }
    int ok = 1;
    for (int i = 0; i < wargc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, NULL, 0, NULL, NULL);
        if (n <= 0) { ok = 0; break; }
        uargv[i] = malloc((size_t)n);
        if (!uargv[i] || !WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, uargv[i], n, NULL, NULL)) {
            ok = 0;
            break;
        }
    }
    LocalFree(wargv);
    if (!ok) {
        for (int i = 0; i < wargc; i++) free(uargv[i]);
        free(uargv);
        return real_main(argc, argv);
    }
    uargv[wargc] = NULL;
    int rc = real_main(wargc, uargv);
    for (int i = 0; i < wargc; i++) free(uargv[i]);
    free(uargv);
    return rc;
}
#else
int main(int argc, char **argv) { return real_main(argc, argv); }
#endif
