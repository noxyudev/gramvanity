// EN: hits.c - hit handling and the end-of-session report (see hits.h). A hit is re-derived on the
// EN: CPU, checked for wallet ambiguity, optionally verified by the external tonutils-go verifier and
// EN: written into owner-only hit files; the stop report captures everything needed to resume.
// RU: hits.c - обработка хитов и отчёт конца сессии (см. hits.h). Хит заново выводится на CPU,
// RU: проверяется на неоднозначность для кошельков, необязательно подтверждается внешним
// RU: верификатором tonutils-go и пишется в hit-файлы, доступные только владельцу; stop-отчёт
// RU: сохраняет всё необходимое для продолжения.
//
// EN: Localization: labels, tags and the secret-bearing lines of hit and stop files stay English
// EN: (they are machine-readable: verify-go/w5addr --hit parses ^phrase (N words...): and the tests
// EN: grep the labels). Explanatory prose follows the run language.
// RU: Локализация: метки, теги и строки с секретами в hit- и stop-файлах остаются английскими
// RU: (они машиночитаемы: verify-go/w5addr --hit разбирает ^phrase (N words...):, а тесты ищут
// RU: метки через grep). Пояснительный текст пишется на языке запуска.
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "pattern.h"
#include "stats.h"
#include "detsearch.h"
#include "crypto.h"
#include "addresses.h"
#include "checkpoint.h"
#include "status.h" // EN: STATUS_HIT_FILES_MAX / STATUS_HIT_PATH_MAX of the hit summary
                    // RU: STATUS_HIT_FILES_MAX / STATUS_HIT_PATH_MAX сводки хита
#include "runlock.h"
#include "hits.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "third_party/monocypher/monocypher.h"

static char hits_dev_name[256];
static char hits_backend_name[32] = "opencl";
static char hits_dev_summary[16384];

void hits_set_device_name(const char *name) {
    snprintf(hits_dev_name, sizeof hits_dev_name, "%s", name ? name : "");
}

void hits_set_backend_name(const char *name) {
    snprintf(hits_backend_name, sizeof hits_backend_name, "%s", (name && name[0]) ? name : "opencl");
}

void hits_set_devices_summary(const char *summary) {
    snprintf(hits_dev_summary, sizeof hits_dev_summary, "%s", summary ? summary : "");
}

mutex_t finish_lock;
char g_stop_path[4096];

// EN: Append helper for the stop file: never lets the cursor leave the buffer.
// RU: Помощник добавления для stop-файла: курсор никогда не выходит за границы буфера.
static size_t sapp(char *buf, size_t cap, size_t o, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(buf + o, o < cap ? cap - o : 0, fmt, ap);
    va_end(ap);
    if (w < 0) return o;
    return o + (size_t)w >= cap ? cap - 1 : o + (size_t)w;
}

// EN: Runs one verifier directly via run_child_io() (no MSYS2 bash, no shell, no fork(), no
// EN: scratch file): sends {"words": phrase, [mode, net]} on stdin and reads its JSON answer
// EN: from stdout. Fills uq / pub / as and, in tg-wallet mode, signpub (non-NULL). Returns 0
// EN: if the verifier could not run or returned a non-zero exit / invalid answer.
// RU: Запускает верификатор напрямую через run_child_io() (без bash MSYS2, без shell, без fork()
// RU: и без временного файла): отправляет {"words": phrase, [mode, net]} в stdin и читает
// RU: JSON-ответ из stdout. Заполняет uq / pub / as и, в режиме tg-wallet, signpub (не NULL).
// RU: Возвращает 0, если верификатор не запустился или вернул ошибку / некорректный ответ.
static int run_verifier(const char *verifier_exe, const char *phrase, char *uq, char *pub, char *as, char *signpub) {
    char input[4400];
    int ilen = opt.mode == TG
                   ? snprintf(input, sizeof input, "{\"words\":\"%s\",\"mode\":\"tg\",\"net\":\"%s\"}\n", phrase,
                              opt.testnet ? "testnet" : "mainnet")
                   : snprintf(input, sizeof input, "{\"words\":\"%s\"}\n", phrase);
    if (ilen <= 0 || (size_t)ilen >= sizeof input) {
        crypto_wipe(input, sizeof input);
        return 0;
    }
    const char *argv[2] = {verifier_exe, NULL};
    char buf[4096] = {0};
    size_t n = 0;
    int rc = -1;
    // EN: Bounded 30 s timeout prevents a stalled verifier child from holding hit_lock forever.
    // RU: Ограничение 30 с не даёт зависшему верификатору навечно удерживать hit_lock.
    int sp = run_child_io(verifier_exe, argv, input, (size_t)ilen, buf, sizeof buf, &n, 30000, &rc);
    crypto_wipe(input, sizeof input);
    if (sp != 0 || rc != 0 || n == 0) return 0;
    const char *keys[4] = {"\"uq\":\"", "\"pub\":\"", "\"as\":\"", "\"signpub\":\""};
    char *outs[4] = {uq, pub, as, signpub};
    for (int k = 0; k < (signpub ? 4 : 3); k++) {
        char *s = strstr(buf, keys[k]);
        outs[k][0] = 0;
        if (!s) return 0;
        s += strlen(keys[k]);
        char *e = strchr(s, '"');
        if (!e || e - s > 100) return 0;
        memcpy(outs[k], s, (size_t)(e - s));
        outs[k][e - s] = 0;
    }
    return 1;
}

size_t target_desc(const Target *t, char *buf, size_t cap, size_t o) {
    const char *sep = "";
    if (t->n_pre) {
        o = sapp(buf, cap, o, "%s%s", sep, t->n_pre > 1 ? tr("prefixes", "префиксы") : tr("prefix", "префикс"));
        for (int k = 0; k < t->n_pre; k++) o = sapp(buf, cap, o, " \"%s\"", t->pre[k].str);
        sep = ", ";
    }
    if (t->n_suf) {
        o = sapp(buf, cap, o, "%s%s", sep, t->n_suf > 1 ? tr("endings", "окончания") : tr("ending", "окончание"));
        for (int k = 0; k < t->n_suf; k++) o = sapp(buf, cap, o, " \"%s\"", t->suf[k].str);
    }
    if (t->n_excl) {
        o = sapp(buf, cap, o, "%s", tr(", excluding", ", исключая"));
        for (int k = 0; k < t->n_excl; k++) o = sapp(buf, cap, o, " \"%s\"", t->excl[k].str);
    }
    o = sapp(buf, cap, o, "%s", t->match_or
             ? tr(" (one group suffices; OR)", " (достаточно одной группы; ИЛИ)")
             : tr(" (one from each group; AND)", " (по одному из каждой группы; И)"));
    return o;
}

// EN: File-local out-structure of write_hit_files for the Stage 4 status summary (hits.h is not
// EN: touched). n_written counts EVERY successfully written hit file, independent of the length of
// EN: its representation and of the capacity of paths[]; n_stored counts the represented paths kept
// EN: in paths[]; path_truncated is set when at least one written file has a representation (after
// EN: the basename rule) that does not fit STATUS_HIT_PATH_MAX together with its NUL - such a path
// EN: is skipped, never truncated. The caller zeroes the structure before the call.
// RU: Локальная для hits.c out-структура write_hit_files для сводки статуса Stage 4 (hits.h не
// RU: трогается). n_written считает КАЖДУЮ успешно записанную запись hit-файла, независимо от
// RU: длины её представления и от ёмкости paths[]; n_stored - число сохранённых представлений путей
// RU: в paths[]; path_truncated ставится, когда хотя бы один записанный файл имеет представление
// RU: (после basename-правила), не помещающееся в STATUS_HIT_PATH_MAX вместе с NUL, - такой путь
// RU: пропускается, а не обрезается. Вызывающий обнуляет структуру перед вызовом.
typedef struct {
    int n_written;
    int n_stored;
    int path_truncated;
    char paths[STATUS_HIT_FILES_MAX][STATUS_HIT_PATH_MAX];
} HitFilesOut;

// EN: Path separator test for the hit-summary path rule: '/' everywhere, '\' additionally on
// EN: Windows only (both are accepted in paths there, sv.h PATH_SEP is '/').
// RU: Проверка разделителя пути для правила путей сводки хита: '/' везде, '\' дополнительно
// RU: только на Windows (там в путях допустимы оба, PATH_SEP в sv.h - '/').
static int hit_path_is_sep(char c) {
    if (c == '/') return 1;
#ifdef _WIN32
    if (c == '\\') return 1;
#endif
    return 0;
}

// EN: Representation of a hit-file path for the status summary (docs/ui.md section 3): a path
// EN: inside job_dir collapses to the part after the separators that follow job_dir (a basename,
// EN: because file-safe target names contain no separators); a path outside job_dir stays whole.
// EN: Returns a pointer into path - no copy, no modification.
// RU: Представление пути hit-файла для сводки статуса (docs/ui.md раздел 3): путь внутри job_dir
// RU: схлопывается до части после разделителей, идущих за job_dir (базовое имя, потому что
// RU: file-safe имена целей не содержат разделителей); путь вне job_dir остаётся целиком.
// RU: Возвращает указатель внутрь path - без копии и без изменения.
static const char *shorten(const char *path) {
    size_t len = strlen(job_dir);
    while (len > 1 && hit_path_is_sep(job_dir[len - 1])) len--;
    size_t plen = strlen(path);
    if (plen > len && memcmp(path, job_dir, len) == 0 && hit_path_is_sep(path[len])) {
        size_t start = len;
        while (hit_path_is_sep(path[start])) start++; // EN: stops at the NUL | RU: останавливается на NUL
        return path[start] != '\0' ? path + start : path; // EN: fallback protects against a bare prefix
                                                          // RU: fallback защищает от голого префикса
    }
    return path;
}

// EN: Writes one hit file per distinct target hit directory (targets sharing an out share one file).
// EN: The file name lists every matched target: hit-A+B-<index>.txt (deterministic) or
// EN: hit-A+B-<timestamp>.txt (random). Registers the files for the stop report, fills the Stage 4
// EN: status summary out-structure (out, zeroed by the caller) and prints the console line.
// EN: Deterministic mode stores the search key + index instead of the phrase.
// RU: Пишет один hit-файл на каждую отдельную папку хитов (цели с общей папкой делят один файл).
// RU: Имя файла перечисляет все совпавшие цели: hit-A+B-<индекс>.txt (детерминированный режим) или
// RU: hit-A+B-<метка времени>.txt (случайный). Регистрирует файлы для stop-отчёта, заполняет
// RU: out-структуру сводки статуса Stage 4 (out, обнулена вызывающим) и печатает строку в консоль.
// RU: Детерминированный режим хранит ключ поиска и индекс вместо фразы.
static int write_hit_files(const Target *tlist, int nt, const uint8_t *matched, int ok,
                           uint64_t cand_index, int nw,
                           const char *phrase, const char *sign_phrase, const char *pubhex,
                           const char *signhex, const char *uq, const char *eq, const char *checks,
                           const char *shown, const char *matched_form, HitFilesOut *out) {
    char names[2048] = "";
    char display_names[4096] = "";
    char matched_text[16384] = "";
    size_t no = 0, dno = 0, mo = 0;
    const char **outs = malloc((size_t)(nt ? nt : 1) * sizeof *outs);
    if (!outs) die(tr("out of memory", "не хватает памяти"));
    int n_outs = 0;
    for (int i = 0; i < nt; i++) {
        if (!matched[i]) continue;
        char disp[MAX_TARGET_LABEL + MAX_TARGET_NAME + 4];
        target_display(&tlist[i], disp, sizeof disp);
        no = sapp(names, sizeof names, no, "%s%s", no ? "+" : "", tlist[i].name);
        dno = sapp(display_names, sizeof display_names, dno, "%s%s", dno ? "+" : "", disp);
        mo = sapp(matched_text, sizeof matched_text, mo, "matched target %s: ", disp);
        mo = target_desc(&tlist[i], matched_text, sizeof matched_text, mo);
        mo = sapp(matched_text, sizeof matched_text, mo, "\n");
        const char *dir = tlist[i].out_dir[0] ? tlist[i].out_dir : job_dir;
        int seen = 0;
        for (int k = 0; k < n_outs; k++) if (!strcmp(outs[k], dir)) { seen = 1; break; }
        if (!seen && n_outs < nt) outs[n_outs++] = dir;
    }
    char stamp[64], ts[32], fname[4096], text[32768];
    char keyhex[65] = "";
    ts_iso(stamp, sizeof stamp);
    if (det.enabled) hexs(det.key, 32, keyhex);
    if (det.enabled)
        snprintf(fname, sizeof fname, "hit-%s-%llu.txt", names, (unsigned long long)cand_index);
    else {
        ts_name(ts, sizeof ts);
        snprintf(fname, sizeof fname, "hit-%s-%s.txt", names, ts);
    }
    size_t o = 0;
    o = sapp(text, sizeof text, o, "=== %s %s\n", ok ? "HIT (verified)" : "UNVERIFIED HIT, DO NOT USE", stamp);
    o = sapp(text, sizeof text, o, "%s", matched_text);
    if (matched_form && matched_form[0])
        o = sapp(text, sizeof text, o, "matched form: %s\n", matched_form);
    if (det.enabled) {
        o = sapp(text, sizeof text, o, "candidate index: %llu\n", (unsigned long long)cand_index);
        o = sapp(text, sizeof text, o, "search key (SECRET, also opens every other candidate of this job): %s\n", keyhex);
        o = sapp(text, sizeof text, o, "checkpoint: %s\n", det.checkpoint_path);
        if (opt.mode == TG) {
            const char *netopt = opt.testnet ? " --net testnet" : "";
            o = sapp(text, sizeof text, o,
                     "mode: %s, 24 words = two BIP39-12 halves (anchor + signing)\n"
                     "wallet: WalletTg (Telegram Wallet), %s, workchain 0, subwallet 0x%08X\n"
                     "public key (anchor, words 1-12): %s\n"
                     "address %s (non-bounceable, shown by wallets): %s\n"
                     "address %s (bounceable): %s\n"
                     "independent checks: %s\n"
                     "replay the 24 words: ./gramvanity --mode tg-wallet%s --derive %s %llu\n"
                     "                or:  ./gramvanity%s --reveal \"%s\" %llu\n",
                     MODE_NAME[opt.mode], opt.testnet ? "testnet" : "mainnet", tg_subwallet(),
                     pubhex, opt.testnet ? "0Q" : "UQ", uq, opt.testnet ? "kQ" : "EQ", eq, checks,
                     netopt, keyhex, (unsigned long long)cand_index,
                     netopt, det.checkpoint_path, (unsigned long long)cand_index);
            o = sapp(text, sizeof text, o,
                     tr("the 24 words are two independent BIP39-12 phrases: words 1-12 (anchor) define the address,\n"
                        "words 13-24 (signing) are the key Telegram Wallet signs with\n"
                        "activate the wallet before importing into Telegram Wallet: fund the address, then run\n"
                        "  " W5ADDR_CLI " activate --phrase \"<24 words from --derive/--reveal>\"%s --send\n"
                        "the phrase is not stored here on purpose; keep this file and the checkpoint secret\n\n",
                        "24 слова — это две независимые фразы BIP39-12: слова 1-12 (якорь) задают адрес,\n"
                        "слова 13-24 (подпись) — ключ, которым подписывает Telegram Wallet\n"
                        "перед импортом в Telegram Wallet активируйте кошелёк: пополните адрес и выполните\n"
                        "  " W5ADDR_CLI " activate --phrase \"<24 слова из --derive/--reveal>\"%s --send\n"
                        "фраза намеренно не хранится здесь; держите этот файл и checkpoint в секрете\n\n"),
                     netopt);
        } else {
            o = sapp(text, sizeof text, o,
                     "mode: %s%s\n"
                     "wallet: W5 (v5r1), mainnet, workchain 0, subwallet 0\n"
                     "public key: %s\n"
                     "address UQ (non-bounceable, shown by wallets): %s\n"
                     "address EQ (bounceable): %s\n"
                     "independent checks: %s\n"
                     "replay the phrase: ./gramvanity --mode %s --derive %s %llu\n"
                     "             or: ./gramvanity --reveal \"%s\" %llu\n",
                     MODE_NAME[opt.mode], opt.mode == TON24 ? ", TON standard" : ", BIP39, path m/44'/607'/0'",
                     pubhex, uq, eq, checks, MODE_NAME[opt.mode], keyhex,
                     (unsigned long long)cand_index, det.checkpoint_path, (unsigned long long)cand_index);
            o = sapp(text, sizeof text, o,
                     tr("the phrase is not stored here on purpose; keep this file and the checkpoint secret\n\n",
                        "фраза намеренно не хранится здесь; держите этот файл и checkpoint в секрете\n\n"));
        }
    } else {
        o = sapp(text, sizeof text, o, "phrase (%d words, SECRET): %s\n", nw, phrase);
        if (opt.mode == TG) {
            const char *netopt = opt.testnet ? " --net testnet" : "";
            o = sapp(text, sizeof text, o,
                     "  words 1-12  (anchor, define the address): %s\n"
                     "  words 13-24 (signing, Telegram Wallet key): %s\n"
                     "mode: %s, 24 words = two BIP39-12 halves (anchor + signing)\n"
                     "wallet: WalletTg (Telegram Wallet), %s, workchain 0, subwallet 0x%08X\n"
                     "public key (anchor, words 1-12): %s\n"
                     "public key (signing, words 13-24): %s\n"
                     "address %s (non-bounceable, shown by wallets): %s\n"
                     "address %s (bounceable): %s\n"
                     "independent checks: %s\n",
                     phrase, sign_phrase, MODE_NAME[opt.mode], opt.testnet ? "testnet" : "mainnet",
                     tg_subwallet(), pubhex, signhex, opt.testnet ? "0Q" : "UQ", uq,
                     opt.testnet ? "kQ" : "EQ", eq, checks);
            o = sapp(text, sizeof text, o,
                     tr("activate the wallet before importing into Telegram Wallet: fund the address, then run\n"
                        "  " W5ADDR_CLI " activate --phrase \"<the 24 words above>\"%s --send\n"
                        "(random mode: this search cannot be resumed; run without --random for a resumable one)\n\n",
                        "перед импортом в Telegram Wallet активируйте кошелёк: пополните адрес и выполните\n"
                        "  " W5ADDR_CLI " activate --phrase \"<24 слова выше>\"%s --send\n"
                        "(случайный режим: этот поиск нельзя продолжить; запустите без --random, чтобы\n"
                        "поиск можно было продолжить)\n\n"),
                     netopt);
        } else {
            o = sapp(text, sizeof text, o,
                     "mode: %s%s\n"
                     "wallet: W5 (v5r1), mainnet, workchain 0, subwallet 0\n"
                     "public key: %s\n"
                     "address UQ (non-bounceable, shown by wallets): %s\n"
                     "address EQ (bounceable): %s\n"
                     "independent checks: %s\n",
                     MODE_NAME[opt.mode], opt.mode == TON24 ? ", TON standard" : ", BIP39, path m/44'/607'/0'",
                     pubhex, uq, eq, checks);
            o = sapp(text, sizeof text, o,
                     tr("(random mode: this search cannot be resumed; run without --random for a resumable one)\n\n",
                        "(случайный режим: этот поиск нельзя продолжить; запустите без --random, чтобы поиск\n"
                        "можно было продолжить)\n\n"));
        }
    }
    char saved[4096] = "";
    size_t so = 0;
    int wrote = 0;
    for (int k = 0; k < n_outs; k++) {
        mkdir_p(outs[k]);
        char path[8192];
        if (unique_path(path, sizeof path, outs[k], fname) == 0 &&
            write_new_secret(path, (const uint8_t *)text, o) == 0) {
            wrote = 1;
            // EN: Stage 4 status summary: count every successful write; keep the represented path
            // EN: (basename rule) only when it fits STATUS_HIT_PATH_MAX with its NUL - a longer
            // EN: representation sets path_truncated and is skipped, not truncated. The cumulative
            // EN: hit_files[] for the stop report is filled as before and is not used in the summary.
            // RU: Сводка статуса Stage 4: считаем каждую успешную запись; представление пути
            // RU: (basename-правило) сохраняем, только если оно помещается в STATUS_HIT_PATH_MAX
            // RU: вместе с NUL - более длинное представление ставит path_truncated и пропускается,
            // RU: а не обрезается. Накопительный hit_files[] для stop-отчёта заполняется как раньше
            // RU: и в сводке не используется.
            out->n_written++;
            const char *rep = shorten(path);
            if (strlen(rep) >= STATUS_HIT_PATH_MAX) {
                out->path_truncated = 1;
            } else if (out->n_stored < STATUS_HIT_FILES_MAX) {
                snprintf(out->paths[out->n_stored++], STATUS_HIT_PATH_MAX, "%s", rep);
            }
            if (n_hit_files < 64) snprintf(hit_files[n_hit_files++], sizeof hit_files[0], "%s", path);
            so = sapp(saved, sizeof saved, so, "%s%s", so ? ", " : "", path);
        }
    }
    crypto_wipe(text, sizeof text);
    crypto_wipe(keyhex, sizeof keyhex);
    free(outs);
    printf(tr("%s %s  [%s]  %s \"%s\" index %llu  %s %s\n",
              "%s %s  [%s]  %s \"%s\" индекс %llu  %s %s\n"),
           ok ? "HIT" : "UNVERIFIED HIT", shown, checks,
           strchr(display_names, '+') ? tr("targets", "цели") : tr("target", "цель"),
           display_names, (unsigned long long)cand_index,
           wrote ? tr("saved to", "сохранено в") : tr("NOT SAVED, cannot write", "НЕ СОХРАНЕНО, запись невозможна"),
           wrote ? saved : tr("(all hit directories failed)", "(все папки хитов недоступны)"));
    return wrote;
}

static void handle_hit(const int *idx, int nw, const uint8_t priv_gpu[32], const uint8_t pub_gpu[32],
                       uint64_t cand_index, const char *addr_uq, const char *addr_eq) {
    int both = (opt.form == FORM_BOTH);
    const char *addr_shown = (opt.form == FORM_EQ) ? addr_eq : addr_uq;
    mutex_lock(&hit_lock);
    mutex_lock(&stat_lock);
    TargetSnapshot *live_snap = target_snap_acquire_locked();
    Target *ts = live_snap ? live_snap->targets : targets;
    int nt = live_snap ? live_snap->n_targets : n_targets;
    mutex_unlock(&stat_lock);
    if (nt <= 0) {
        mutex_unlock(&hit_lock);
        target_snap_release(live_snap);
        return;
    }
    uint8_t *matched = calloc((size_t)nt, 1);
    uint8_t *active = calloc((size_t)nt, 1);
    if (!matched || !active) {
        free(matched);
        free(active);
        mutex_unlock(&hit_lock);
        target_snap_release(live_snap);
        die(tr("out of memory", "не хватает памяти"));
    }
    int any_matched = 0;
    if (both) {
        any_matched = targets_snap_match_all(live_snap, addr_uq, matched);
        if (addr_eq[0]) any_matched |= targets_snap_match_all(live_snap, addr_eq, matched);
    } else {
        any_matched = targets_snap_match_all(live_snap, addr_shown, matched);
    }
    if (!any_matched) {
        free(matched);
        free(active);
        mutex_unlock(&hit_lock);
        target_snap_release(live_snap);
        return;
    }
    int any_active = 0;
    char full_names[512] = ""; // targets dropped because every fitted pattern is full (--all-patterns)
    size_t fno = 0;
    mutex_lock(&stat_lock);
    for (int i = 0; i < nt; i++) {
        if (!matched[i]) continue;
        if (both) {
            int mu_need = target_matches(&ts[i], addr_uq) &&
                          target_fills_pattern_locked(&ts[i], addr_uq);
            int me_need = target_matches(&ts[i], addr_eq) &&
                          target_fills_pattern_locked(&ts[i], addr_eq);
            active[i] = target_done_locked(&ts[i]) ? 0
                      : (uint8_t)((mu_need ? 1 : 0) | (me_need ? 2 : 0));
        } else {
            active[i] = (uint8_t)(!target_done_locked(&ts[i]) &&
                                  target_fills_pattern_locked(&ts[i], addr_shown));
        }
        if (active[i]) {
            any_active = 1;
        } else if (ts[i].all_patterns) {
            char disp[MAX_TARGET_LABEL + MAX_TARGET_NAME + 4];
            target_display(&ts[i], disp, sizeof disp);
            fno = sapp(full_names, sizeof full_names, fno, "%s%s", fno ? ", " : "", disp);
        }
    }
    mutex_unlock(&stat_lock);
    if (!any_active) {
        if (both) {
            int dm_u = 0, dm_e = 0;
            for (int i = 0; i < nt; i++) {
                if (!matched[i]) continue;
                if (target_matches(&ts[i], addr_uq)) dm_u = 1;
                if (target_matches(&ts[i], addr_eq)) dm_e = 1;
            }
            if (dm_e && !dm_u) addr_shown = addr_eq;
        }
        mutex_unlock(&hit_lock);
        target_snap_release(live_snap);
        if (full_names[0])
            printf(tr("hit %s matches %s %s but every pattern it fits already has its --count (--all-patterns); not saved\n",
                      "хит %s совпадает с %s %s, но у каждого подходящего шаблона уже есть свой --count (--all-patterns); не сохранён\n"),
                   addr_shown, strchr(full_names, ',') ? tr("targets", "целями") : tr("target", "целью"), full_names);
        free(matched);
        free(active);
        return;
    }
    free(matched);
    char phrase[256]; // the searched words: 12 (tg anchor) or 24/12 depending on the mode
    size_t plen = phrase_bytes(idx, nw, phrase);
    char sign_phrase[128] = "";
    size_t sign_len = 0;
    uint8_t sign_pub[32];
    if (opt.mode == TG) {
        int sidx[12];
        tg_signing_indices(cand_index, sidx);
        sign_len = phrase_bytes(sidx, 12, sign_phrase);
        uint8_t spriv[32];
        bip39_key(sign_phrase, sign_len, spriv);
        ed25519_public(spriv, sign_pub);
        crypto_wipe(spriv, sizeof spriv);
        crypto_wipe(sidx, sizeof sidx);
    }
    char vphrase[400]; // what the verifiers get: the complete phrase
    if (opt.mode == TG) snprintf(vphrase, sizeof vphrase, "%s %s", phrase, sign_phrase);
    else snprintf(vphrase, sizeof vphrase, "%s", phrase);
    // EN: 1. independent CPU re-derivation of the key from the phrase (tg: the anchor half)
    // RU: 1. независимый повторный вывод ключа из фразы на CPU (tg: половина-якорь)
    uint8_t priv[32], pub[32], id[32];
    if (opt.mode == TON24) {
        uint8_t e[64], s[64];
        ton_entropy(phrase, plen, e);
        cpu_pbkdf2(e, 64, SALT_TON_DEFAULT, 16, TON_ITERS, s);
        memcpy(priv, s, 32);
        crypto_wipe(e, sizeof e); crypto_wipe(s, sizeof s);
    } else {
        bip39_key(phrase, plen, priv);
    }
    ed25519_public(priv, pub);
    account_id_for_mode(pub, id);
    char uq[49], eq[49], pubhex[65], signhex[65] = "";
    friendly(id, 0, uq);
    friendly(id, 1, eq);
    hexs(pub, 32, pubhex);
    if (opt.mode == TG) hexs(sign_pub, 32, signhex);
    int ok = memcmp(priv, priv_gpu, 32) == 0 && memcmp(pub, pub_gpu, 32) == 0;
    int match_uq = 0, match_eq = 0;
    for (int i = 0; i < nt; i++) {
        if (!active[i]) continue;
        int mu = both ? ((active[i] & 1) && target_matches(&ts[i], uq))
                      : (opt.form == FORM_UQ && target_matches(&ts[i], uq));
        int me = both ? ((active[i] & 2) && target_matches(&ts[i], eq))
                      : (opt.form == FORM_EQ && target_matches(&ts[i], eq));
        if (mu) match_uq = 1;
        if (me) match_eq = 1;
        if (!(mu || me)) ok = 0;
    }
    const char *shown = (both ? (match_eq && !match_uq) : (opt.form == FORM_EQ)) ? eq : uq;
    const char *matched_form = NULL;
    if (both) {
        if (match_uq && match_eq) matched_form = opt.testnet ? "0Q+kQ" : "UQ+EQ";
        else if (match_eq) matched_form = opt.testnet ? "kQ" : "EQ";
        else if (match_uq) matched_form = opt.testnet ? "0Q" : "UQ";
        else matched_form = "none";
    }
    char checks[512];
    snprintf(checks, sizeof checks, "%s", ok ? "CPU re-derivation OK" : "CPU re-derivation MISMATCH");
    // EN: 2. a phrase that is valid in both formats would be read differently by wallets: skip it.
    // EN:    tg-wallet: each half is imported as BIP39, so neither half may be TON-standard-valid.
    // RU: 2. фразу, допустимую в обоих форматах, кошельки прочитают по-разному: пропускаем её.
    // RU:    tg-wallet: каждая половина импортируется как BIP39, поэтому ни одна не должна быть
    // RU:    допустимой по стандарту TON.
    int ambiguous = opt.mode == TON24 ? bip39_valid(idx, nw)
                  : opt.mode == TG ? (ton_valid(phrase, plen) || ton_valid(sign_phrase, sign_len))
                  : ton_valid(phrase, plen);
    if (ambiguous) {
        mutex_lock(&stat_lock);
        skipped++;
        mutex_unlock(&stat_lock);
        printf(tr("hit %s skipped: %s (ambiguous in wallets)\n",
                  "хит %s пропущен: %s (неоднозначно в кошельках)\n"), shown,
               opt.mode == TG ? tr("a BIP39-12 half is also valid as a TON standard phrase",
                                   "половина BIP39-12 допустима и как стандартная фраза TON")
                              : tr("phrase is valid both as TON standard and as BIP39",
                                   "фраза допустима и как стандартная TON, и как BIP39"));
        fflush(stdout);
        crypto_wipe(phrase, sizeof phrase);
        crypto_wipe(sign_phrase, sizeof sign_phrase);
        crypto_wipe(vphrase, sizeof vphrase);
        crypto_wipe(priv, sizeof priv);
        free(active);
        mutex_unlock(&hit_lock);
        target_snap_release(live_snap);
        return;
    }
    // EN: 3. independent verifier (tonutils-go)
    // RU: 3. независимый верификатор (tonutils-go)
    const char *want = opt.mode == TON24 ? "ton" : opt.mode == TG ? "tg" : "bip39";
    if (opt.verify) {
        char exe[4400];
#ifdef _WIN32
        snprintf(exe, sizeof exe, "%s%cverify-go%cw5addr.exe", root_dir, PATH_SEP, PATH_SEP);
#else
        snprintf(exe, sizeof exe, "%s%cverify-go%cw5addr", root_dir, PATH_SEP, PATH_SEP);
#endif
        char vuq[128], vpub[128], vas[128], vsign[128] = "";
        int ran = run_verifier(exe, vphrase, vuq, vpub, vas, opt.mode == TG ? vsign : NULL);
        size_t l = strlen(checks);
        if (ran && !strcmp(vuq, uq) && !strcmp(vpub, pubhex) && !strcmp(vas, want) &&
            (opt.mode != TG || !strcmp(vsign, signhex))) {
            snprintf(checks + l, sizeof checks - l, ", tonutils-go OK");
        } else {
            ok = 0;
            snprintf(checks + l, sizeof checks - l, ", tonutils-go %s", ran ? "MISMATCH" : "not runnable");
        }
    } else {
        size_t l = strlen(checks);
        snprintf(checks + l, sizeof checks - l, ", verifier not run (--no-verify)");
    }
    HitFilesOut out = {0};
    int wrote = write_hit_files(ts, nt, active, ok, cand_index, nw, phrase, sign_phrase, pubhex, signhex,
                                uq, eq, checks, shown, matched_form, &out);
    StatusHit hit = {0};
    if (det.enabled) {
        hit.index = cand_index;
        snprintf(hit.uq, sizeof hit.uq, "%s", uq);
        snprintf(hit.eq, sizeof hit.eq, "%s", eq);
        size_t lpos = 0;
        for (int i = 0; i < nt && hit.n_targets < STATUS_HIT_TARGETS_MAX; i++) {
            if (!active[i]) continue;
            hit.targets[hit.n_targets++] = (uint16_t)i;
            size_t ll = strlen(ts[i].label);
            if (lpos + ll + 1 <= sizeof hit.target_labels) {
                memcpy(hit.target_labels + lpos, ts[i].label, ll + 1);
                lpos += ll + 1;
                hit.n_target_labels++;
            }
        }
        hit.target_labels_len = (int)lpos;
        hit.verified = ok;
        hit.saved = wrote;
        for (int k = 0; k < out.n_stored; k++)
            snprintf(hit.files[k], sizeof hit.files[0], "%s", out.paths[k]);
        hit.n_files = out.n_stored;
        hit.files_truncated = out.n_written > STATUS_HIT_FILES_MAX;
        hit.files_path_truncated = out.path_truncated;
        ts_iso(hit.ts, sizeof hit.ts);
    }
    if (wrote) {
        mutex_lock(&stat_lock);
        int swapped = (live_snap != NULL && target_snap_peek_locked() != live_snap);
        for (int i = 0; i < nt; i++)
            if (active[i]) {
                ts[i].hits++;
                if (both) {
                    if ((active[i] & 3) == 3) target_count_pattern_hits_locked_both(&ts[i], uq, eq);
                    else if (active[i] & 1) target_count_pattern_hits_locked(&ts[i], uq);
                    else if (active[i] & 2) target_count_pattern_hits_locked(&ts[i], eq);
                } else {
                    target_count_pattern_hits_locked(&ts[i], shown);
                }
                if (!swapped && live_snap && targets != ts && live_snap->gen == 0 && i < n_targets) {
                    targets[i].hits = ts[i].hits;
                    for (int k = 0; k < ts[i].n_pre && k < targets[i].n_pre; k++)
                        targets[i].pre_hits[k] = ts[i].pre_hits[k];
                    for (int k = 0; k < ts[i].n_suf && k < targets[i].n_suf; k++)
                        targets[i].suf_hits[k] = ts[i].suf_hits[k];
                }
                if (swapped)
                    targets_propagate_hit_locked(live_snap, i, both, active[i], uq, eq, shown);
            }
        hits_found++;
        if (ok) verified++;
        if (det.enabled) status_hit_publish(&hit);
        mutex_unlock(&stat_lock);
    } else if (ok) {
        mutex_lock(&stat_lock);
        if (det.enabled) status_hit_publish(&hit);
        mutex_unlock(&stat_lock);
    }
    crypto_wipe(phrase, sizeof phrase);
    crypto_wipe(sign_phrase, sizeof sign_phrase);
    crypto_wipe(vphrase, sizeof vphrase);
    crypto_wipe(priv, sizeof priv);
    if (!ok && wrote && !unverified_hint_printed) {
        printf(tr("note: this hit is saved and counts toward the target counts, but the external verifier did not confirm it.\n"
                  "      run \"go build -o verify-go/w5addr ./verify-go\" (or use the prebuilt binary), or pass --no-verify.\n",
                  "примечание: хит сохранён и идёт в счётчики целей, но внешний верификатор его не подтвердил.\n"
                  "      выполните \"go build -o verify-go/w5addr ./verify-go\" (или возьмите готовый бинарник) либо передайте --no-verify.\n"));
        unverified_hint_printed = 1;
    }
    fflush(stdout);
    free(active);
    mutex_unlock(&hit_lock);
    target_snap_release(live_snap);
}

int candidate_matches_pub_snap(const uint8_t pub_gpu[32], const TargetSnapshot *snap) {
    int nt = snap ? snap->n_targets : n_targets;
    if (nt <= 0) return 0;
    uint8_t id[32];
    char addr_uq[49] = "", addr_eq[49] = "";
    account_id_for_mode(pub_gpu, id);
    if (opt.form == FORM_BOTH) {
        friendly(id, 0, addr_uq);
        if (targets_snap_have_suffix(snap)) friendly(id, 1, addr_eq);
    } else if (opt.form == FORM_EQ) {
        friendly(id, 1, addr_eq);
    } else {
        friendly(id, 0, addr_uq);
    }
    uint8_t stack_matched[1024];
    uint8_t *matched = nt <= (int)sizeof stack_matched
                           ? stack_matched
                           : malloc((size_t)nt);
    if (!matched) die(tr("out of memory", "не хватает памяти"));
    memset(matched, 0, (size_t)nt);
    int any;
    if (opt.form == FORM_BOTH) {
        any = targets_snap_match_all(snap, addr_uq, matched);
        if (!any && addr_eq[0]) any = targets_snap_match_all(snap, addr_eq, matched);
    } else {
        any = targets_snap_match_all(snap, opt.form == FORM_EQ ? addr_eq : addr_uq, matched);
    }
    if (matched != stack_matched) free(matched);
    return any;
}

int candidate_matches_pub(const uint8_t pub_gpu[32]) {
    TargetSnapshot *snap = target_snap_acquire();
    int any = candidate_matches_pub_snap(pub_gpu, snap);
    target_snap_release(snap);
    return any;
}

void finish(const int *idx, int nw, const uint8_t priv[32], const uint8_t pub_gpu[32], uint64_t cand_index) {
    const uint8_t *pub = pub_gpu;
    uint8_t id[32];
    char addr_uq[49] = "", addr_eq[49] = "";
    account_id_for_mode(pub, id);
    TargetSnapshot *snap = opt.dump ? NULL : target_snap_acquire();
    if (opt.form == FORM_BOTH) {
        friendly(id, 0, addr_uq);
        if (targets_snap_have_suffix(snap)) friendly(id, 1, addr_eq);
    } else if (opt.form == FORM_EQ) {
        friendly(id, 1, addr_eq);
    } else {
        friendly(id, 0, addr_uq);
    }
    if (opt.dump) {
        // EN: Serialize dump_fp writes under hit_lock (stat_lock holds only the scalar counter).
        // RU: Сериализуем запись в dump_fp под hit_lock (под stat_lock только скалярный счётчик).
        mutex_lock(&hit_lock);
        mutex_lock(&stat_lock);
        int do_dump = (dumped < opt.dump);
        if (do_dump) dumped++;
        mutex_unlock(&stat_lock);
        if (do_dump && dump_fp) {
            char phrase[256], uq[49], ph[65];
            size_t pl = phrase_bytes(idx, nw, phrase);
            if (addr_uq[0]) memcpy(uq, addr_uq, sizeof uq);
            else friendly(id, 0, uq);
            hexs(pub, 32, ph);
            const char *src_name = hits_backend_name[0] ? hits_backend_name : "opencl";
            if (opt.mode == TG) {
                int sidx[12]; // the dump holds the full 24 words: anchor + signing half
                tg_signing_indices(cand_index, sidx);
                phrase[pl] = ' ';
                phrase_bytes(sidx, 12, phrase + pl + 1);
                fprintf(dump_fp, "{\"words\":\"%s\",\"uq\":\"%s\",\"pub\":\"%s\",\"mode\":\"tg\",\"net\":\"%s\",\"src\":\"%s\"}\n",
                        phrase, uq, ph, opt.testnet ? "testnet" : "mainnet", src_name);
            } else {
                fprintf(dump_fp, "{\"words\":\"%s\",\"uq\":\"%s\",\"pub\":\"%s\",\"src\":\"%s\"}\n", phrase, uq, ph, src_name);
            }
            crypto_wipe(phrase, sizeof phrase);
        }
        mutex_unlock(&hit_lock);
        return;
    }
    int nt = snap ? snap->n_targets : n_targets;
    if (nt > 0) {
        int any;
        if (opt.form == FORM_BOTH) {
            any = targets_snap_match_all(snap, addr_uq, NULL);
            if (!any && addr_eq[0]) any = targets_snap_match_all(snap, addr_eq, NULL);
        } else {
            any = targets_snap_match_all(snap, opt.form == FORM_EQ ? addr_eq : addr_uq, NULL);
        }
        target_snap_release(snap);
        if (any) handle_hit(idx, nw, priv, pub, cand_index, addr_uq,
                            addr_eq[0] ? addr_eq : addr_uq);
    } else {
        target_snap_release(snap);
    }
}

// ---------------------------------------------------------------- end-of-session report

// EN: The stop report lists every target and pattern, so its size grows with the target table. The
// EN: buffer is allocated once per process (a session writes at most one report).
// RU: Stop-отчёт перечисляет все цели и шаблоны, поэтому его размер растёт вместе с таблицей целей.
// RU: Буфер выделяется один раз на процесс (за сессию пишется не больше одного отчёта).
static char *stop_text;
static size_t stop_text_cap;
// EN: Guarded by finish_lock; prevents hits_preallocate_stop_buffer() from reallocating
// EN: stop_text while win_ctrl_handler or another thread is writing the stop report.
// RU: Под finish_lock; не даёт hits_preallocate_stop_buffer() перевыделить stop_text,
// RU: пока win_ctrl_handler или другой поток пишет stop-отчёт.
static int save_started = 0;

static char *stop_text_reserve_snap(const TargetSnapshot *snap, int in_handler) {
    if (in_handler) return stop_text;
    TargetSnapshot *held = NULL;
    if (!snap) {
        held = target_snap_acquire();
        snap = held;
    }
    const Target *ts = snap ? snap->targets : targets;
    int nt = snap ? snap->n_targets : n_targets;
    size_t need = 32768;
    for (int i = 0; i < nt; i++) {
        const Target *t = &ts[i];
        need += 512 + strlen(t->name) + strlen(t->label) + strlen(t->out_dir);
        for (int k = 0; k < t->n_pre; k++) need += 2 * strlen(t->pre[k].str) + 96;
        for (int k = 0; k < t->n_suf; k++) need += 2 * strlen(t->suf[k].str) + 96;
        need += (size_t)t->n_excl * 280;
    }
    if (held) target_snap_release(held);
    // EN: Fixed cap matching hit_files[64] avoids racing write_hit_files() on n_hit_files.
    // RU: Фиксированный предел hit_files[64] исключает гонку с write_hit_files() на n_hit_files.
    need += 64u * 512u + strlen(hits_dev_summary);
    if (need > stop_text_cap) {
        char *p = realloc(stop_text, need);
        if (!p) return NULL;
        stop_text = p;
        stop_text_cap = need;
    }
    return stop_text;
}

static char *stop_text_reserve(int in_handler) {
    return stop_text_reserve_snap(NULL, in_handler);
}

void hits_preallocate_stop_buffer(void) {
    mutex_lock(&finish_lock);
    if (!save_started) (void)stop_text_reserve_snap(NULL, 0);
    mutex_unlock(&finish_lock);
}

void hits_preallocate_stop_buffer_for_snapshot(const TargetSnapshot *snap) {
    mutex_lock(&finish_lock);
    if (!save_started) (void)stop_text_reserve_snap(snap, 0);
    mutex_unlock(&finish_lock);
}

static void write_stop_file(const char *reason, int in_handler) {
    char ts[32], stamp[64], name[512];
    char *text = stop_text_reserve(in_handler);
    if (!text) {
        if (in_handler) return;
        die(tr("out of memory", "не хватает памяти"));
    }
    size_t cap = stop_text_cap;
    ts_name(ts, sizeof ts);
    ts_iso(stamp, sizeof stamp);
    TargetSnapshot *snap = target_snap_acquire();
    const Target *tlist = snap ? snap->targets : targets;
    int nt = snap ? snap->n_targets : n_targets;
    mutex_lock(&stat_lock);
    double done = total_done;
    int hits = verified;
    int found = hits_found;
    int skipped_now = skipped;
    uint64_t det_next_now = det.enabled ? det.next : 0;
    uint64_t det_s1_now = det.enabled ? det.s1_next : 0;
    mutex_unlock(&stat_lock);
    double elapsed = now_sec() - session_start_time;
    double rate = elapsed > 0.001 ? (done - session_start_done) / elapsed : 0;
    uint64_t resume_at = det_next_now;
    if (det.enabled)
        snprintf(name, sizeof name, "stop-%s-idx%llu-%s.txt", MODE_NAME[opt.mode], (unsigned long long)resume_at, ts);
    else
        snprintf(name, sizeof name, "stop-%s-n%llu-%s.txt", MODE_NAME[opt.mode], (unsigned long long)done, ts);
    char path[8192];
    int have_path = (unique_path(path, sizeof path, job_dir, name) == 0);
    size_t o = 0;
    o = sapp(text, cap, o, tr("=== gramvanity session ended: %s ===\n",
                              "=== сессия gramvanity завершена: %s ===\n"), reason);
    o = sapp(text, cap, o, tr("job folder: %s\n", "папка задания: %s\n"), job_dir);
    o = sapp(text, cap, o,
             tr("ended: %s, ran %.0f s, %.0f phrases checked this session, %.0f/s average\n",
                "окончено: %s, прошло %.0f с, за сессию проверено фраз: %.0f, в среднем %.0f/с\n"),
             stamp, elapsed, done - session_start_done, rate);
    o = sapp(text, cap, o,
             tr("mode: %s, form: %s, GPU: %s, CPU threads: %d\n",
                "режим: %s, форма: %s, GPU: %s, потоков CPU: %d\n"),
             MODE_NAME[opt.mode], form_name(), hits_dev_name[0] ? hits_dev_name : "?", opt.threads);
    if (!in_handler && hits_dev_summary[0])
        o = sapp(text, cap, o, "%s", hits_dev_summary);
    o = sapp(text, cap, o, tr("wallet: %s\n", "кошелёк: %s\n"), wallet_desc());
    o = sapp(text, cap, o, tr("targets (%d):\n", "цели (%d):\n"), nt);
    for (int i = 0; i < nt; i++) {
        const Target *t = &tlist[i];
        char disp[MAX_TARGET_LABEL + MAX_TARGET_NAME + 4];
        target_display(t, disp, sizeof disp);
        mutex_lock(&stat_lock);
        int th = t->hits;
        int done_t = target_done_locked(t);
        o = sapp(text, cap, o,
                 tr("  %s: %d hit(s), %s, out %s\n", "  %s: %d хит(ов), %s, папка %s\n"), disp, th,
                 done_t ? tr("count reached", "счётчик достигнут")
                        : (t->count_given ? tr("count not reached", "счётчик не достигнут")
                                          : tr("no count limit", "без счётчика")),
                 t->out_dir[0] ? t->out_dir : job_dir);
        if (t->all_patterns && t->count_given) { // EN: per-pattern progress toward --all-patterns
                                                 // RU: прогресс по шаблонам для --all-patterns
            o = sapp(text, cap, o, tr("    per-pattern hits: ",
                                      "    хитов по шаблонам: "));
            const char *psep = "";
            for (int k = 0; k < t->n_pre; k++) {
                o = sapp(text, cap, o, tr("%sprefix \"%s\" %llu/%llu", "%sпрефикс \"%s\" %llu/%llu"), psep,
                         t->pre[k].str, (unsigned long long)t->pre_hits[k], (unsigned long long)t->count);
                psep = ", ";
            }
            for (int k = 0; k < t->n_suf; k++) {
                o = sapp(text, cap, o, tr("%sending \"%s\" %llu/%llu", "%sокончание \"%s\" %llu/%llu"), psep,
                         t->suf[k].str, (unsigned long long)t->suf_hits[k], (unsigned long long)t->count);
                psep = ", ";
            }
            o = sapp(text, cap, o, "\n");
        }
        mutex_unlock(&stat_lock);
        o = sapp(text, cap, o, "    ");
        o = target_desc(t, text, cap, o);
        o = sapp(text, cap, o, "\n");
    }
    o = sapp(text, cap, o,
             tr("hits: %d unique address(es) saved (%d passed all enabled checks, %d did not), %d skipped (ambiguous)\n",
                "хиты: сохранено уникальных адресов: %d (прошли все включённые проверки: %d, не прошли: %d), "
                "пропущено (неоднозначных): %d\n"),
             found, hits, found > hits ? found - hits : 0, skipped_now);
    // EN: In the Windows console-close handler (in_handler != 0) workers may still be inside
    // EN: handle_hit(); skip hit_files[] to stay data-race-free without taking hit_lock inside finish_lock.
    // RU: В обработчике закрытия консоли Windows (in_handler != 0) воркеры могут быть внутри
    // RU: handle_hit(); пропускаем hit_files[], чтобы не брать hit_lock под finish_lock и избежать гонки.
    if (!in_handler) {
        for (int k = 0; k < n_hit_files; k++)
            o = sapp(text, cap, o, tr("hit file: %s\n", "hit-файл: %s\n"), hit_files[k]);
    }
    if (det.enabled) {
        o = sapp(text, cap, o,
                 tr("deterministic search: indices [%llu, %s), confirmed resume index %llu, stage-1 frontier %llu (%.0f candidates derived in total)\n",
                    "детерминированный поиск: индексы [%llu, %s), подтверждённый индекс продолжения %llu, "
                    "граница стадии 1 %llu (всего выведено кандидатов: %.0f)\n"),
                 (unsigned long long)det.start, det.has_end ? tr("bounded", "ограничен") : tr("unbounded", "без границы"),
                 (unsigned long long)det_next_now, (unsigned long long)det_s1_now, done);
        if (det.has_end)
            o = sapp(text, cap, o,
                     tr("range end (exclusive): %llu, %.4f%% complete\n",
                        "конец диапазона (не включая): %llu, завершено %.4f%%\n"),
                     (unsigned long long)det.end,
                     100.0 * (double)(det_s1_now - det.start) / (double)(det.end - det.start));
        else
            o = sapp(text, cap, o, tr("range end: unlimited\n", "конец диапазона: без ограничения\n"));
        o = sapp(text, cap, o, tr("checkpoint (SECRET, keep private): %s\n",
                                  "checkpoint (СЕКРЕТ, храните приватно): %s\n"), det.checkpoint_path);
        o = sapp(text, cap, o, tr("resume with: ./gramvanity --resume \"%s\"\n",
                                  "продолжить: ./gramvanity --resume \"%s\"\n"), det.checkpoint_path);
        char keyhex[65];
        hexs(det.key, 32, keyhex);
        o = sapp(text, cap, o, tr("search key (SECRET): %s\n", "ключ поиска (СЕКРЕТ): %s\n"), keyhex);
        crypto_wipe(keyhex, sizeof keyhex);
    } else {
        o = sapp(text, cap, o,
                 tr("random mode: progress cannot be resumed; run without --random for a resumable deterministic search\n",
                    "случайный режим: прогресс нельзя продолжить; запустите без --random для "
                    "возобновляемого детерминированного поиска\n"));
    }
    if (have_path && write_new_secret(path, (const uint8_t *)text, o) == 0)
        snprintf(g_stop_path, sizeof g_stop_path, "%s", path);
    crypto_wipe(text, o);
    target_snap_release(snap);
}

// EN: Saves the checkpoint, writes the stop report and prints the closing summary. Called from the
// EN: search loop and from signal handlers; finish_lock plus g_finished make it run once. A signal
// EN: handler must not print, so in_handler returns before the console summary.
// RU: Сохраняет checkpoint, пишет stop-отчёт и печатает итоговую сводку. Вызывается из цикла поиска
// RU: и из обработчиков сигналов; finish_lock вместе с g_finished гарантируют один запуск.
// RU: Обработчик сигнала не должен печатать, поэтому при in_handler сводка в консоль не выводится.
void save_all_and_report_status(const char *reason, StatusState final_state,
                                const char *status_reason, int in_handler) {
    int save_failed = 0;
    int did_work = 0;
    mutex_lock(&finish_lock);
    if (!save_started) {
        save_started = 1;
        did_work = 1;
        if (det.enabled && !opt.dump) save_failed = checkpoint_save() != 0;
        if (!opt.dump && !opt.bench) write_stop_file(reason, in_handler);
        // EN: clean exits (completed or stopped) remove the diagnostic run.lock snapshot
        // EN: (docs/ui.md section 3.1) inside finish_lock before g_finished = 1, so the removal
        // EN: runs at most once, finishes before win_ctrl_handler observes g_finished == 1, and
        // EN: avoids stdio when called from the Windows console-close handler (in_handler != 0).
        // EN: die() never reaches save_all_and_report, so failed exits and hard kills keep the
        // EN: file as a trace; bench/dump never wrote a snapshot (written == 0 no-op).
        // RU: чистые выходы (completed или stopped) удаляют диагностический snapshot run.lock
        // RU: (docs/ui.md раздел 3.1) под finish_lock до g_finished = 1, поэтому удаление
        // RU: выполняется максимум один раз, завершается до того как win_ctrl_handler увидит
        // RU: g_finished == 1, и не использует stdio при вызове из обработчика закрытия консоли
        // RU: Windows (in_handler != 0). die() не доходит до save_all_and_report, поэтому
        // RU: аварийные выходы и жёсткое убийство оставляют файл как след; bench/dump snapshot
        // RU: не писали (written == 0 no-op).
        runlock_remove(in_handler);
    }
    mutex_unlock(&finish_lock);
    // EN: finalize status.json AFTER releasing finish_lock (status_lock never overlaps another
    // EN: lock, docs/architecture.md rule 4), and publish g_finished = 1 only afterwards so
    // EN: win_ctrl_handler waits for the terminal status write before returning FALSE.
    // EN: In the console-close handler (in_handler != 0), never touch live cursors (F2 rule 10):
    // EN: status_finalize() uses the retained snapshot only.
    // RU: финализируем status.json ПОСЛЕ освобождения finish_lock (status_lock не пересекается
    // RU: с другими блокировками, правило 4 docs/architecture.md), и ставим g_finished = 1 только
    // RU: после этого, чтобы win_ctrl_handler дождался терминальной записи статуса до возврата FALSE.
    // RU: В обработчике консоли (in_handler != 0) живые курсоры не читаем (правило 10 F2):
    // RU: status_finalize() использует только retained-снимок.
    if (did_work) {
        if (!in_handler) status_refresh_snapshot();
        status_finalize(final_state, status_reason, reason);
        g_finished = 1;
    } else {
        // EN: whichever thread lost the save_started race waits for the winning thread to
        // EN: finish status_finalize() before returning or calling exit(0).
        // RU: проигравший гонку за save_started поток ждёт завершения status_finalize()
        // RU: победившим потоком до возврата или вызова exit(0).
        for (int i = 0; i < 40 && !g_finished; i++) sleep_ms(20);
    }
    if (in_handler) return;
    if (!opt.dump && !opt.bench) {
        printf(tr("stopped: %s\n", "остановлено: %s\n"), reason);
        if (det.enabled && det.checkpoint_path[0]) {
            // EN: the final save is the last chance to persist the state: a failure must be
            // EN: visible, not only the success.
            // RU: финальная запись — последний шанс сохранить состояние: неудача должна быть
            // RU: видна, а не только успех.
            if (save_failed)
                printf(tr("checkpoint save FAILED: %s (this session may not be resumable)\n",
                          "запись checkpoint НЕ УДАЛАСЬ: %s (сессия может не возобновиться)\n"),
                       det.checkpoint_path);
            else
                printf(tr("checkpoint saved: %s\nresume with: ./gramvanity --resume \"%s\"\n",
                          "checkpoint сохранён: %s\nпродолжить: ./gramvanity --resume \"%s\"\n"),
                       det.checkpoint_path, det.checkpoint_path);
        }
        if (g_stop_path[0])
            printf(tr("session report: %s\n", "отчёт сессии: %s\n"), g_stop_path);
    }
    exit(0);
}

void save_all_and_report(const char *reason, int in_handler) {
    save_all_and_report_status(reason, ST_STOPPED, "signal", in_handler);
}
