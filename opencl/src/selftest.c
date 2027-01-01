// EN: selftest.c - startup self-test and deterministic-search unit tests (see selftest.h). The unit
// EN: tests exercise determinism, checkpoints (text roundtrips, checksums, hand edits), target
// EN: matching and the --all-patterns bookkeeping; they run without a GPU.
// RU: selftest.c - стартовый self-test и unit-тесты детерминированного поиска (см. selftest.h).
// RU: Тесты проверяют детерминизм, checkpoint (текстовые roundtrip'ы, контрольные суммы, ручные
// RU: правки), совпадение целей и учёт --all-patterns; GPU для них не нужен.
// EN: The assertion labels and the "SELF-TEST FAILED" tag stay English: they are stable identifiers
// EN: that scripts and the AGENTS.md safety rule refer to, not prose for the end user.
// RU: Метки проверок и тег "SELF-TEST FAILED" остаются английскими: это стабильные идентификаторы,
// RU: на которые ссылаются скрипты и правило безопасности из AGENTS.md, а не текст для пользователя.
#include "sv.h"
#include "platform.h"
#include "options.h"
#include "pattern.h"
#include "stats.h"
#include "detsearch.h"
#include "crypto.h"
#include "addresses.h"
#include "backend.h"
#include "device.h"
#include "hwprobe.h"
#include "sha512_simd.h"

// EN: Forward-declared to avoid pulling <CL/cl.h> into selftest.c via ocl_loader.h.
// RU: Предварительное объявление, чтобы не тянуть <CL/cl.h> в selftest.c через ocl_loader.h.
int ocl_probe_library(const char *lib_name, char *err, size_t err_cap);
int cuda_probe_library(const char *lib_name, char *err, size_t err_cap);
#include "checkpoint.h"
#include "hits.h"
#include "worker_pool.h"
#include "scheduler.h"
#include "search.h"
#include "json.h"
#include "gpulock.h"
#include "status.h"
#include "control.h"
#include "runlock.h"
#include "selftest.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#endif

#include "sha256.h"
#include "third_party/monocypher/monocypher.h"

static int fails;
static void tcheck(int ok, const char *what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

static void selftest_temp_dir(char *out, size_t cap) {
    char base[3800] = "";
#ifdef _WIN32
    DWORD n = GetTempPathA((DWORD)sizeof base, base);
    if (n == 0 || n >= sizeof base) base[0] = 0;
#else
    const char *env = getenv("TMPDIR");
    if (!env || !env[0]) env = "/tmp";
    snprintf(base, sizeof base, "%s", env);
#endif
    size_t blen = strlen(base);
    for (size_t i = 0; i < blen; i++)
        if (base[i] == '\\') base[i] = '/';
    while (blen > 1 && base[blen - 1] == '/') base[--blen] = 0;
    if (blen > 0 && gpulock_path_ascii(base)) {
        int w = snprintf(out, cap, "%s%cgramvanity-selftest-%d", base, PATH_SEP, process_id());
        if (w > 0 && (size_t)w < cap) return;
    }
    snprintf(out, cap, "%s%cresults%cjob-selftest-%d", root_dir, PATH_SEP, PATH_SEP, process_id());
}

static void selftest_rmdir_best_effort(const char *dir) {
    if (!dir || !dir[0]) return;
#ifdef _WIN32
    (void)RemoveDirectoryA(dir);
#else
    (void)rmdir(dir);
#endif
}

static int checkpoint_merge(const char *const *inputs, int n_inputs, const char *out_path,
                            struct Checkpoint *out, int *dropped, int *renamed,
                            char *err, size_t errn) {
    if (checkpoint_merge_build(inputs, n_inputs, out, dropped, renamed, err, errn)) return -1;
    if (checkpoint_merge_write(out_path, out, err, errn)) {
        checkpoint_free(out);
        return -1;
    }
    return 0;
}

#define ST_FAIL(...) do { \
    if (err && err_cap) snprintf(err, err_cap, __VA_ARGS__); \
    opt.testnet = saved_testnet; \
    if (chunk_saved) be->set_chunk_iters(ctx, saved_chunk); \
    return -1; \
} while (0)

int self_test_try(const ComputeBackend *be, ComputeContext *ctx, char *err, size_t err_cap) {
    if (err && err_cap) err[0] = 0;
    int saved_testnet = opt.testnet;
    int chunk_saved = 0;
    uint32_t saved_chunk = 64;
    // EN: 1. CPU primitives against published vectors
    // RU: 1. примитивы CPU против опубликованных векторов
    uint8_t h[32], seed[64];
    sha256((const uint8_t *)"abc", 3, h);
    char hx[129];
    hexs(h, 32, hx);
    if (strcmp(hx, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")) ST_FAIL("SELF-TEST FAILED: SHA-256");
    const char *abandon = "abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about";
    cpu_pbkdf2((const uint8_t *)abandon, strlen(abandon), SALT_MNEMONIC, 8, 2048, seed);
    hexs(seed, 64, hx);
    if (strcmp(hx, "5eb00bbddcf069084889a8ab9155568165f5c453ccb85e70811aaed6f6da5fc19a5ac40b389cd370d086206dec8aa6c43daea6690f20ad3d8d48b2d2ce9e38e4"))
        ST_FAIL("SELF-TEST FAILED: CPU PBKDF2 vs BIP39 test vector");
    // EN: 2. full derivation -> W5 address vs vectors produced by @ton/ton (throwaway phrases, never
    // EN: fund them)
    // RU: 2. полный вывод -> адрес W5 против векторов из @ton/ton (одноразовые фразы, не пополняйте их)
    opt.testnet = 0;
    struct { int mode; const char *phrase, *want; } vec[3] = {
        {BIP12, "abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about",
         "UQBHyu-oZVDHRYQ1-rKlGqpHy5yAqanPBirEQNMNOmfHLtaT"},
        {BIP24, "abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon "
                "abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon art",
         "UQC020bHeiUqqyw8BB4EttblmRidKkT_hnINJ-8rZCP0L1Dw"},
        {TON24, "exercise lawn pole excite tape shy judge episode twice crazy pudding unfold unique fatal scrub parade "
                "cover pretty payment shrimp ahead humor shoe merit",
         "UQBDJxXesUgF7mvh4aoc0aa5kjKFE1Pquz1T-u9Y_e0VQk41"}};
    for (int v = 0; v < 3; v++) {
        uint8_t priv[32], pub[32], id[32], s[64];
        size_t l = strlen(vec[v].phrase);
        if (vec[v].mode == TON24) {
            uint8_t e[64];
            ton_entropy(vec[v].phrase, l, e);
            cpu_pbkdf2(e, 64, SALT_TON_DEFAULT, 16, TON_ITERS, s);
            memcpy(priv, s, 32);
        } else {
            cpu_pbkdf2((const uint8_t *)vec[v].phrase, l, SALT_MNEMONIC, 8, 2048, s);
            cpu_slip10(s, priv);
        }
        ed25519_public(priv, pub);
        w5_account_id(pub, id);
        char uq[49];
        friendly(id, 0, uq);
        if (strcmp(uq, vec[v].want)) ST_FAIL("SELF-TEST FAILED: %s W5 address %s != %s", MODE_NAME[vec[v].mode], uq, vec[v].want);
    }
    if (!ton_valid(vec[2].phrase, strlen(vec[2].phrase))) ST_FAIL("SELF-TEST FAILED: TON validity");
    // EN: 2b. WalletTg (Telegram Wallet) addresses: trampoline code hash + BIP39 anchor key, both nets
    // RU: 2b. адреса WalletTg (Telegram Wallet): хеш кода trampoline + якорный ключ BIP39, обе сети
    struct { const char *anchor; int testnet; const char *want; } tgv[2] = {
        {"abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about", 0,
         "UQD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmKz_L"},
        {"legal winner thank year wave sausage worth useful legal winner thank yellow", 1,
         "0QBwqZDGPaXv1fkv3l373LWH8CGQh_UGZgHHcwy1N0XEjdJV"}};
    for (int v = 0; v < 2; v++) {
        uint8_t priv[32], pub[32], id[32];
        bip39_key(tgv[v].anchor, strlen(tgv[v].anchor), priv);
        ed25519_public(priv, pub);
        opt.testnet = tgv[v].testnet;
        tg_account_id(pub, tg_subwallet(), id);
        char uq[49];
        friendly(id, 0, uq);
        if (strcmp(uq, tgv[v].want))
            ST_FAIL("SELF-TEST FAILED: WalletTg %s address %s != %s", tgv[v].testnet ? "testnet" : "mainnet", uq, tgv[v].want);
    }
    opt.testnet = saved_testnet;
    { // EN: the signing half is an ordinary BIP39-12 phrase; check one known key
      // RU: подписывающая половина — обычная фраза BIP39-12; проверяем один известный ключ
        const char *signing = "letter advice cage absurd amount doctor acoustic avoid letter advice cage above";
        uint8_t priv[32], pub[32];
        bip39_key(signing, strlen(signing), priv);
        ed25519_public(priv, pub);
        hexs(pub, 32, hx);
        if (strcmp(hx, "9c3927b809a6c8d1459cdf08ca97657bab56bee90556d92c19e8d424da2e77f9"))
            ST_FAIL("SELF-TEST FAILED: WalletTg signing key");
    }
    // EN: 3. GPU PBKDF2 + SLIP-10 == CPU, incl. >128-byte keys and chunked iterations
    // RU: 3. GPU PBKDF2 + SLIP-10 == CPU, включая ключи >128 байт и разбитые на части итерации
    enum { N = 40 };
    uint64_t keys[N * 16], out[N * 4], outt[N * 8];
    uint8_t gpub[N * 32];
    uint8_t pws[N][200];
    size_t lens[N];
    be->get_tuning(ctx, &saved_chunk, NULL, NULL);
    be->set_chunk_iters(ctx, 700); // EN: forces 3 chunks for 2048 iterations
                                   // RU: даёт 3 части для 2048 итераций
    chunk_saved = 1;
    for (int i = 0; i < N; i++) {
        lens[i] = (size_t)(i % 3 == 0 ? 150 + i : 40 + i);
        random_bytes(pws[i], lens[i]);
        key_block(pws[i], lens[i], keys + i * 16);
    }
    ComputeJob *j = NULL;
    if (be->job_submit(ctx, &j, keys, N, SALT_KIND_MNEMONIC, 2048, 1, 0, out, gpub) != 0)
        ST_FAIL("SELF-TEST FAILED: job_submit (BIP39)");
    if (be->job_wait(ctx, j, NULL) != 0) {
        be->job_release(ctx, j);
        ST_FAIL("SELF-TEST FAILED: job_wait (BIP39)");
    }
    be->job_release(ctx, j);
    for (int i = 0; i < N; i++) {
        uint8_t ref[64], rp[32], got[32], rpub[32];
        cpu_pbkdf2(pws[i], lens[i], SALT_MNEMONIC, 8, 2048, ref);
        cpu_slip10(ref, rp);
        words_to_bytes(out + i * 4, 4, got);
        if (memcmp(rp, got, 32)) ST_FAIL("SELF-TEST FAILED: GPU PBKDF2+SLIP-10 != CPU (thread %d)", i);
        ed25519_public(rp, rpub);
        if (memcmp(rpub, gpub + i * 32, 32)) ST_FAIL("SELF-TEST FAILED: GPU Ed25519 != CPU (thread %d)", i);
    }
    { // EN: RFC 8032 test vector 1: seed -> public key, straight through the GPU kernel
      // RU: тестовый вектор 1 RFC 8032: seed -> публичный ключ, напрямую через ядро GPU
        static const uint8_t tv_seed[32] = {
            0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60, 0xba, 0x84, 0x4a, 0xf4, 0x92, 0xec, 0x2c, 0xc4,
            0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32, 0x69, 0x19, 0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60};
        static const uint8_t tv_pub[32] = {
            0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe, 0xd3, 0xc9, 0x64, 0x07, 0x3a,
            0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6, 0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68, 0xf7, 0x07, 0x51, 0x1a};
        uint64_t words[4];
        for (int w = 0; w < 4; w++) {
            uint64_t v = 0;
            for (int k = 0; k < 8; k++) v = (v << 8) | tv_seed[w * 8 + k];
            words[w] = v;
        }
        uint8_t got[32];
        if (be->selftest_edpub(ctx, words, got) != 0)
            ST_FAIL("SELF-TEST FAILED: selftest_edpub error");
        if (memcmp(got, tv_pub, 32)) ST_FAIL("SELF-TEST FAILED: GPU Ed25519 RFC 8032 test vector");
    }
    if (be->job_submit(ctx, &j, keys, N, SALT_KIND_TON_VERSION, TON_BASIC_ITERS, 0, 8, outt, NULL) != 0)
        ST_FAIL("SELF-TEST FAILED: job_submit (TON stage 1)");
    if (be->job_wait(ctx, j, NULL) != 0) {
        be->job_release(ctx, j);
        ST_FAIL("SELF-TEST FAILED: job_wait (TON stage 1)");
    }
    be->job_release(ctx, j);
    for (int i = 0; i < N; i++) {
        uint8_t ref[64], got[64];
        cpu_pbkdf2(pws[i], lens[i], SALT_TON_VERSION, 16, TON_BASIC_ITERS, ref);
        words_to_bytes(outt + i * 8, 8, got);
        if (memcmp(ref, got, 64)) ST_FAIL("SELF-TEST FAILED: GPU PBKDF2 (TON salt) != CPU (thread %d)", i);
    }
    { // EN: TON stage 2: private key at words 24..27 of the PState, public key on the GPU
      // RU: стадия 2 TON: приватный ключ в словах 24..27 PState, публичный ключ на GPU
        uint64_t tout[4 * 4];
        uint8_t tpub[4 * 32];
        if (be->job_submit(ctx, &j, keys, 2, SALT_KIND_TON_DEFAULT, TON_ITERS, 0, 4, tout, tpub) != 0)
            ST_FAIL("SELF-TEST FAILED: job_submit (TON stage 2)");
        if (be->job_wait(ctx, j, NULL) != 0) {
            be->job_release(ctx, j);
            ST_FAIL("SELF-TEST FAILED: job_wait (TON stage 2)");
        }
        be->job_release(ctx, j);
        for (int i = 0; i < 2; i++) {
            uint8_t ref[64], priv[32], rpub[32], got[32];
            cpu_pbkdf2(pws[i], lens[i], SALT_TON_DEFAULT, 16, TON_ITERS, ref);
            words_to_bytes(tout + i * 4, 4, got);
            if (memcmp(ref, got, 32)) ST_FAIL("SELF-TEST FAILED: GPU PBKDF2 (TON stage 2) != CPU (thread %d)", i);
            memcpy(priv, ref, 32);
            ed25519_public(priv, rpub);
            if (memcmp(rpub, tpub + i * 32, 32)) ST_FAIL("SELF-TEST FAILED: GPU Ed25519 (TON stage 2) != CPU (thread %d)", i);
        }
    }
    be->set_chunk_iters(ctx, saved_chunk);
    chunk_saved = 0;
    // EN: 4. BIP39 checksum helper
    // RU: 4. помощник проверки контрольной суммы BIP39
    uint8_t ent[32];
    int idx[24];
    random_bytes(ent, 32);
    bip39_indices(ent, 16, idx);
    if (!bip39_valid(idx, 12)) ST_FAIL("SELF-TEST FAILED: BIP39 checksum (12)");
    bip39_indices(ent, 32, idx);
    if (!bip39_valid(idx, 24)) ST_FAIL("SELF-TEST FAILED: BIP39 checksum (24)");
    return 0;
}
#undef ST_FAIL

void self_test(const ComputeBackend *be, ComputeContext *ctx) {
    char err[512] = "";
    if (self_test_try(be, ctx, err, sizeof err) != 0)
        die_reason("gpu_error", "%s", err[0] ? err : "SELF-TEST FAILED");
}

// EN: test helpers: rewrite a checkpoint file line by line, simulating hand edits. The line whose
// EN: trimmed content starts with `prefix` is replaced with `replacement` ("" deletes the line).
// RU: тестовые помощники: переписывают файл checkpoint построчно, имитируя ручные правки. Строка,
// RU: чьё содержимое после пробелов начинается с `prefix`, заменяется на `replacement` ("" удаляет).
static void test_edit_line(const char *path, const char *prefix, const char *replacement) {
    static char buf[524288];
    FILE *rf = fopen(path, "rb");
    if (!rf) return;
    size_t len = fread(buf, 1, sizeof buf - 1, rf);
    fclose(rf);
    FILE *wf = fopen(path, "wb");
    if (!wf) return;
    char *p = buf, *end = buf + len;
    while (p < end) {
        char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t ll = nl ? (size_t)(nl - p) : (size_t)(end - p);
        const char *q = p;
        size_t rem = ll;
        while (rem && (*q == ' ' || *q == '\t')) { q++; rem--; }
        size_t pl = strlen(prefix);
        if (rem >= pl && !memcmp(q, prefix, pl)) {
            if (replacement[0]) fprintf(wf, "%s\n", replacement);
        } else {
            fwrite(p, 1, ll, wf);
            fputc('\n', wf);
        }
        p += ll + (nl ? 1 : 0);
    }
    fclose(wf);
}

// EN: test helper: write a hand-built checkpoint body with a valid trailing checksum (the minimal
// EN: input files of the --checkpoint-merge tests)
// RU: тестовый помощник: записывает собранное вручную тело checkpoint с корректной итоговой
// RU: контрольной суммой (минимальные входные файлы тестов --checkpoint-merge)
static void test_write_cp(const char *path, const char *body, size_t body_len) {
    uint8_t d[32];
    char sumhex[65];
    sha256((const uint8_t *)body, body_len, d);
    hexs(d, 32, sumhex);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(body, 1, body_len, f);
    fprintf(f, "checksum = %s\n", sumhex);
    fclose(f);
}

// -------------------------------------------------------------- block 12 helpers (status)

// EN: Block 12 helpers. The ring and the snapshot of the status module are private (the Stage 3
// EN: architecture is frozen), so the ring-level behavior is asserted through the only public
// EN: observability path: the JSON file. The 48-char address markers embed the form number, plain
// EN: ASCII passes the serializer unchanged, so the expected fragments below match byte for byte.
// RU: Помощники блока 12. Кольцо и снимок модуля статуса приватны (архитектура Stage 3 заморожена),
// RU: поэтому поведение кольца проверяется через единственный публичный путь наблюдения - JSON-файл.
// RU: 48-символьные адресные маркеры содержат номер формы, чистый ASCII сериализатор проходит без
// RU: изменений, поэтому ожидаемые фрагменты ниже совпадают побайтово.
static void status_form_addr(int k, char *uq, size_t uqcap, char *eq, size_t eqcap) {
    snprintf(uq, uqcap, "UQFORM%02d%s", k, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
    snprintf(eq, eqcap, "EQFORM%02d%s", k, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
}

// EN: Builds and publishes one test form of block 12 (newest-first ring input): a zeroed StatusHit
// EN: with explicit flag values and, when file_prefix is given, n_files paths "<prefix><k>.txt".
// RU: Строит и публикует одну тестовую форму блока 12 (вход кольца, новые первыми): обнулённый
// RU: StatusHit с явными значениями флагов и, если задан file_prefix, n_files путями
// RU: "<prefix><k>.txt".
static void status_test_publish(uint64_t index, const char *uq, const char *eq, int tgt,
                                int verified, int saved, int n_files, const char *file_prefix,
                                int files_truncated, int path_truncated) {
    StatusHit h;
    memset(&h, 0, sizeof h);
    h.index = index;
    snprintf(h.uq, sizeof h.uq, "%s", uq);
    snprintf(h.eq, sizeof h.eq, "%s", eq);
    h.n_targets = 1;
    h.targets[0] = (uint16_t)tgt;
    h.verified = verified;
    h.saved = saved;
    for (int k = 0; k < n_files; k++)
        snprintf(h.files[k], sizeof h.files[0], "%s%d.txt", file_prefix, k);
    h.n_files = n_files;
    h.files_truncated = files_truncated;
    h.files_path_truncated = path_truncated;
    ts_iso(h.ts, sizeof h.ts);
    mutex_lock(&stat_lock);
    status_hit_publish(&h);
    mutex_unlock(&stat_lock);
}

// EN: Byte position of the `"index":"<v>"` marker of one entry, or -1.
// RU: Позиция в байтах маркера `"index":"<v>"` одной записи или -1.
static int status_entry_at(const char *txt, uint64_t index) {
    char needle[32];
    snprintf(needle, sizeof needle, "\"index\":\"%llu\"", (unsigned long long)index);
    const char *p = strstr(txt, needle);
    return p ? (int)(p - txt) : -1;
}

// EN: Whether the file contains the stable pre-ts prefix of one serialized hit entry: index, uq, eq,
// EN: the resolved target label, verified/saved, file/files, and both flags - everything except the
// EN: varying ts.
// RU: Есть ли в файле стабильный префикс сериализованной записи хита до ts: index, uq, eq,
// RU: разрешённую метку цели, verified/saved, file/files и оба флага - всё, кроме меняющегося ts.
static int status_entry_present(const char *txt, uint64_t index, int k, const char *label,
                                int verified, int saved, int n_files, const char *file_prefix,
                                int files_truncated, int path_truncated) {
    char frag[2400], uq[49], eq[49], files[2048];
    if (!txt) return 0;
    status_form_addr(k, uq, sizeof uq, eq, sizeof eq);
    files[0] = 0;
    size_t off = 0;
    for (int m = 0; m < n_files; m++) {
        char one[STATUS_HIT_PATH_MAX + 8];
        int w = snprintf(one, sizeof one, "%s\"%s%d.txt\"", m ? "," : "", file_prefix, m);
        if (w < 0 || off + (size_t)w >= sizeof files) return 0;
        memcpy(files + off, one, (size_t)w);
        off += (size_t)w;
    }
    files[off] = 0;
    int n = snprintf(frag, sizeof frag,
                     "{\"index\":\"%llu\",\"uq\":\"%s\",\"eq\":\"%s\",\"targets\":[\"%s\"],"
                     "\"verified\":%s,\"saved\":%s,\"file\":",
                     (unsigned long long)index, uq, eq, label,
                     verified ? "true" : "false", saved ? "true" : "false");
    if (n < 0 || (size_t)n >= sizeof frag) return 0;
    off = (size_t)n;
    if (n_files > 0)
        n = snprintf(frag + off, sizeof frag - off, "\"%s0.txt\",\"files\":[%s],"
                                                  "\"files_truncated\":%s,\"files_path_truncated\":%s",
                     file_prefix, files, files_truncated ? "true" : "false",
                     path_truncated ? "true" : "false");
    else
        n = snprintf(frag + off, sizeof frag - off, "null,\"files\":[],"
                                                    "\"files_truncated\":%s,\"files_path_truncated\":%s",
                     files_truncated ? "true" : "false", path_truncated ? "true" : "false");
    if (n < 0 || off + (size_t)n >= sizeof frag) return 0;
    return strstr(txt, frag) != NULL;
}

// EN: Every `"ts":"..."` occurrence (hit entries only: the top-level ts is a number) must be the
// EN: 20-char ISO 8601 UTC form of ts_iso(), and there must be exactly `want` of them.
// RU: Каждое вхождение `"ts":"..."` (только записи хитов: ts верхнего уровня - число) должно быть
// RU: 20-символьной формой ISO 8601 UTC от ts_iso(), и их должно быть ровно `want`.
static int status_ts_iso_all(const char *txt, int want) {
    int n = 0;
    for (const char *p = strstr(txt, "\"ts\":\""); p; p = strstr(p + 1, "\"ts\":\"")) {
        const char *v = p + 6;
        if (strlen(v) < 20) return 0;
        if (v[4] != '-' || v[7] != '-' || v[10] != 'T' || v[13] != ':' || v[16] != ':' || v[19] != 'Z')
            return 0;
        for (int i = 0; i < 20; i++) {
            if (i == 4 || i == 7 || i == 10 || i == 13 || i == 16 || i == 19) continue;
            if (v[i] < '0' || v[i] > '9') return 0;
        }
        n++;
    }
    return n == want;
}

// EN: Reads a whole small file into a heap buffer (the status record is about 25 KiB with a full
// EN: ring). Returns NULL on any failure; the caller frees.
// RU: Читает небольшой файл целиком в буфер из кучи (запись статуса с полным кольцом - около
// RU: 25 КиБ). Возвращает NULL при любой ошибке; вызывающий освобождает.
static char *status_read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 1 << 20) {
        fclose(f);
        return NULL;
    }
    char *buf = malloc((size_t)n + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    return buf;
}

// EN: Removes every file of dir whose name starts with prefix (the per-process
// EN: write_file_replace temporaries "status-test.json.tmp.<pid>").
// RU: Удаляет каждые файл dir, имя которого начинается с prefix (временные файлы write_file_replace
// RU: конкретного процесса "status-test.json.tmp.<pid>").
static void status_remove_tmp(const char *dir, const char *prefix) {
#ifdef _WIN32
    char pat[4200], p[4200];
    snprintf(pat, sizeof pat, "%s%c%s*", dir, PATH_SEP, prefix);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        snprintf(p, sizeof p, "%s%c%s", dir, PATH_SEP, fd.cFileName);
        remove(p);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return;
    size_t pl = strlen(prefix);
    struct dirent *e;
    while ((e = readdir(d)))
        if (!strncmp(e->d_name, prefix, pl)) {
            char p[4200];
            snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
            remove(p);
        }
    closedir(d);
#endif
}

// -------------------------------------------------------------- block 13 helpers (control)

// EN: Block 13 helpers (the control module, docs/ui.md section 5, Stage 5). The fixtures below
// EN: never overwrite existing objects: every creation is exclusive (CREATE_NEW / O_EXCL) and
// EN: every created file is registered in the owned list, so the cleanup can verify the identity
// EN: (Windows: volume serial + file index captured from the creation handle; POSIX: inode +
// EN: device from fstat) before unlinking. A state machine keeps one slot per file:
// EN: FREE -> RESERVED (only inside ctrl_excl_write, before the open) -> OWNED (immediately
// EN: after a successful exclusive creation, unconditionally - the file exists, so "created but
// EN: unregistered" is impossible) -> FREE (deleted after a confirmed identity match) or
// EN: RESIDUAL (identity mismatch / identity unavailable / deletion failure - reported, never
// EN: re-used, never deleted blindly). No unsuccessful scenario leaves a slot RESERVED.
// EN: Explicit TOCTOU note: the parent walk verifies every component, but a component can still
// EN: be swapped between the walk and the creation - the intermediate swap is excluded by
// EN: design only for the FINAL component (its exclusive creation fails on an existing object);
// EN: this residual risk is documented, not eliminated.
// RU: Помощники блока 13 (модуль control, docs/ui.md раздел 5, Stage 5). Фикстуры ниже никогда
// RU: не перезаписывают существующие объекты: каждое создание эксклюзивно (CREATE_NEW / O_EXCL),
// RU: а каждый созданный файл регистрируется в owned-списке, чтобы очистка могла проверить
// RU: идентичность (Windows: serial тома + file index с хэндла создания; POSIX: inode + device
// RU: из fstat) перед удалением. Автомат состояний держит один слот на файл:
// RU: FREE -> RESERVED (только внутри ctrl_excl_write, до открытия) -> OWNED (сразу после
// RU: успешного эксклюзивного создания, безусловно - файл существует, состояния "создан, но не
// RU: зарегистрирован" нет) -> FREE (удалён после подтверждённого совпадения идентичности) или
// RU: RESIDUAL (несовпадение/недоступность идентичности или ошибка удаления - в отчёт, слот не
// RU: переиспользуется, слепое удаление запрещено). Ни один неуспешный сценарий не оставляет
// RU: слот в RESERVED. Явное замечание о TOCTOU: parent_walk проверяет каждый компонент, но
// RU: компонент всё ещё может быть подменён между проходом и созданием - промежуточная подмена
// RU: не исключена дизайном; защищён только КОНЕЧНЫЙ компонент (его эксклюзивное создание
// RU: падает на существующем объекте); остаточный риск задокументирован, не устранён.
static unsigned char ctrl_fold_ascii(unsigned char c) {
#ifdef _WIN32
    // EN: Windows-only ASCII fold (A-Z -> a-z), plain arithmetic, no tolower()/locale
    // RU: ASCII-свёртка только на Windows (A-Z -> a-z), простая арифметика, без tolower()/locale
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
#else
    return c;
#endif
}

static int ctrl_is_sep(char c) {
    if (c == '/') return 1;
#ifdef _WIN32
    if (c == '\\') return 1;
#endif
    return 0;
}

// EN: Helper for Stage 11 block 16: concurrent atomic write_file_replace writer + reader.
// RU: Помощник для блока 16 (Stage 11): конкурентный писатель write_file_replace и читатель.
typedef struct {
    const char *path;
    int done;
    int write_errs;
    int writes_ok;
    int reads_ok;
    int reads_corrupt;
} ConcRwCtx;

static void conc_rw_worker(void *arg, int tid, int nt) {
    (void)nt;
    ConcRwCtx *c = (ConcRwCtx *)arg;
    char pad[900];
    memset(pad, 'x', sizeof pad - 1);
    pad[sizeof pad - 1] = 0;
    if (tid == 0) {
        char payload[1024];
        int w_ok = 0, w_err = 0;
        for (int i = 1; i <= 100; i++) {
            int n = snprintf(payload, sizeof payload, "{\"seq\":%06d,\"pad\":\"%s\"}", i, pad);
            if (write_file_replace(c->path, (const uint8_t *)payload, (size_t)n, 0) == 0)
                w_ok++;
            else
                w_err++;
        }
        __atomic_store_n(&c->writes_ok, w_ok, __ATOMIC_RELAXED);
        __atomic_store_n(&c->write_errs, w_err, __ATOMIC_RELAXED);
        __atomic_store_n(&c->done, 1, __ATOMIC_RELEASE);
    } else {
        char buf[2048];
        int expect_len = (int)strlen("{\"seq\":000001,\"pad\":\"\"}") + (int)sizeof pad - 1;
        int last_seq = 0, r_ok = 0, r_bad = 0, post_done = 0, iter = 0;
        for (;;) {
            int finished = __atomic_load_n(&c->done, __ATOMIC_ACQUIRE);
            FILE *f = fopen(c->path, "rb");
            if (f) {
                size_t n = fread(buf, 1, sizeof buf - 1, f);
                fclose(f);
                buf[n] = 0;
                int seq = 0;
                if ((int)n != expect_len || strncmp(buf, "{\"seq\":", 7) != 0 ||
                    buf[n - 2] != '"' || buf[n - 1] != '}' ||
                    sscanf(buf + 7, "%6d", &seq) != 1 || seq < 1 || seq < last_seq || seq > 100) {
                    r_bad++;
                } else {
                    last_seq = seq;
                    r_ok++;
                }
                if ((++iter & 15) == 0) sleep_ms(1);
            } else {
                sleep_ms(1);
            }
            if (finished) {
                int w_ok = __atomic_load_n(&c->writes_ok, __ATOMIC_RELAXED);
                if (r_ok > 0 || r_bad > 0 || w_ok == 0 || ++post_done >= 50) break;
            }
        }
        c->reads_ok = r_ok;
        c->reads_corrupt = r_bad;
    }
}

// EN: The fully qualified job directory, prepared once per self-test run: Windows resolves it
// EN: with GetFullPathNameA (the same CWD semantics control_init uses, 4096-byte buffer) and
// EN: requires the X:\ form; POSIX requires an absolute path. Trailing separators are trimmed
// EN: without shortening the root. CWD-dependent by construction: the self-test never changes
// EN: the global CWD, so the value reflects the launch directory.
// RU: Полный каталог задания, подготовленный один раз за запуск self-test: на Windows он
// RU: разрешается через GetFullPathNameA (та же CWD-семантика, что и в control_init, буфер
// RU: 4096) с обязательной формой X:\; на POSIX требуется абсолютный путь. Хвостовые
// RU: разделители обрезаются без укорачивания корня. Значение зависит от CWD по построению:
// RU: self-test никогда не меняет глобальный CWD, поэтому отражает каталог запуска.
enum { CTRL_JD_CAP = 4096 };
static char ctrl_jd_buf[CTRL_JD_CAP];
static size_t ctrl_jd_len;
static int ctrl_jd_valid;

static void ctrl_jd_prepare(const char *job_dir) {
    ctrl_jd_valid = 0;
    ctrl_jd_len = 0;
    ctrl_jd_buf[0] = 0;
    size_t len = 0;
#ifdef _WIN32
    DWORD ret = GetFullPathNameA(job_dir, CTRL_JD_CAP, ctrl_jd_buf, NULL);
    if (ret == 0 || ret >= CTRL_JD_CAP) return;
    len = strlen(ctrl_jd_buf);
    if (len != (size_t)ret) return;
    unsigned char c0 = (unsigned char)ctrl_jd_buf[0];
    if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z'))) return;
    if (ctrl_jd_buf[1] != ':' || ctrl_jd_buf[2] != '\\') return;
#else
    len = strlen(job_dir);
    if (len == 0 || len >= CTRL_JD_CAP || job_dir[0] != '/') return;
    memcpy(ctrl_jd_buf, job_dir, len + 1);
#endif
    if (!gpulock_path_ascii(ctrl_jd_buf)) return;
#ifdef _WIN32
    while (len > 3 && ctrl_is_sep(ctrl_jd_buf[len - 1])) ctrl_jd_buf[--len] = 0; // EN: the root "X:\" stays | RU: корень "X:\" не укорачивается
#else
    while (len > 1 && ctrl_is_sep(ctrl_jd_buf[len - 1])) ctrl_jd_buf[--len] = 0; // EN: the root "/" stays | RU: корень "/" не укорачивается
#endif
    ctrl_jd_len = len;
    ctrl_jd_valid = 1;
}

// EN: 1 when expected equals job_dir followed by a separator (a fixture nested inside the job
// EN: directory); 0 when the job directory is unknown, expected is job_dir itself or shorter,
// EN: or the boundary byte is not a separator ("job_dir2" is cut off). The prefix compare is
// EN: case-sensitive memcmp on POSIX and char-wise through ctrl_fold_ascii on Windows (the ANSI
// EN: APIs are case-insensitive for A-Z).
// RU: 1, когда expected равен job_dir с разделителем на границе (фикстура внутри каталога
// RU: задания); 0, когда каталог задания неизвестен, expected равен job_dir или короче, либо
// RU: граничный байт - не разделитель ("job_dir2" отсекается). Сравнение префикса: на POSIX -
// RU: регистрозависимый memcmp, на Windows - посимвольно через ctrl_fold_ascii (ANSI API
// RU: нечувствительны к регистру A-Z).
static int ctrl_contained(const char *expected) {
    if (!ctrl_jd_valid) return 0;
    size_t plen = strlen(expected);
    if (plen <= ctrl_jd_len) return 0;
#ifdef _WIN32
    for (size_t k = 0; k < ctrl_jd_len; k++)
        if (ctrl_fold_ascii((unsigned char)expected[k]) != ctrl_fold_ascii((unsigned char)ctrl_jd_buf[k]))
            return 0;
#else
    if (memcmp(expected, ctrl_jd_buf, ctrl_jd_len) != 0) return 0;
#endif
    if (!ctrl_is_sep(expected[ctrl_jd_len])) return 0;
    return 1;
}

// EN: Walks EVERY component of parent from the root down to parent itself and requires a real
// EN: directory without reparse/symlink at every step: Windows checks the drive type of the
// EN: root "X:\" and then GetFileAttributesA on each accumulated component; POSIX skips the
// EN: "/" root and lstat()s each accumulated component. parent must be fully qualified. Any
// EN: absence, error, non-directory, reparse point or symlink fails the walk.
// RU: Проходит ВСЕ компоненты parent от корня до parent включительно и требует на каждом шаге
// RU: настоящий каталог без reparse/symlink: на Windows проверяется тип диска корня "X:\" и
// RU: затем GetFileAttributesA каждого накопленного компонента; на POSIX корень "/" не
// RU: проверяется, каждый накопленный компонент проверяется lstat(). parent обязан быть полным
// RU: путём. Отсутствие, ошибка, не-каталог, reparse point или symlink проваливают проход.
static int ctrl_parent_walk(const char *parent) {
#ifdef _WIN32
    size_t len = strlen(parent);
    if (len < 3) return 0;
    unsigned char c0 = (unsigned char)parent[0];
    if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z'))) return 0;
    if (parent[1] != ':' || !ctrl_is_sep(parent[2])) return 0;
    char root[4] = {parent[0], ':', '\\', 0};
    UINT dtype = GetDriveTypeA(root);
    if (dtype == DRIVE_REMOTE || dtype == DRIVE_UNKNOWN || dtype == DRIVE_NO_ROOT_DIR) return 0;
    // EN: the accumulator starts at "X:"; every component appends its own separator, so the
    // EN: buffer never carries a doubled separator after the drive
    // RU: накопитель стартует с "X:"; каждый компонент добавляет свой разделитель, поэтому
    // RU: буфер никогда не несёт удвоенного разделителя после диска
    char acc[CTRL_JD_CAP];
    acc[0] = parent[0];
    acc[1] = ':';
    acc[2] = 0;
    size_t accn = 2, i = 3;
    while (i < len) {
        while (i < len && ctrl_is_sep(parent[i])) i++;
        if (i >= len) break;
        size_t s = i;
        while (i < len && !ctrl_is_sep(parent[i])) i++;
        size_t sl = i - s;
        if (accn + 1 + sl + 1 > sizeof acc) return 0;
        acc[accn++] = '\\';
        memcpy(acc + accn, parent + s, sl);
        accn += sl;
        acc[accn] = 0;
        DWORD a = GetFileAttributesA(acc);
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY) ||
            (a & FILE_ATTRIBUTE_REPARSE_POINT))
            return 0;
    }
    return 1;
#else
    if (parent[0] != '/') return 0;
    char acc[CTRL_JD_CAP];
    size_t accn = 0;
    const char *p = parent;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != '/') p++;
        size_t sl = (size_t)(p - s);
        if (accn + 1 + sl + 1 > sizeof acc) return 0;
        acc[accn++] = '/';
        memcpy(acc + accn, s, sl);
        accn += sl;
        acc[accn] = 0;
        struct stat st;
        if (lstat(acc, &st) != 0 || !S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) return 0;
    }
    return 1;
#endif
}

// EN: The owned-file registry. CTRL_OWN_MAX slots; a refusal to reserve means the file is NOT
// EN: created at all (reported as "capacity").
// RU: Реестр owned-файлов. До CTRL_OWN_MAX слотов; отказ в резервировании означает, что файл
// RU: вообще НЕ создаётся (в отчёте "capacity").
enum { CTRL_OWN_MAX = 32, CTRL_OWN_PATH = 4096 };
enum { CTRL_OWN_FREE = 0, CTRL_OWN_RESERVED, CTRL_OWN_OWNED, CTRL_OWN_RESIDUAL };
typedef struct {
    int ok;
#ifdef _WIN32
    DWORD vol_serial, idx_hi, idx_lo;
#else
    unsigned long long ino, dev;
#endif
} CtrlIdentity;
typedef struct {
    int state;
    char path[CTRL_OWN_PATH];
    CtrlIdentity id;
} CtrlOwned;
static CtrlOwned ctrl_owned[CTRL_OWN_MAX];
static int ctrl_reserve_failed; // EN: set when the last reserve had no free slot | RU: установлен, когда последний reserve не нашёл свободный слот

static int ctrl_own_reserve(const char *path) {
    ctrl_reserve_failed = 0;
    size_t len = strlen(path);
    if (len >= CTRL_OWN_PATH) {
        ctrl_reserve_failed = 1;
        return -1;
    }
    for (int k = 0; k < CTRL_OWN_MAX; k++)
        if (ctrl_owned[k].state == CTRL_OWN_FREE) {
            ctrl_owned[k].state = CTRL_OWN_RESERVED; // EN: the only reserve site: ctrl_excl_write | RU: единственное место резервирования: ctrl_excl_write
            return k;
        }
    ctrl_reserve_failed = 1;
    return -1;
}

static void ctrl_own_commit(int slot, const char *path, const CtrlIdentity *id) {
    // EN: the reserve pre-guaranteed the capacity, so the copy is unconditional
    // RU: reserve заранее гарантировал вместимость, поэтому копирование безусловно
    snprintf(ctrl_owned[slot].path, sizeof ctrl_owned[slot].path, "%s", path);
    ctrl_owned[slot].id = *id;
    ctrl_owned[slot].state = CTRL_OWN_OWNED; // EN: RESERVED -> OWNED right after the creation | RU: RESERVED -> OWNED сразу после создания
}

static void ctrl_own_release(int slot) {
    ctrl_owned[slot].state = CTRL_OWN_FREE; // EN: RESERVED -> FREE: no file was created | RU: RESERVED -> FREE: файл не создан
}

// EN: Exclusive fixture writer: 1 = created (and registered OWNED), 0 = the object already
// EN: exists (never overwritten), -1 = reserve refusal or another error. After a successful
// EN: creation the file stays in the owned list even when the write or the close fails: the
// EN: caller never deletes it ad hoc, ctrl_own_cleanup removes it after the identity check.
// RU: Эксклюзивный писатель фикстур: 1 = создан (и зарегистрирован как OWNED), 0 = объект уже
// RU: существует (никогда не перезаписывается), -1 = отказ reserve или иная ошибка. После
// RU: успешного создания файл остаётся в owned-списке даже при ошибке записи или close:
// RU: вызывающий никогда не удаляет его сам - ctrl_own_cleanup удалит его после проверки
// RU: идентичности.
static int ctrl_excl_write(const char *path, const void *data, size_t len) {
    int slot = ctrl_own_reserve(path);
    if (slot < 0) return -1; // EN: no slot: the file is NOT created | RU: нет слота: файл НЕ создаётся
#ifdef _WIN32
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        ctrl_own_release(slot);
        return e == ERROR_FILE_EXISTS ? 0 : -1;
    }
    CtrlIdentity id;
    memset(&id, 0, sizeof id);
    BY_HANDLE_FILE_INFORMATION fi;
    // EN: identity capture from the CREATION handle; a capture failure leaves OWNED with
    // EN: id.ok = 0 (the file exists - it is never treated as unregistered)
    // RU: идентичность снимается с ХЭНДЛА СОЗДАНИЯ; неудача снятия оставляет OWNED с
    // RU: id.ok = 0 (файл существует - "незарегистрированным" он не считается)
    id.ok = GetFileInformationByHandle(h, &fi);
    if (id.ok) {
        id.vol_serial = fi.dwVolumeSerialNumber;
        id.idx_hi = fi.nFileIndexHigh;
        id.idx_lo = fi.nFileIndexLow;
    }
    ctrl_own_commit(slot, path, &id);
    const unsigned char *p = (const unsigned char *)data;
    size_t left = len;
    int werr = 0;
    while (left > 0) {
        DWORD wr = 0;
        if (!WriteFile(h, p, (DWORD)left, &wr, NULL) || wr == 0) {
            werr = 1;
            break;
        }
        p += wr;
        left -= wr;
    }
    BOOL closed = CloseHandle(h); // EN: close on ANY write error; the file stays OWNED | RU: close при любой ошибке записи; файл остаётся OWNED
    if (werr) return -1;
    if (!closed) return -1; // EN: OWNED remains -> cleanup reports it | RU: OWNED остаётся -> cleanup сообщит
    return 1;
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) {
        int e = errno;
        ctrl_own_release(slot);
        // EN: EEXIST: the object exists. O_NOFOLLOW: a symlink target yields EEXIST/ELOOP -
        // EN: both documented POSIX rejections, the exact errno is not guaranteed, and the
        // EN: target is never created through the link.
        // RU: EEXIST: объект существует. O_NOFOLLOW: цель-symlink даёт EEXIST/ELOOP -
        // RU: оба - документированные отказы POSIX, точный errno не гарантируется, а цель
        // RU: через ссылку не создаётся.
        return e == EEXIST ? 0 : -1;
    }
    CtrlIdentity id;
    memset(&id, 0, sizeof id);
    struct stat st;
    id.ok = fstat(fd, &st) == 0;
    if (id.ok) {
        id.ino = (unsigned long long)st.st_ino;
        id.dev = (unsigned long long)st.st_dev;
    }
    ctrl_own_commit(slot, path, &id);
    const unsigned char *p = (const unsigned char *)data;
    size_t off = 0;
    int werr = 0;
    while (off < len) {
        ssize_t w = write(fd, p + off, len - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) {
            werr = 1;
            break;
        }
        off += (size_t)w;
    }
    int closed = close(fd); // EN: close on ANY write error; the file stays OWNED | RU: close при любой ошибке записи; файл остаётся OWNED
    if (werr) return -1;
    if (closed != 0) return -1; // EN: OWNED remains -> cleanup reports it | RU: OWNED остаётся -> cleanup сообщит
    return 1;
#endif
}

// EN: 1 = documented absence (the exact not-found codes), 0 = the object exists or the answer
// EN: is ambiguous (any other error): ambiguity never authorizes a touch.
// RU: 1 = документированное отсутствие (точные коды not-found), 0 = объект существует или ответ
// RU: неоднозначен (любая другая ошибка): неоднозначность никогда не разрешает касание.
static int ctrl_absent(const char *path) {
#ifdef _WIN32
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return 0;
    DWORD e = GetLastError();
    return (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? 1 : 0;
#else
    struct stat st;
    if (stat(path, &st) == 0) return 0;
    return errno == ENOENT ? 1 : 0;
#endif
}

// EN: Owned-list cleanup: every OWNED file is deleted only after an identity re-check on a
// EN: freshly opened handle/stat. Already-gone files free their slot; identity mismatches,
// EN: unavailable identities and deletion failures become RESIDUAL with a report. No retry.
// RU: Очистка owned-списка: каждый OWNED-файл удаляется только после повторной проверки
// RU: идентичности на свежесозданном хэндле/stat. Уже исчезнувшие файлы освобождают слот;
// RU: несовпадения идентичности, недоступная идентичность и ошибки удаления переводят слот в
// RU: RESIDUAL с отчётом. Повторных попыток нет.
static void ctrl_own_cleanup(void) {
    for (int k = 0; k < CTRL_OWN_MAX; k++) {
        if (ctrl_owned[k].state != CTRL_OWN_OWNED) continue;
        const char *path = ctrl_owned[k].path;
        if (!ctrl_owned[k].id.ok) {
            ctrl_owned[k].state = CTRL_OWN_RESIDUAL;
            printf("     control selftest: identity unavailable - left in place: %s\n", path);
            continue;
        }
#ifdef _WIN32
        HANDLE h2 = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                NULL, OPEN_EXISTING, 0, NULL);
        if (h2 == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            if (e == ERROR_FILE_NOT_FOUND) {
                printf("     control selftest: already gone: %s\n", path);
                ctrl_owned[k].state = CTRL_OWN_FREE;
            } else {
                ctrl_owned[k].state = CTRL_OWN_RESIDUAL;
                printf("     control selftest: reopen failed (error %lu) - left in place: %s\n",
                       (unsigned long)e, path);
            }
            continue;
        }
        BY_HANDLE_FILE_INFORMATION fi;
        int match = GetFileInformationByHandle(h2, &fi) &&
                    fi.dwVolumeSerialNumber == ctrl_owned[k].id.vol_serial &&
                    fi.nFileIndexHigh == ctrl_owned[k].id.idx_hi &&
                    fi.nFileIndexLow == ctrl_owned[k].id.idx_lo;
        CloseHandle(h2);
        if (!match) {
            ctrl_owned[k].state = CTRL_OWN_RESIDUAL;
            printf("     control selftest: identity mismatch - left in place: %s\n", path);
            continue;
        }
        if (DeleteFileA(path)) {
            ctrl_owned[k].state = CTRL_OWN_FREE;
        } else {
            ctrl_owned[k].state = CTRL_OWN_RESIDUAL;
            printf("     control selftest: delete failed (error %lu) - left in place: %s\n",
                   (unsigned long)GetLastError(), path);
        }
#else
        struct stat st;
        if (stat(path, &st) != 0) {
            if (errno == ENOENT) {
                printf("     control selftest: already gone: %s\n", path);
                ctrl_owned[k].state = CTRL_OWN_FREE;
            } else {
                ctrl_owned[k].state = CTRL_OWN_RESIDUAL;
                printf("     control selftest: stat failed (errno %d) - left in place: %s\n", errno,
                       path);
            }
            continue;
        }
        if ((unsigned long long)st.st_ino != ctrl_owned[k].id.ino ||
            (unsigned long long)st.st_dev != ctrl_owned[k].id.dev) {
            ctrl_owned[k].state = CTRL_OWN_RESIDUAL;
            printf("     control selftest: identity mismatch - left in place: %s\n", path);
            continue;
        }
        if (unlink(path) == 0) {
            ctrl_owned[k].state = CTRL_OWN_FREE;
        } else {
            ctrl_owned[k].state = CTRL_OWN_RESIDUAL;
            printf("     control selftest: unlink failed (errno %d) - left in place: %s\n", errno,
                   path);
        }
#endif
    }
    // EN: the final report lists every RESIDUAL path with its slot
    // RU: итоговый отчёт перечисляет каждый RESIDUAL-путь со своим слотом
    for (int k = 0; k < CTRL_OWN_MAX; k++)
        if (ctrl_owned[k].state == CTRL_OWN_RESIDUAL)
            printf("     control selftest: RESIDUAL (not deleted, left for the owner): %s\n",
                   ctrl_owned[k].path);
}

// EN: Directories created by the relative-fixture case, registered one by one and removed in
// EN: reverse order at the end (only while empty; a failure is reported and the directory is
// EN: left for the owner).
// RU: Каталоги, созданные случаем относительной фикстуры: регистрируются по одному и удаляются
// RU: в обратном порядке в конце (только пустые; ошибка - в отчёт, каталог остаётся владельцу).
enum { CTRL_DIRS_MAX = 16, CTRL_DIR_PATH = 4096 };
static char ctrl_dirs[CTRL_DIRS_MAX][CTRL_DIR_PATH];
static int ctrl_dirs_n;

static void ctrl_dirs_register(const char *path) {
    if (ctrl_dirs_n < CTRL_DIRS_MAX && strlen(path) < CTRL_DIR_PATH) {
        snprintf(ctrl_dirs[ctrl_dirs_n], CTRL_DIR_PATH, "%s", path);
        ctrl_dirs_n++;
    }
}

static void ctrl_dirs_remove_reverse(void) {
    while (ctrl_dirs_n > 0) {
        ctrl_dirs_n--;
        const char *path = ctrl_dirs[ctrl_dirs_n];
#ifdef _WIN32
        if (!RemoveDirectoryA(path))
            printf("     control selftest: RemoveDirectory failed (error %lu) - left in place: %s\n",
                   (unsigned long)GetLastError(), path);
#else
        if (rmdir(path) != 0)
            printf("     control selftest: rmdir failed (errno %d) - left in place: %s\n", errno,
                   path);
#endif
    }
}

// EN: Creates one nested parent component: 1 = created by this test (registered by the caller),
// EN: 0 = already existed and verified as a REAL directory without reparse/symlink (not ours:
// EN: not registered, not removed), -1 = unusable (a file, a reparse point, a symlink or an
// EN: error).
// RU: Создаёт один вложенный родительский компонент: 1 = создан этим тестом (регистрирует
// RU: вызывающий), 0 = уже существовал и проверен как НАСТОЯЩИЙ каталог без reparse/symlink
// RU: (не наш: не регистрируется, не удаляется), -1 = непригоден (файл, reparse point, symlink
// RU: или ошибка).
static int ctrl_mkdir_component(const char *path) {
#ifdef _WIN32
    if (CreateDirectoryA(path, NULL)) return 1;
    DWORD e = GetLastError();
    if (e != ERROR_ALREADY_EXISTS) return -1;
    DWORD a = GetFileAttributesA(path);
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY) ||
        (a & FILE_ATTRIBUTE_REPARSE_POINT))
        return -1;
    return 0;
#else
    if (mkdir(path, 0700) == 0) return 1;
    if (errno != EEXIST) return -1;
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) return -1;
    return 0;
#endif
}

// EN: Test-side byte reader for the content-preservation check (stdio; the control module
// EN: itself never uses stdio paths).
// RU: Тестовое побайтовое чтение для проверки сохранности содержимого (stdio; сам модуль
// RU: control путей stdio не использует).
static int ctrl_read_exact(const char *path, unsigned char *buf, size_t cap, size_t *out_n) {
    *out_n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buf, 1, cap, f);
    int extra = fgetc(f) != EOF; // EN: more data than cap -> refuse | RU: больше cap -> отказ
    fclose(f);
    if (extra) return 0;
    *out_n = n;
    return 1;
}

// EN: Counts entries named control-* in dir (any type); a missing or unreadable directory
// EN: counts as 0. This is the "ls confirmation" that the test cleaned up after itself.
// RU: Считает записи control-* в каталоге (любого типа); отсутствующий или нечитаемый каталог
// RU: даёт 0. Это "ls-подтверждение" того, что тест убрал за собой.
static int ctrl_scan_leftovers(const char *dir) {
#ifdef _WIN32
    char pat[4224];
    snprintf(pat, sizeof pat, "%s\\control-*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int n = 0;
    do {
        if (!strncmp(fd.cFileName, "control-", 8)) n++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return n;
#else
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
        if (!strncmp(e->d_name, "control-", 8)) n++;
    closedir(d);
    return n;
#endif
}

// -------------------------------------------------------------- block 14 helpers (runlock)

// EN: 1 when the JSON holds "key":<number> with a fractional part (digit, then '.', then a
// EN: digit); the number scan stops at the first character outside [0-9.]. Used for the
// EN: "started" field of the run.lock snapshot.
// RU: 1, когда JSON содержит "key":<число> с дробной частью (цифра, затем '.', затем цифра);
// RU: разбор числа останавливается на первом символе вне [0-9.]. Используется для поля
// RU: "started" snapshot run.lock.
static int rl_fraction_number(const char *buf, const char *key) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(buf, pat);
    if (!p) return 0;
    p += strlen(pat);
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') p++;
    if (*p != '.') return 0;
    p++;
    return *p >= '0' && *p <= '9';
}

// EN: Block 21 helper: concurrent writer/reader stress test for F2 cursor synchronization.
// EN: Thread 0 repeatedly allocates and commits det cursors; thread 1 repeatedly snapshots
// EN: and saves the checkpoint (mimicking the Windows console-close handler). Under
// EN: GV_LOCK_DEBUG any lock-order violation aborts immediately.
// RU: Помощник блока 21: многопоточный стресс-тест синхронизации курсоров F2. Поток 0
// RU: выделяет и коммитит курсоры det; поток 1 многократно снимает снимок и сохраняет
// RU: checkpoint (имитируя обработчик закрытия консоли Windows). При GV_LOCK_DEBUG любое
// RU: нарушение порядка блокировок сразу вызывает abort().
typedef struct {
    int save_fails;
    int mono_ok;
    int done_flag;
} F2StressCtx;

static void f2_stress_fn(void *p, int tid, int nt) {
    (void)nt;
    F2StressCtx *c = (F2StressCtx *)p;
    if (tid == 0) {
        for (int i = 0; i < 400; i++) {
            uint32_t got = 0;
            uint64_t b = det_alloc(16, &got);
            if (got) {
                det_commit_s1(b + got);
                det_commit(b + got);
            }
        }
        __atomic_store_n(&c->done_flag, 1, __ATOMIC_RELEASE);
    } else {
        uint64_t prev_next = 0, prev_s1 = 0;
        while (!__atomic_load_n(&c->done_flag, __ATOMIC_ACQUIRE)) {
            mutex_lock(&stat_lock);
            uint64_t n = det.next, s1 = det.s1_next;
            mutex_unlock(&stat_lock);
            if (n < prev_next || s1 < prev_s1 || s1 < n) c->mono_ok = 0;
            prev_next = n;
            prev_s1 = s1;
            if (checkpoint_save() != 0) c->save_fails++;
        }
        if (checkpoint_save() != 0) c->save_fails++;
    }
}

static void det_unit_tests(void) {
    // EN: 1. determinism: key+index -> same entropy every time, different key/index -> different
    // RU: 1. детерминизм: ключ+индекс -> одна и та же энтропия, другой ключ/индекс -> другая
    uint8_t k1[32], k2[32], a[33], b[33], c[33];
    memset(k1, 0x11, 32);
    memset(k2, 0x22, 32);
    uint64_t idxs[] = {0, 1, 2, 1000000000ULL, 0xFFFFFFFFULL, 0x8000000000000000ULL};
    int det_ok = 1, diff_ok = 1;
    for (size_t i = 0; i < sizeof idxs / sizeof idxs[0]; i++) {
        det_entropy_ex(k1, BIP12, idxs[i], a, 16);
        det_entropy_ex(k1, BIP12, idxs[i], b, 16);
        if (memcmp(a, b, 16)) det_ok = 0;
        det_entropy_ex(k1, BIP24, idxs[i], c, 32);
        if (!memcmp(a, c, 16)) diff_ok = 0; // EN: mode separation (trivially true by construction, but cheap)
                                            // RU: разделение режимов (тривиально по построению, но дёшево)
        det_entropy_ex(k1, TG, idxs[i], c, 16);
        if (!memcmp(a, c, 16)) diff_ok = 0; // EN: tg-wallet has its own entropy space too
                                            // RU: у tg-wallet тоже своё пространство энтропии
        det_entropy_ex(k1, DETSIGN, idxs[i], c, 16);
        if (!memcmp(a, c, 16)) diff_ok = 0; // EN: and the signing half another one
                                            // RU: а у подписывающей половины — ещё одно
        det_entropy_ex(k2, BIP12, idxs[i], b, 16);
        if (!memcmp(a, b, 16)) diff_ok = 0;
    }
    for (size_t i = 1; i < sizeof idxs / sizeof idxs[0]; i++) {
        det_entropy_ex(k1, BIP12, idxs[0], a, 16);
        det_entropy_ex(k1, BIP12, idxs[i], b, 16);
        if (!memcmp(a, b, 16)) diff_ok = 0;
    }
    tcheck(det_ok, "det: same key + index = same entropy");
    tcheck(diff_ok, "det: different key/index/mode = different entropy");
    // EN: 2. derived BIP39 candidates are valid phrases (checksum) and derivable addresses
    // RU: 2. выведенные кандидаты BIP39 — корректные фразы (контрольная сумма) с выводимыми адресами
    int v12 = 1, v24 = 1, addr_det = 1;
    char first_uq[49] = {0}, second_uq[49] = {0};
    for (uint64_t i = 0; i < 50; i++) {
        Derived d;
        derive_candidate(k1, BIP12, i, &d);
        if (!bip39_valid(d.idx, 12)) v12 = 0;
        if (i == 0) friendly(d.id, 0, first_uq);
        if (i == 1) friendly(d.id, 0, second_uq);
        derive_candidate(k1, BIP24, i + 7777, &d);
        if (!bip39_valid(d.idx, 24)) v24 = 0;
        crypto_wipe(&d, sizeof d);
    }
    {
        Derived d;
        char uq[49];
        derive_candidate(k1, BIP12, 0, &d);
        friendly(d.id, 0, uq);
        if (strcmp(uq, first_uq)) addr_det = 0;   // EN: same key + index = same address
                                                  // RU: тот же ключ + индекс = тот же адрес
        if (!strcmp(first_uq, second_uq)) addr_det = 0; // EN: neighbouring indices differ
                                                        // RU: соседние индексы различаются
        crypto_wipe(&d, sizeof d);
    }
    tcheck(v12, "det: bip39-12 candidates pass the BIP39 checksum");
    tcheck(v24, "det: bip39-24 candidates pass the BIP39 checksum");
    tcheck(addr_det, "det: index 0 reproduces the same address, index 1 differs");
    // EN: 2b. tg-wallet candidates: both halves pass the BIP39 checksum, addresses are deterministic
    // RU: 2b. кандидаты tg-wallet: обе половины проходят контрольную сумму BIP39, адреса детерминированы
    int tg_ok = 1;
    char tg_first[49] = {0}, tg_second[49] = {0};
    for (uint64_t i = 0; i < 8; i++) {
        Derived d;
        derive_candidate(k1, TG, i, &d);
        if (d.nw != 24 || !bip39_valid(d.idx, 12) || !bip39_valid(d.idx + 12, 12)) tg_ok = 0;
        if (i == 0) friendly(d.id, 0, tg_first);
        if (i == 1) friendly(d.id, 0, tg_second);
        crypto_wipe(&d, sizeof d);
    }
    if (!strcmp(tg_first, tg_second)) tg_ok = 0;
    tcheck(tg_ok, "det: tg-wallet halves pass the BIP39 checksum, index 0 and 1 differ");
    // EN: 3. parse_u64 and overflow
    // RU: 3. parse_u64 и переполнение
    uint64_t v;
    tcheck(parse_u64("0", &v) == 0 && v == 0, "parse_u64 zero");
    tcheck(parse_u64("18446744073709551615", &v) == 0 && v == UINT64_MAX, "parse_u64 max");
    tcheck(parse_u64("18446744073709551616", &v) == -1, "parse_u64 overflow rejected");
    tcheck(parse_u64("-1", &v) == -1 && parse_u64(" -1", &v) == -1 && parse_u64(" 5", &v) == -1 &&
           parse_u64("+5", &v) == -1 && parse_u64("12x", &v) == -1 && parse_u64("", &v) == -1,
           "parse_u64 junk rejected");
    uint64_t r;
    tcheck(add_ovf_u64(UINT64_MAX - 1, 1, &r) == 0 && r == UINT64_MAX, "add_ovf_u64 boundary ok");
    tcheck(add_ovf_u64(UINT64_MAX, 1, &r) == -1, "add_ovf_u64 overflow detected");
    // EN: 4. range bookkeeping: allocation never crosses the end, clamps to the remainder
    // RU: 4. учёт диапазона: выделение не выходит за конец и урезается до остатка
    det.enabled = 1;
    memcpy(det.key, k1, 32);
    det.start = 1000;
    det.cursor = det.next = 1000;
    det.end = 1100;
    det.has_end = 1;
    uint32_t got;
    uint64_t total = 0, base;
    int range_ok = 1, monotone = 1;
    uint64_t monotone_base = det.start; // EN: first allocation must begin exactly at start
                                        // RU: первое выделение должно начинаться ровно с start
    while ((base = det_alloc(64, &got)) || got) {
        if (got == 0) break;
        if (base != monotone_base) monotone = 0;
        if (base + got > 1100) range_ok = 0;
        monotone_base = base + got;
        total += got;
    }
    uint32_t got0;
    det_alloc(64, &got0);
    tcheck(total == 100 && got0 == 0 && range_ok && monotone, "det: batches cover the range exactly, no overrun");
    // EN: 5. checkpoint roundtrip + corruption detection (mutexes are initialized in main)
    // RU: 5. roundtrip checkpoint + обнаружение повреждения (мьютексы инициализируются в main)
    opt.mode = TG;
    opt.form = FORM_EQ;
    opt.ignore_case = 0;
    opt.testnet = 1;
    n_targets = 0;
    Target *ta = new_target();
    snprintf(ta->name, sizeof ta->name, "A");
    snprintf(ta->given_name, sizeof ta->given_name, "A");
    snprintf(ta->label, sizeof ta->label, "%s", "\xD0\x9F\xD0\xB0\xD1\x88\xD0\xB0");
    ta->name_given = 1;
    ta->has_suffix = 1;
    strlist_add(&ta->suffix, "[a-z_]OK", strlen("[a-z_]OK"));
    ta->count_given = 1;
    ta->count = 1;
    ta->hits = 1;
    ta->all_patterns = 1;
    snprintf(ta->out_dir, sizeof ta->out_dir, "%s%cresults%cout-A", root_dir, PATH_SEP, PATH_SEP);
    target_compile(ta);
    ta->suf_hits[0] = 1; // EN: the one alternative already has its hit
                         // RU: у единственной альтернативы уже есть свой хит
    Target *tb = new_target();
    snprintf(tb->name, sizeof tb->name, "B");
    snprintf(tb->given_name, sizeof tb->given_name, "B");
    snprintf(tb->label, sizeof tb->label, "B");
    tb->name_given = 1;
    tb->has_prefix = tb->has_suffix = 1;
    strlist_add(&tb->prefix, "MOON", 4);
    strlist_add(&tb->suffix, "HELLO", 5);
    tb->hits = 3;
    tb->ignore_case = 1;
    snprintf(tb->out_dir, sizeof tb->out_dir, "%s%cresults%cout-B", root_dir, PATH_SEP, PATH_SEP);
    target_compile(tb);
    tb->pre_hits[0] = 2;
    tb->suf_hits[0] = 1;
    det.next = 1050;
    det.s1_next = 1050;
    total_done = 123456;
    hits_found = 4;
    verified = 3;
    char selftest_dir[4096];
    selftest_temp_dir(selftest_dir, sizeof selftest_dir);
    snprintf(job_dir, sizeof job_dir, "%s", selftest_dir);
    char path[4096];
    mkdir_p(job_dir);
    snprintf(path, sizeof path, "%s%cselftest.checkpoint", job_dir, PATH_SEP);
    remove(path);
    snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", path);
    tcheck(checkpoint_save() == 0, "checkpoint: saved");
    struct Checkpoint in;
    char err[256];
    int cp_ok = (checkpoint_load(path, &in, err, sizeof err) == 0);
    tcheck(cp_ok, "checkpoint: loaded");
    int same = cp_ok && in.mode == TG && (in.flags & 1) && (in.flags & 2) && in.n_targets == 2 &&
               in.targets != NULL &&
               !strcmp(in.targets[0].name, "A") && !strcmp(in.targets[0].label, ta->label) &&
               in.targets[0].n_suffix == 1 &&
               !strcmp(in.targets[0].suffix[0], "[a-z_]OK") && (in.targets[0].flags & 2) &&
               !(in.targets[0].flags & 1) && in.targets[0].count == 1 && in.targets[0].hits == 1 &&
               (in.targets[0].flags & 8) && in.targets[0].suf_hits && in.targets[0].suf_hits[0] == 1 &&
               !strcmp(in.targets[0].out, ta->out_dir) &&
               !strcmp(in.targets[1].name, "B") && !strcmp(in.targets[1].label, "B") &&
               in.targets[1].n_prefix == 1 &&
               !strcmp(in.targets[1].prefix[0], "MOON") && in.targets[1].n_suffix == 1 &&
               !strcmp(in.targets[1].suffix[0], "HELLO") && (in.targets[1].flags & 1) &&
               !(in.targets[1].flags & 2) && in.targets[1].hits == 3 &&
               !(in.targets[1].flags & 8) && in.targets[1].pre_hits && in.targets[1].pre_hits[0] == 2 &&
               in.targets[1].suf_hits && in.targets[1].suf_hits[0] == 1 &&
               !strcmp(in.targets[1].out, tb->out_dir) &&
               !strcmp(in.job_dir, job_dir) && in.start == 1000 && in.next == 1050 && in.s1_next == 1050 &&
               in.end == 1100 && in.done == 123456 && in.unique_hits == 4 && in.verified == 3 &&
               !memcmp(in.key, k1, 32);
    tcheck(same, "checkpoint: all target fields survive the roundtrip");
    checkpoint_free(&in);
    {
        int key_wiped = 1;
        for (int k = 0; k < 32; k++)
            if (in.key[k] != 0) { key_wiped = 0; break; }
        tcheck(key_wiped, "checkpoint_free: wipes secret search key");
    }
    tcheck(cpu_count() >= 1, "platform: cpu_count returns positive core count");
    // EN: corrupt one byte -> the checksum must catch it
    // RU: портим один байт -> контрольная сумма должна это поймать
    FILE *f = fopen(path, "r+b");
    if (f) {
        fseek(f, 40, SEEK_SET);
        int ch = fgetc(f);
        fseek(f, 40, SEEK_SET);
        fputc(ch ^ 0x40, f);
        fclose(f);
    }
    tcheck(checkpoint_load(path, &in, err, sizeof err) == -1, "checkpoint: corrupted file rejected");
    // EN: truncated file (part of the checksum line is gone) -> rejected
    // RU: обрезанный файл (срезана часть строки checksum) -> отвергнут
    f = fopen(path, "rb");
    static uint8_t buf[524288];
    size_t len = f ? fread(buf, 1, sizeof buf, f) : 0;
    if (f) fclose(f);
    f = fopen(path, "wb");
    if (f) {
        if (len > 10) fwrite(buf, 1, len - 10, f);
        fclose(f);
    }
    tcheck(checkpoint_load(path, &in, err, sizeof err) == -1, "checkpoint: truncated file rejected");
    // EN: missing checksum line completely -> rejected by load, repairable by --checkpoint-fix
    // RU: полное отсутствие строки checksum -> отвергается при загрузке, чинится --checkpoint-fix
    checkpoint_save();
    test_edit_line(path, "checksum", "");
    tcheck(checkpoint_load(path, &in, err, sizeof err) == -1,
           "checkpoint: missing checksum line rejected");
    tcheck(checkpoint_fix(path, &in, err, sizeof err) == 0,
           "checkpoint: --checkpoint-fix restores missing checksum line");
    checkpoint_free(&in);
    tcheck(checkpoint_load(path, &in, err, sizeof err) == 0,
           "checkpoint: reloaded after missing checksum fix");
    checkpoint_free(&in);
    // EN: empty slot mask in compiled Pattern -> pattern_possible returns 0
    // RU: пустая маска в позиции Pattern -> pattern_possible возвращает 0
    {
        Pattern empty_slot;
        memset(&empty_slot, 0, sizeof empty_slot);
        empty_slot.len = 1;
        empty_slot.prefix = 0;
        tcheck(pattern_possible(&empty_slot) == 0, "pattern_possible: empty suffix slot rejected");
    }
    // EN: hand edit: a raised count breaks the checksum, --checkpoint-fix legalizes the edit
    // RU: ручная правка: поднятый count ломает контрольную сумму, --checkpoint-fix её легализует
    checkpoint_save(); // EN: a clean file again | RU: снова чистый файл
    test_edit_line(path, "count", "count = 5");
    tcheck(checkpoint_load(path, &in, err, sizeof err) == -1,
           "checkpoint: hand edit without --checkpoint-fix rejected");
    tcheck(checkpoint_fix(path, &in, err, sizeof err) == 0,
           "checkpoint: --checkpoint-fix accepts the hand edit");
    checkpoint_free(&in);
    tcheck(checkpoint_load(path, &in, err, sizeof err) == 0 && in.n_targets == 2 &&
           in.targets[0].count == 5 && (in.targets[0].flags & 2),
           "checkpoint: the edited count survives fix and reload");
    checkpoint_free(&in);
    checkpoint_save(); // EN: restore the original state for the next tests | RU: возвращаем исходное состояние для следующих тестов
    // EN: CRLF line endings and a UTF-8 BOM are tolerated: hashing ignores CR bytes
    // RU: концы строк CRLF и UTF-8 BOM допускаются: хеширование игнорирует CR-байты
    {
        f = fopen(path, "rb");
        len = f ? fread(buf, 1, sizeof buf, f) : 0;
        if (f) fclose(f);
        f = fopen(path, "wb");
        if (f) {
            static uint8_t crlf[1048576];
            size_t o = 0;
            crlf[o++] = 0xEF; crlf[o++] = 0xBB; crlf[o++] = 0xBF;
            for (size_t k = 0; k < len; k++) {
                if (buf[k] == '\n') crlf[o++] = '\r';
                crlf[o++] = buf[k];
            }
            fwrite(crlf, 1, o, f);
            fclose(f);
        }
    }
    tcheck(checkpoint_load(path, &in, err, sizeof err) == 0, "checkpoint: CRLF and BOM are tolerated");
    checkpoint_free(&in);
    // EN: a binary file (any foreign format) is rejected with the same message
    // RU: бинарный файл (любой чужой формат) отвергается с тем же сообщением
    {
        f = fopen(path, "wb");
        if (f) {
            uint8_t junk[64];
            memcpy(junk, "SVANCKP\0", 8);
            memset(junk + 8, 0xAB, 56);
            fwrite(junk, 1, sizeof junk, f);
            fclose(f);
        }
    }
    tcheck(checkpoint_load(path, &in, err, sizeof err) == -1, "checkpoint: binary file rejected as foreign");
    tcheck(strstr(err, "1.0.x") != NULL,
           "checkpoint: the 1.0.x binary format is named in the error");
    // EN: hand-built minimal files: the pairing of pattern and per-pattern hits lines. The checksum
    // EN: is the last significant line and covers every line before it.
    // RU: собранные вручную минимальные файлы: пары строк шаблон/хиты. Контрольная сумма — последняя
    // RU: значащая строка и накрывает все строки до себя.
    {
        char keyhex[65], sumhex[65];
        hexs(k1, 32, keyhex);
        char body[2048], full[2560];
        size_t bo, fo;
        uint8_t d[32];
        // EN: the trailing suffix_hits may be omitted: the last pattern keeps zero
        // RU: хвостовую suffix_hits можно опустить: у последнего шаблона остаётся ноль
        bo = (size_t)snprintf(body, sizeof body,
                              "format = gramvanity-checkpoint\n"
                              "version = 1\n"
                              "mode = bip39-12\n"
                              "next = 10\n"
                              "key = %s\n"
                              "[target]\n"
                              "name = t1\n"
                              "suffix = AAA\n"
                              "suffix = BBB\n"
                              "suffix_hits = 7\n",
                              keyhex);
        sha256((const uint8_t *)body, bo, d);
        hexs(d, 32, sumhex);
        fo = (size_t)snprintf(full, sizeof full, "%schecksum = %s\n", body, sumhex);
        f = fopen(path, "wb");
        if (f) { fwrite(full, 1, fo, f); fclose(f); }
        tcheck(checkpoint_load(path, &in, err, sizeof err) == 0 && in.n_targets == 1 &&
               in.targets[0].n_suffix == 2 && in.targets[0].suf_hits[0] == 7 &&
               in.targets[0].suf_hits[1] == 0,
               "checkpoint: a missing trailing suffix_hits defaults to zero");
        checkpoint_free(&in);
        // EN: more hits lines than pattern lines -> rejected
        // RU: строк хитов больше, чем строк шаблонов -> отвергается
        bo = (size_t)snprintf(body, sizeof body,
                              "format = gramvanity-checkpoint\n"
                              "version = 1\n"
                              "mode = bip39-12\n"
                              "next = 10\n"
                              "key = %s\n"
                              "[target]\n"
                              "name = t1\n"
                              "suffix = AAA\n"
                              "suffix_hits = 7\n"
                              "suffix_hits = 8\n",
                              keyhex);
        sha256((const uint8_t *)body, bo, d);
        hexs(d, 32, sumhex);
        fo = (size_t)snprintf(full, sizeof full, "%schecksum = %s\n", body, sumhex);
        f = fopen(path, "wb");
        if (f) { fwrite(full, 1, fo, f); fclose(f); }
        tcheck(checkpoint_load(path, &in, err, sizeof err) == -1,
               "checkpoint: extra suffix_hits without a pattern rejected");
    }
    // EN: quoting: spaces, quotes, '#' and Cyrillic survive the file byte-exact; the writer quotes
    // EN: exactly the values that need it. Patterns keep their restricted charset, so the tricky
    // EN: values live in the label and the hit directory.
    // RU: кавычки: пробелы, кавычки, '#' и кириллица переживают запись байт-в-байт; писатель берёт
    // RU: в кавычки ровно те значения, которым это нужно. Шаблоны держат свой ограниченный алфавит,
    // RU: поэтому каверзные значения живут в метке и каталоге хитов.
    n_targets = 0;
    Target *tq = new_target();
    snprintf(tq->name, sizeof tq->name, "Q1");
    snprintf(tq->given_name, sizeof tq->given_name, "Q1");
    snprintf(tq->label, sizeof tq->label, "%s", "\xD0\x9F\xD0\xB0\xD1\x88\xD0\xB0 #1 \"x\"");
    tq->name_given = 1;
    tq->has_suffix = 1;
    strlist_add(&tq->suffix, "[0-9]", 5);
    strlist_add(&tq->suffix, "AB-", 3);
    tq->ignore_case = 1;
    tq->match_or = 1;
    snprintf(tq->out_dir, sizeof tq->out_dir, "%s%cresults%cout with space", root_dir, PATH_SEP, PATH_SEP);
    target_compile(tq);
    remove(path);
    tcheck(checkpoint_save() == 0, "checkpoint: saved with tricky strings");
    {
        static char fbuf[524288];
        f = fopen(path, "rb");
        size_t flen = f ? fread(fbuf, 1, sizeof fbuf - 1, f) : 0;
        if (f) fclose(f);
        fbuf[flen] = 0;
        tcheck(strstr(fbuf, "\"\xD0\x9F\xD0\xB0\xD1\x88\xD0\xB0 #1 \\\"x\\\"\"") != NULL &&
               strstr(fbuf, "out with space\"") != NULL && strstr(fbuf, "= [0-9]\n") != NULL,
               "checkpoint: values are quoted exactly when needed");
    }
    tcheck(checkpoint_load(path, &in, err, sizeof err) == 0 && in.n_targets == 1 &&
           !strcmp(in.targets[0].label, "\xD0\x9F\xD0\xB0\xD1\x88\xD0\xB0 #1 \"x\"") &&
           in.targets[0].n_suffix == 2 &&
           !strcmp(in.targets[0].suffix[0], "[0-9]") &&
           !strcmp(in.targets[0].suffix[1], "AB-") &&
           !strcmp(in.targets[0].out, tq->out_dir) &&
           (in.targets[0].flags & 1) && (in.targets[0].flags & 4),
           "checkpoint: tricky strings survive the roundtrip");
    checkpoint_free(&in);
    // EN: hundreds of patterns: no fixed count and no fixed-size checkpoint buffer
    // RU: сотни шаблонов: нет фиксированного числа и буфера checkpoint фиксированного размера
    n_targets = 0;
    Target *tmany = new_target();
    snprintf(tmany->name, sizeof tmany->name, "many");
    tmany->has_suffix = 1;
    for (int k = 0; k < 700; k++) strlist_add(&tmany->suffix, "[A-Z0-9_-]", strlen("[A-Z0-9_-]"));
    target_compile(tmany);
    remove(path);
    tcheck(checkpoint_save() == 0, "checkpoint: saved with 700 patterns");
    tcheck(checkpoint_load(path, &in, err, sizeof err) == 0 && in.n_targets == 1 && in.targets[0].n_suffix == 700,
           "checkpoint: 700 patterns survive the roundtrip");
    checkpoint_free(&in);
    remove(path);
    // EN: hundreds of targets: the list grows on demand
    // RU: сотни целей: список растёт по необходимости
    n_targets = 0;
    for (int k = 0; k < 300; k++) {
        Target *tk = new_target();
        snprintf(tk->name, sizeof tk->name, "t%d", k + 1);
        tk->has_suffix = 1;
        char pat[16];
        snprintf(pat, sizeof pat, "N%d", k);
        strlist_add(&tk->suffix, pat, strlen(pat));
        target_compile(tk);
    }
    remove(path);
    tcheck(checkpoint_save() == 0, "checkpoint: saved with 300 targets");
    tcheck(checkpoint_load(path, &in, err, sizeof err) == 0 && in.n_targets == 300 &&
           !strcmp(in.targets[299].name, "t300") && in.targets[299].n_suffix == 1 &&
           !strcmp(in.targets[299].suffix[0], "N299"),
           "checkpoint: 300 targets survive the roundtrip");
    checkpoint_free(&in);
    remove(path);
    // EN: 5c. --checkpoint-merge: done targets dropped, same targets combine by max, a reused name
    // EN: with other patterns is renamed; the output is a new job (fresh key, position from zero,
    // EN: no job_dir and no per-target out lines)
    // RU: 5c. --checkpoint-merge: выполненные цели отбрасываются, одинаковые цели склеиваются по
    // RU: максимуму, повторное имя с другими шаблонами переименовывается; результат — новое задание
    // RU: (свежий ключ, позиция с нуля, без job_dir и без строк out у целей)
    {
        char keyhex1[65], keyhex2[65];
        hexs(k1, 32, keyhex1);
        hexs(k2, 32, keyhex2);
        char body[4096];
        char pa[4096], pb[4096], pb2[4096], pc[4096], pd[4096], pe[4096], pf[4096], outp[4096], out2[4096], out3[4096];
        snprintf(pa, sizeof pa, "%s%cmerge-a.checkpoint", job_dir, PATH_SEP);
        snprintf(pb, sizeof pb, "%s%cmerge-b.checkpoint", job_dir, PATH_SEP);
        snprintf(pb2, sizeof pb2, "%s%cmerge-b2.checkpoint", job_dir, PATH_SEP);
        snprintf(pc, sizeof pc, "%s%cmerge-c.checkpoint", job_dir, PATH_SEP);
        snprintf(pd, sizeof pd, "%s%cmerge-d.checkpoint", job_dir, PATH_SEP);
        snprintf(pe, sizeof pe, "%s%cmerge-e.checkpoint", job_dir, PATH_SEP);
        snprintf(pf, sizeof pf, "%s%cmerge-f.checkpoint", job_dir, PATH_SEP);
        snprintf(outp, sizeof outp, "%s%cmerge-out.checkpoint", job_dir, PATH_SEP);
        snprintf(out2, sizeof out2, "%s%cmerge-out2.checkpoint", job_dir, PATH_SEP);
        snprintf(out3, sizeof out3, "%s%cmerge-out3.checkpoint", job_dir, PATH_SEP);
        // EN: A: t1 done (hits >= count), t2 partial, t3 unlimited, t4 partial --all-patterns,
        // EN: t5 done --all-patterns | RU: A: t1 выполнена, t2 частичная, t3 без лимита,
        // EN: t4 частичная --all-patterns, t5 выполненная --all-patterns
        size_t bl = (size_t)snprintf(body, sizeof body,
                                     "format = gramvanity-checkpoint\n"
                                     "version = 1\n"
                                     "mode = bip39-12\n"
                                     "next = 100\n"
                                     "key = %s\n"
                                     "[target]\n"
                                     "name = t1\n"
                                     "count = 1\n"
                                     "hits = 1\n"
                                     "suffix = AAA\n"
                                     "suffix_hits = 1\n"
                                     "[target]\n"
                                     "name = t2\n"
                                     "count = 5\n"
                                     "hits = 2\n"
                                     "suffix = BBB\n"
                                     "suffix_hits = 2\n"
                                     "[target]\n"
                                     "name = t3\n"
                                     "prefix = MOON\n"
                                     "[target]\n"
                                     "name = t4\n"
                                     "count = 2\n"
                                     "hits = 3\n"
                                     "all_patterns = yes\n"
                                     "suffix = XXX\n"
                                     "suffix_hits = 2\n"
                                     "suffix = YYY\n"
                                     "suffix_hits = 1\n"
                                     "[target]\n"
                                     "name = t5\n"
                                     "count = 1\n"
                                     "hits = 1\n"
                                     "all_patterns = yes\n"
                                     "suffix = ZZZ\n"
                                     "suffix_hits = 1\n",
                                     keyhex1);
        test_write_cp(pa, body, bl);
        // EN: B: the same t2 (combines by max) and the same t3 (combines); B2: another t2 with
        // EN: different patterns (renamed on cross-file merge)
        // RU: B: та же t2 (склеится по максимуму) и тот же t3 (склеится); B2: другая t2 с иными
        // RU: шаблонами (получит новое имя при межфайловом слиянии)
        bl = (size_t)snprintf(body, sizeof body,
                              "format = gramvanity-checkpoint\n"
                              "version = 1\n"
                              "mode = bip39-12\n"
                              "next = 200\n"
                              "key = %s\n"
                              "[target]\n"
                              "name = t2\n"
                              "count = 3\n"
                              "suffix = BBB\n"
                              "[target]\n"
                              "name = t3\n"
                              "prefix = MOON\n",
                              keyhex2);
        test_write_cp(pb, body, bl);
        bl = (size_t)snprintf(body, sizeof body,
                              "format = gramvanity-checkpoint\n"
                              "version = 1\n"
                              "mode = bip39-12\n"
                              "next = 10\n"
                              "key = %s\n"
                              "[target]\n"
                              "name = t2\n"
                              "suffix = CCC\n",
                              keyhex2);
        test_write_cp(pb2, body, bl);
        // EN: C: a mode mismatch must fail the merge | RU: C: несовпадение режима ломает слияние
        bl = (size_t)snprintf(body, sizeof body,
                              "format = gramvanity-checkpoint\n"
                              "version = 1\n"
                              "mode = bip39-24\n"
                              "next = 5\n"
                              "key = %s\n"
                              "[target]\n"
                              "name = x\n"
                              "suffix = QQQ\n",
                              keyhex1);
        test_write_cp(pc, body, bl);
        // EN: D: every target done -> nothing to merge | RU: D: все цели выполнены -> нечего собирать
        bl = (size_t)snprintf(body, sizeof body,
                              "format = gramvanity-checkpoint\n"
                              "version = 1\n"
                              "mode = bip39-12\n"
                              "next = 5\n"
                              "key = %s\n"
                              "[target]\n"
                              "name = done1\n"
                              "count = 2\n"
                              "hits = 2\n"
                              "suffix = QQQ\n"
                              "suffix_hits = 2\n",
                              keyhex2);
        test_write_cp(pd, body, bl);

        struct Checkpoint mo = {0};
        int dropped = 0, renamed = 0;
        const char *ins3[3] = {pa, pb, pb2};
        tcheck(checkpoint_merge(ins3, 3, outp, &mo, &dropped, &renamed, err, sizeof err) == 0,
               "checkpoint-merge: checkpoints merged");
        tcheck(mo.n_targets == 4 && dropped == 2 && renamed == 1,
               "checkpoint-merge: done dropped, duplicate combined, collision renamed");
        checkpoint_free(&mo);
        struct Checkpoint rl = {0};
        int rl_ok = (checkpoint_load(outp, &rl, err, sizeof err) == 0 && rl.n_targets == 4 && rl.targets != NULL && rl.mode == BIP12);
        tcheck(rl_ok, "checkpoint-merge: output reloads with a valid checksum");
        if (rl_ok) {
            tcheck(!strcmp(rl.targets[0].name, "t2") && (rl.targets[0].flags & 2) &&
                   rl.targets[0].count == 5 && rl.targets[0].hits == 2 &&
                   rl.targets[0].n_suffix == 1 && !strcmp(rl.targets[0].suffix[0], "BBB") &&
                   rl.targets[0].suf_hits && rl.targets[0].suf_hits[0] == 2,
                   "checkpoint-merge: the same target combines by max (unlimited would win)");
            tcheck(!strcmp(rl.targets[1].name, "t3") && !(rl.targets[1].flags & 2) &&
                   rl.targets[1].n_prefix == 1 && !strcmp(rl.targets[1].prefix[0], "MOON"),
                   "checkpoint-merge: an unlimited target is kept");
            tcheck(!strcmp(rl.targets[2].name, "t4") && (rl.targets[2].flags & 8) &&
                   rl.targets[2].count == 2 && rl.targets[2].n_suffix == 2 &&
                   rl.targets[2].suf_hits && rl.targets[2].suf_hits[0] == 2 && rl.targets[2].suf_hits[1] == 1,
                   "checkpoint-merge: a partial --all-patterns target keeps its per-pattern hits");
            tcheck(!strcmp(rl.targets[3].name, "t2-2") && rl.targets[3].n_suffix == 1 &&
                   !strcmp(rl.targets[3].suffix[0], "CCC"),
                   "checkpoint-merge: a reused name with other patterns is renamed");
            tcheck(rl.start == 0 && rl.next == 0 && rl.s1_next == 0 && rl.end == 0 && rl.done == 0 &&
                   rl.unique_hits == 0 && rl.verified == 0,
                   "checkpoint-merge: position and job counters restart from zero");
            tcheck(memcmp(rl.key, k1, 32) != 0 && memcmp(rl.key, k2, 32) != 0,
                   "checkpoint-merge: the output gets a fresh search key");
            int clean = rl.job_dir[0] == 0;
            for (uint32_t k = 0; k < rl.n_targets; k++) clean = clean && rl.targets[k].out[0] == 0;
            tcheck(clean, "checkpoint-merge: job_dir and per-target out lines are omitted");
        }
        checkpoint_free(&rl);
        const char *badmode[2] = {pa, pc};
        tcheck(checkpoint_merge(badmode, 2, out2, &mo, &dropped, &renamed, err, sizeof err) == -1,
               "checkpoint-merge: a mode mismatch is rejected");
        const char *again2[2] = {pa, pb};
        tcheck(checkpoint_merge(again2, 2, outp, &mo, &dropped, &renamed, err, sizeof err) == -1,
               "checkpoint-merge: an existing output file is refused");
        const char *alldone[1] = {pd};
        tcheck(checkpoint_merge(alldone, 1, out2, &mo, &dropped, &renamed, err, sizeof err) == -1,
               "checkpoint-merge: an all-done input is refused");
        const char *single[1] = {pb};
        tcheck(checkpoint_merge(single, 1, out2, &mo, &dropped, &renamed, err, sizeof err) == 0 &&
               mo.n_targets == 2 && mo.targets != NULL && !strcmp(mo.targets[1].name, "t3"),
               "checkpoint-merge: a single input merges too");
        checkpoint_free(&mo);
        // EN: regression: a name of 62+ characters used to make the -2, -3... renaming truncate the
        // EN: candidate back to the original name, always look taken, and loop forever; the base is
        // EN: truncated instead now
        // RU: регрессия: имя из 62+ символов раньше заставляло переименование -2, -3... обрезать
        // RU: кандидата обратно в исходное имя, всегда считать его занятым и зациклиться; теперь
        // RU: обрезается база
        char longname[MAX_TARGET_NAME];
        memset(longname, 'a', sizeof longname - 1);
        longname[sizeof longname - 1] = 0;
        bl = (size_t)snprintf(body, sizeof body,
                              "format = gramvanity-checkpoint\n"
                              "version = 1\n"
                              "mode = bip39-12\n"
                              "next = 5\n"
                              "key = %s\n"
                              "[target]\n"
                              "name = %s\n"
                              "suffix = QQQ\n",
                              keyhex1, longname);
        test_write_cp(pe, body, bl);
        bl = (size_t)snprintf(body, sizeof body,
                              "format = gramvanity-checkpoint\n"
                              "version = 1\n"
                              "mode = bip39-12\n"
                              "next = 5\n"
                              "key = %s\n"
                              "[target]\n"
                              "name = %s\n"
                              "suffix = RRR\n",
                              keyhex2, longname);
        test_write_cp(pf, body, bl);
        char expect[MAX_TARGET_NAME];
        memset(expect, 'a', MAX_TARGET_NAME - 12);
        snprintf(expect + MAX_TARGET_NAME - 12, sizeof expect - (MAX_TARGET_NAME - 12), "-2");
        const char *longpair[2] = {pe, pf};
        tcheck(checkpoint_merge(longpair, 2, out3, &mo, &dropped, &renamed, err, sizeof err) == 0 &&
               mo.n_targets == 2 && renamed == 1,
               "checkpoint-merge: a 63-character name is renamed without looping");
        checkpoint_free(&mo);
        tcheck(checkpoint_load(out3, &rl, err, sizeof err) == 0 && rl.n_targets == 2 && rl.targets != NULL &&
               !strcmp(rl.targets[0].name, longname) && !strcmp(rl.targets[1].name, expect) &&
               rl.targets[1].n_suffix == 1 && !strcmp(rl.targets[1].suffix[0], "RRR"),
               "checkpoint-merge: the long name is renamed by truncating the base");
        checkpoint_free(&rl);
        remove(pa);
        remove(pb);
        remove(pb2);
        remove(pc);
        remove(pd);
        remove(pe);
        remove(pf);
        remove(outp);
        remove(out2);
        remove(out3);
    }
    // EN: 6. target matching: alternatives inside a group, AND between groups
    // RU: 6. совпадение целей: альтернативы внутри группы, AND между группами
    n_targets = 0;
    Target *t = new_target();
    snprintf(t->name, sizeof t->name, "T");
    t->has_suffix = 1;
    strlist_add(&t->suffix, "ZZZZZ", 5);
    strlist_add(&t->suffix, "[0-9]", 5);
    target_compile(t);
    char addr[49];
    memset(addr, 'A', 48);
    addr[48] = 0;
    strcpy(addr + 47, "7");
    tcheck(target_matches(t, addr), "targets: second suffix alternative matches");
    strcpy(addr + 43, "ZZZZZ");
    tcheck(target_matches(t, addr), "targets: first suffix alternative matches");
    strcpy(addr + 43, "QQQQQ");
    addr[47] = 'X';
    tcheck(!target_matches(t, addr), "targets: no suffix matches");
    n_targets = 0;
    t = new_target();
    snprintf(t->name, sizeof t->name, "AND");
    t->has_prefix = t->has_suffix = 1;
    strlist_add(&t->prefix, "QQ", 2);
    strlist_add(&t->suffix, "7", 1);
    target_compile(t);
    memset(addr, 'A', 48);
    strcpy(addr + 2, "QQ");
    addr[47] = '7';
    tcheck(target_matches(t, addr), "targets: prefix AND suffix match");
    addr[47] = '8';
    tcheck(!target_matches(t, addr), "targets: prefix without suffix does not match");
    addr[47] = '7';
    memset(addr + 2, 'A', 2);
    tcheck(!target_matches(t, addr), "targets: suffix without prefix does not match");
    addr[0] = 'Q'; addr[1] = 'Q'; addr[2] = 'A'; addr[3] = 'A';
    tcheck(!target_matches(t, addr), "targets: prefix does not match the UQ/EQ form tag itself");
    // EN: --match or: one group (prefix or suffix) suffices
    // RU: --match or: достаточно одной группы (префикса или окончания)
    n_targets = 0;
    t = new_target();
    snprintf(t->name, sizeof t->name, "ORMODE");
    t->has_prefix = t->has_suffix = 1;
    t->match_or = 1;
    strlist_add(&t->prefix, "AA", 2);
    strlist_add(&t->suffix, "7", 1);
    target_compile(t);
    double p_or = target_probability(t);
    t->match_or = 0;
    double p_and = target_probability(t);
    t->match_or = 1;
    tcheck(p_or > p_and && p_or < 1, "stats: --match or has a higher hit probability than AND");
    memset(addr, 'A', 48);
    strcpy(addr + 2, "AA");
    addr[47] = '7';
    tcheck(target_matches(t, addr), "targets: --match or matches prefix and suffix");
    addr[47] = '8';
    tcheck(target_matches(t, addr), "targets: --match or matches the prefix alone");
    addr[47] = '7';
    memset(addr + 2, 'A', 2);
    tcheck(target_matches(t, addr), "targets: --match or matches the suffix alone");
    addr[47] = '8';
    strcpy(addr + 2, "QQ");
    tcheck(!target_matches(t, addr), "targets: --match or still needs one group to match");
    // EN: prefix position zero has four possible values; dead prefixes have infinite expectation
    // RU: первая позиция префикса имеет четыре возможных значения; ожидание мёртвого префикса бесконечно
    static const char *const live_pre[] = {"A", "B", "C", "D", "[A-D]x"};
    static const char *const dead_pre[] = {"1", "_", "Q", "a", "[0-9]"};
    for (int k = 0; k < 5; k++) {
        n_targets = 0;
        t = new_target();
        t->has_prefix = 1;
        strlist_add(&t->prefix, live_pre[k], strlen(live_pre[k]));
        target_compile(t);
        tcheck(pattern_possible(&t->pre[0]), "stats: A-D prefix is possible");
        n_targets = 0;
        t = new_target();
        t->has_prefix = 1;
        strlist_add(&t->prefix, dead_pre[k], strlen(dead_pre[k]));
        target_compile(t);
        tcheck(!pattern_possible(&t->pre[0]), "stats: prefix outside A-D is impossible");
    }
    n_targets = 0;
    t = new_target();
    t->has_prefix = 1;
    t->ignore_case = 1;
    strlist_add(&t->prefix, "[a-d]x", 6);
    target_compile(t);
    tcheck(pattern_possible(&t->pre[0]), "stats: ignore-case makes a-d possible");
    struct { const char *s; double e; } exp_tests[] = {{"A", 4}, {"AB", 256}, {"B234", 1048576}};
    for (int k = 0; k < 3; k++) {
        n_targets = 0;
        t = new_target();
        t->has_prefix = 1;
        strlist_add(&t->prefix, exp_tests[k].s, strlen(exp_tests[k].s));
        target_compile(t);
        tcheck(target_expected(t) == exp_tests[k].e, "stats: corrected prefix expectation");
    }
    n_targets = 0;
    t = new_target();
    t->has_prefix = t->has_suffix = 1;
    strlist_add(&t->prefix, "1234", 4);
    strlist_add(&t->suffix, "ZZZ", 3);
    target_compile(t);
    tcheck(target_expected(t) > 1e300, "stats: impossible AND has infinite expectation");
    t->match_or = 1;
    tcheck(target_expected(t) == 262144, "stats: OR ignores an impossible prefix");
    n_targets = 0;
    t = new_target();
    t->has_suffix = 1;
    strlist_add(&t->suffix, "ZZZ", 3);
    target_compile(t);
    tcheck(target_expected(t) == 262144, "stats: suffix expectation is unchanged");
    // EN: the global --match default applies where the target has no own --match
    // RU: глобальное значение --match действует там, где у цели нет своего --match
    n_targets = 0;
    opt.match_or = 1;
    Target *gm1 = new_target(); // EN: no own --match: takes the global default
                                // RU: своего --match нет: берёт глобальное значение
    gm1->has_suffix = 1;
    strlist_add(&gm1->suffix, "X", 1);
    Target *gm2 = new_target();
    gm2->match_given = 1; // EN: own --match and overrides the global or
                          // RU: свой --match, перекрывает глобальный or
    gm2->match_or = 0;
    gm2->has_suffix = 1;
    strlist_add(&gm2->suffix, "X", 1);
    targets_prepare();
    tcheck(gm1->match_or == 1 && gm2->match_or == 0, "targets: global --match default, per-target override");
    opt.match_or = 0;
    n_targets = 0;
    // EN: --ignore-case is applied when the target is compiled
    // RU: --ignore-case применяется при компиляции цели
    n_targets = 0;
    t = new_target();
    snprintf(t->name, sizeof t->name, "CASE");
    t->has_prefix = 1;
    t->ignore_case = 1;
    strlist_add(&t->prefix, "ab", 2);
    target_compile(t);
    memset(addr, 'A', 48);
    addr[2] = 'A'; addr[3] = 'B';
    tcheck(target_matches(t, addr), "targets: ignore-case applies to the target patterns");
    // EN: the all-targets bitset matcher must agree with the per-target scan on every address: a fixed
    // EN: LCG generates addresses over the full base64url alphabet against hundreds of mixed targets
    // RU: битсет-матчер всех целей обязан совпадать с перебором целей на каждом адресе: фиксированный
    // RU: LCG генерирует адреса по всему алфавиту base64url против сотен смешанных целей
    {
        static const char *const PRE[] = {"AA", "U[0-9]", "_[Pp]a", "AB[C-F]", "Z"};
        static const char *const SUF[] = {"ZZZZZ", "[0-9]", "_[Pp]auper", "7", "[a-m][n-z]A", "TELEGRAM", "_PASHA"};
        static const char ALPHA[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        // EN: reset the table first: without this the one-target leftovers of the tests above
        // EN: stay in front, n_targets grows to 301 against the 300-byte m1/m2 buffers below,
        // EN: the fast path overruns them for the 301st target, and GRAMVANITY_MATCHER_CHECK=1
        // EN: (a 301-byte memcmp) dies on a stale bit.
        // RU: сначала сбрасываем таблицу: без этого впереди остаются цели предыдущих тестов,
        // RU: n_targets доходит до 301 против 300-байтных буферов m1/m2 ниже, быстрый путь
        // RU: пишет за их границу для 301-й цели, а GRAMVANITY_MATCHER_CHECK=1 (memcmp на
        // RU: 301 байт) падает на устаревшем бите.
        n_targets = 0;
        for (int k = 0; k < 300; k++) {
            Target *t = new_target();
            snprintf(t->name, sizeof t->name, "M%d", k);
            if (k % 3 != 2 || k % 4 == 3) { // EN: keep at least one pattern per target | RU: у каждой цели остаётся хотя бы один шаблон
                t->has_prefix = 1;
                const char *s = PRE[k % 5];
                strlist_add(&t->prefix, s, strlen(s));
            }
            if (k % 4 != 3) {
                t->has_suffix = 1;
                const char *s = SUF[k % 7];
                strlist_add(&t->suffix, s, strlen(s));
            }
            t->match_or = k % 7 == 0;
            t->ignore_case = k % 11 == 0;
            target_compile(t);
        }
        targets_match_build();
        uint64_t rng = 0x9E3779B97F4A7C15ull;
        int mism = 0;
        uint8_t m1[300], m2[300];
        for (int it = 0; it < 8000 && !mism; it++) {
            char a[49];
            for (int j = 0; j < 48; j++) {
                rng = rng * 6364136223846793005ull + 1442695040888963407ull;
                a[j] = ALPHA[(rng >> 56) & 63];
            }
            a[48] = 0;
            memset(m1, 0, sizeof m1);
            int any1 = targets_match_all(a, m1);
            memset(m2, 0, sizeof m2);
            int any2 = 0;
            for (int i = 0; i < n_targets; i++)
                if (target_matches(&targets[i], a)) { m2[i] = 1; any2 = 1; }
            if (any1 != any2 || memcmp(m1, m2, sizeof m1)) mism = 1;
        }
        tcheck(!mism, "matcher: bitset NFA agrees with the per-target scan on 8000 addresses x 300 targets");
        n_targets = 0;
        targets_match_build();
    }
    // EN: 7. target names: unnamed targets become t1, t2, ...; duplicates get a numeric suffix
    // RU: 7. имена целей: безымянные становятся t1, t2, ...; дубликаты получают числовой суффикс
    n_targets = 0;
    Target *n1 = new_target();
    snprintf(n1->given_name, sizeof n1->given_name, "A");
    snprintf(n1->label, sizeof n1->label, "A");
    n1->name_given = 1;
    Target *n2 = new_target();
    Target *n3 = new_target();
    snprintf(n3->given_name, sizeof n3->given_name, "A");
    snprintf(n3->label, sizeof n3->label, "A");
    n3->name_given = 1;
    target_names_resolve();
    tcheck(!strcmp(n1->name, "A") && !strcmp(n2->name, "t1") && !strcmp(n3->name, "A2"),
           "targets: names are resolved and deduplicated");
    char cyr_label[MAX_TARGET_LABEL], cyr_slug[MAX_TARGET_NAME];
    target_label_normalize("\xD0\x9F\xD0\xB0\xD1\x88\xD0\xB0", cyr_label, sizeof cyr_label);
    target_slug(cyr_label, cyr_slug, sizeof cyr_slug);
    tcheck(!strcmp(cyr_slug, "Pasha"), "targets: Cyrillic labels transliterate to a safe id");
    char cp1251_label[MAX_TARGET_LABEL];
    target_label_normalize("\xCF\xE0\xF8\xE0", cp1251_label, sizeof cp1251_label);
    tcheck(!strcmp(cp1251_label, cyr_label), "targets: CP1251 labels are normalized to UTF-8");
    // EN: 8. progress odds: a target that reached its --count no longer counts toward "expected"
    // RU: 8. оценка прогресса: цель, набравшая свой --count, больше не входит в "ожидаемое"
    n_targets = 0;
    Target *sa = new_target();
    sa->count_given = 1;
    sa->count = 1;
    sa->has_suffix = 1;
    strlist_add(&sa->suffix, "7", 1);
    target_compile(sa);
    Target *sb = new_target();
    sb->has_suffix = 1;
    strlist_add(&sb->suffix, "Q", 1);
    target_compile(sb);
    int stats_active = 0;
    double stats_both = expected_tries_remaining(&stats_active);
    sa->hits = 1; // EN: A reached --count 1 | RU: A достигла --count 1
    double stats_one = expected_tries_remaining(&stats_active);
    tcheck(stats_active == 1 && stats_both > 0 && stats_one > stats_both * 1.5,
           "stats: a finished target is dropped from the expected tries");
    // EN: 9. --all-patterns: per-pattern hit counts and the done/fill rules
    // RU: 9. --all-patterns: счётчики хитов по шаблонам и правила done/fill
    n_targets = 0;
    Target *ap = new_target();
    snprintf(ap->name, sizeof ap->name, "AP");
    ap->count_given = 1;
    ap->count = 1;
    ap->all_patterns = 1;
    ap->has_suffix = 1;
    strlist_add(&ap->suffix, "ZZZZZ", 5);
    strlist_add(&ap->suffix, "[0-9]", 5);
    target_compile(ap);
    char ap_addr[49];
    memset(ap_addr, 'A', 48);
    ap_addr[48] = 0;
    strcpy(ap_addr + 47, "7"); // EN: matches the numeric alternative only
                               // RU: совпадает только с числовой альтернативой
    mutex_lock(&stat_lock);
    int fills7 = target_fills_pattern_locked(ap, ap_addr);
    target_count_pattern_hits_locked(ap, ap_addr);
    int refills7 = target_fills_pattern_locked(ap, ap_addr);
    strcpy(ap_addr + 43, "ZZZZZ"); // EN: matches the ZZZZZ alternative only
                                   // RU: совпадает только с альтернативой ZZZZZ
    int fillsZ = target_fills_pattern_locked(ap, ap_addr);
    int done_one = target_done_locked(ap);
    target_count_pattern_hits_locked(ap, ap_addr);
    int done_both = target_done_locked(ap);
    mutex_unlock(&stat_lock);
    tcheck(fills7 && !refills7 && fillsZ && !done_one && done_both,
           "all-patterns: a hit fills only its own variant; the target is done when all are full");
    // EN: one address that matches two variants counts for both of them
    // RU: один адрес, совпавший с двумя вариантами, засчитывается обоим
    n_targets = 0;
    Target *ap2 = new_target();
    snprintf(ap2->name, sizeof ap2->name, "AP2");
    ap2->count_given = 1;
    ap2->count = 1;
    ap2->all_patterns = 1;
    ap2->has_suffix = 1;
    strlist_add(&ap2->suffix, "7", 1);
    strlist_add(&ap2->suffix, "[0-9]", 5);
    target_compile(ap2);
    memset(ap_addr, 'A', 48);
    ap_addr[47] = '7'; // EN: matches both alternatives at once | RU: совпадает сразу с обеими альтернативами
    mutex_lock(&stat_lock);
    target_count_pattern_hits_locked(ap2, ap_addr);
    int done_overlap = target_done_locked(ap2);
    mutex_unlock(&stat_lock);
    tcheck(done_overlap, "all-patterns: one address matching two variants finishes both");
    // EN: without the flag the target-level count is unchanged
    // RU: без флага счётчик уровня цели не меняется
    ap2->all_patterns = 0;
    ap2->suf_hits[0] = 0;
    ap2->suf_hits[1] = 0;
    ap2->hits = 1;
    mutex_lock(&stat_lock);
    int done_plain = target_done_locked(ap2);
    int fills_plain = target_fills_pattern_locked(ap2, ap_addr);
    mutex_unlock(&stat_lock);
    tcheck(done_plain && fills_plain,
           "all-patterns: without the flag the target-level --count still applies");
    // EN: unlimited count: never done, every matching hit is saved
    // RU: без ограничения: цель никогда не завершается, каждый подходящий хит сохраняется
    ap2->all_patterns = 1;
    ap2->count_given = 0;
    ap2->count = 0;
    ap2->hits = 5;
    mutex_lock(&stat_lock);
    int done_unlimited = target_done_locked(ap2);
    int fills_unlimited = target_fills_pattern_locked(ap2, ap_addr);
    mutex_unlock(&stat_lock);
    tcheck(!done_unlimited && fills_unlimited,
           "all-patterns: an unlimited target never finishes and saves every matching hit");
    // EN: 10. json builder: escaping, growth and a small document (status.json / run.lock shape)
    // RU: 10. сборщик JSON: экранирование, рост и небольшой документ (форма status.json / run.lock)
    {
        JsonBuf jb;
        jb_init(&jb);
        jb_string(&jb, "");
        tcheck(jb_ok(&jb) && !strcmp(jb_text(&jb), "\"\""), "json: an empty string is two quotes");
        jb_free(&jb);

        jb_init(&jb);
        jb_string(&jb, "plain text 123");
        tcheck(jb_ok(&jb) && !strcmp(jb_text(&jb), "\"plain text 123\""),
               "json: plain ASCII is copied verbatim");
        jb_free(&jb);

        jb_init(&jb);
        jb_string(&jb, "a\"b\\c\bd\fe\nf\rg\th");
        tcheck(jb_ok(&jb) && !strcmp(jb_text(&jb), "\"a\\\"b\\\\c\\bd\\fe\\nf\\rg\\th\""),
               "json: the six named escapes");
        jb_free(&jb);

        jb_init(&jb);
        jb_string(&jb, "\x01\x1f\x7f");
        tcheck(jb_ok(&jb) && !strcmp(jb_text(&jb), "\"\\u0001\\u001f\x7f\""),
               "json: control bytes become \\u00XX, DEL passes through");
        jb_free(&jb);

        // EN: UTF-8 passes through unchanged (П = D0 9F, ё = D1 91)
        // RU: UTF-8 проходит без изменений (П = D0 9F, ё = D1 91)
        jb_init(&jb);
        jb_string(&jb, "\xD0\x9F\xD1\x91");
        tcheck(jb_ok(&jb) && !strcmp(jb_text(&jb), "\"\xD0\x9F\xD1\x91\""),
               "json: UTF-8 bytes are not escaped");
        jb_free(&jb);

        jb_init(&jb);
        jb_printf(&jb, "{\"v\":%d,\"rate\":%.1f,\"n\":%llu,\"s\":",
                  1, 405123.4, (unsigned long long)1234567890123ULL);
        jb_string(&jb, "line1\nline2 \"q\" П");
        jb_printf(&jb, "}");
        tcheck(jb_ok(&jb) && !strcmp(jb_text(&jb),
               "{\"v\":1,\"rate\":405123.4,\"n\":1234567890123,\"s\":\"line1\\nline2 \\\"q\\\" П\"}"),
               "json: a small document with numbers and an escaped string");
        jb_free(&jb);

        // EN: 900 bytes of 'x' force several doublings of the initial 256-byte buffer
        // RU: 900 байт 'x' вызывают несколько удвоений стартового буфера в 256 байт
        char big[901];
        memset(big, 'x', sizeof big - 1);
        big[sizeof big - 1] = 0;
        jb_init(&jb);
        jb_string(&jb, big);
        const char *bt = jb_text(&jb);
        size_t bl = strlen(bt);
        int big_match = bl == 902 && bt[0] == '"' && bt[1] == 'x' && bt[900] == 'x' && bt[901] == '"';
        tcheck(jb_ok(&jb) && big_match, "json: the buffer grows past its initial size");
        jb_free(&jb);
    }
    // EN: 11. gpu lock helpers: lock filename vectors, ASCII paths, the owner metadata line and
    // EN: buffer boundaries (no real OpenCL device is touched: the boundary cases use a NULL
    // EN: device id and enumeration only lists devices; the uuid/pci selection itself needs a
    // EN: real device and belongs to the GPU suite)
    // RU: 11. помощники GPU-блокировки: векторы имени lock-файла, ASCII-пути, строка метаданных
    // RU: владельца и границы буферов (реальное устройство OpenCL не затрагивается: граничные
    // RU: случаи используют NULL-id устройства, а перечисление только перечисляет устройства;
    // RU: сам выбор uuid/pci требует реального устройства и относится к GPU-набору)
    {
        char fn[64];
        gpu_lock_filename("uuid:0123456789abcdef0123456789abcdef", fn, sizeof fn);
        tcheck(!strcmp(fn, "gpu-f7ec1b9eb998141ab4398491210a9bed.lock"),
               "gpulock: uuid key maps to its golden lock filename");
        gpu_lock_filename("pci:0000:01:00.0", fn, sizeof fn);
        tcheck(!strcmp(fn, "gpu-136240bec6153925515d492473760765.lock"),
               "gpulock: pci key maps to its golden lock filename");
        gpu_lock_filename("fallback:4098:16376574336:0:NVIDIA GeForce RTX 4070 Ti SUPER", fn, sizeof fn);
        tcheck(!strcmp(fn, "gpu-1495fe841d35fcfd20aa5161b0e79766.lock"),
               "gpulock: fallback key maps to its golden lock filename");

        tcheck(gpulock_path_ascii("D:/code/gramvanity/data/locks/gpu-aa.lock") &&
               gpulock_path_ascii("/tmp/locks") && gpulock_path_ascii("x"),
               "gpulock: plain ASCII paths are accepted");
        tcheck(!gpulock_path_ascii("") && !gpulock_path_ascii(NULL),
               "gpulock: empty and NULL paths are rejected");
        tcheck(!gpulock_path_ascii("D:/\xD0\x9F" "asha"),
               "gpulock: a UTF-8 (non-ASCII) path is rejected");
        tcheck(!gpulock_path_ascii("bad\xFF" "byte"),
               "gpulock: a path with a high byte is rejected");

        char line[256];
        tcheck(gpulock_metadata_line("{\"v\":1,\"pid\":123}", line, sizeof line) == 0 &&
               !strcmp(line, "{\"v\":1,\"pid\":123}"
                             "\t683e865bec7005db45bd38fe7b0a85c1d23351f00a422429427bb8a06b8c14bd\n"),
               "gpulock: the metadata line carries the checksum of the exact JSON bytes");

        // EN: read/verify roundtrip on a real file, then the unavailable cases: a broken
        // EN: checksum, no newline, no tab, an empty file. Byte 0 stays untouched.
        // RU: roundtrip чтения/проверки на реальном файле, затем недоступные случаи: битая
        // RU: сумма, без перевода строки, без таба, пустой файл. Байт 0 не трогается.
        char mpath[4096], meta[256];
        snprintf(mpath, sizeof mpath, "%s%cgpulock-meta-test", job_dir, PATH_SEP);
        snprintf(line, sizeof line, "{\"v\":1,\"pid\":123}"
                                     "\t683e865bec7005db45bd38fe7b0a85c1d23351f00a422429427bb8a06b8c14bd\n");
        FILE *f = fopen(mpath, "wb");
        if (f) {
            fputc(0, f); // EN: byte 0 is outside the locked range and never written
                         // RU: байт 0 вне блокируемого диапазона и никогда не пишется
            fwrite(line, 1, strlen(line), f);
            fclose(f);
        }
        tcheck(f && gpulock_read_metadata(mpath, meta, sizeof meta) == 1 &&
               !strcmp(meta, "{\"v\":1,\"pid\":123}"),
               "gpulock: a complete line with a valid checksum is accepted");
        // EN: corrupt the checksum in place (one hex digit)
        // RU: портим контрольную сумму на месте (одна hex-цифра)
        f = fopen(mpath, "r+b");
        if (f) {
            fseek(f, (long)(1 + strlen("{\"v\":1,\"pid\":123}") + 1 + 5), SEEK_SET);
            fputc('f', f); // EN: 'f' != the digest digit at that position | RU: 'f' != цифра суммы на этой позиции
            fclose(f);
        }
        tcheck(gpulock_read_metadata(mpath, meta, sizeof meta) == 0,
               "gpulock: a broken checksum is owner metadata unavailable");
        // EN: no newline: the writer was killed mid-write
        // RU: без перевода строки: писателя убили посреди записи
        f = fopen(mpath, "wb");
        if (f) {
            fwrite("\0{\"v\":1", 1, 7, f); // EN: byte 0 stays zero | RU: байт 0 остаётся нулевым
            fclose(f);
        }
        tcheck(gpulock_read_metadata(mpath, meta, sizeof meta) == 0,
               "gpulock: a partial line without a newline is unavailable");
        // EN: no tab: not our format
        // RU: без таба: не наш формат
        f = fopen(mpath, "wb");
        if (f) {
            fwrite("\0just some text\n", 1, 15, f);
            fclose(f);
        }
        tcheck(gpulock_read_metadata(mpath, meta, sizeof meta) == 0,
               "gpulock: a line without a tab is unavailable");
        // EN: empty file
        // RU: пустой файл
        f = fopen(mpath, "wb");
        if (f) fclose(f);
        tcheck(gpulock_read_metadata(mpath, meta, sizeof meta) == 0,
               "gpulock: an empty file is unavailable");
        tcheck(gpulock_read_metadata("no-such-file-gpulock-test", meta, sizeof meta) == 0,
               "gpulock: a missing file is unavailable");
        remove(mpath);
        // EN: buffer-boundary cases without a real device: a NULL device id makes the uuid and
        // EN: pci queries fail, so gpu_device_key falls through to the fallback form, whose
        // EN: small-cap rejection and exact fit are deterministic on every machine
        // RU: граничные случаи буфера без реального устройства: NULL-id устройства заставляет
        // RU: запросы uuid и pci завершиться ошибкой, и gpu_device_key уходит в fallback-форму,
        // RU: чьё отклонение при малом cap и точное помещение детерминированы на любой машине
        {
            GpuDeviceInfo fake;
            memset(&fake, 0, sizeof fake);
            snprintf(fake.name, sizeof fake.name, "a longer fallback device name");
            char small[16];
            tcheck(gpu_device_key(&fake, 3, small, sizeof small) == -1,
                   "gpulock: a device key that does not fit the buffer is rejected");
            snprintf(fake.name, sizeof fake.name, "x");
            char fit[32];
            tcheck(gpu_device_key(&fake, 3, fit, sizeof fit) == 0 && !strcmp(fit, "fallback:0:0:3:x"),
                   "gpulock: the fallback key builds canonically with a NULL device id");
        }
        // EN: enumeration must respect the caller's max on any machine; this touches the OpenCL
        // EN: ICD loader only (clGetPlatformIDs/clGetDeviceIDs): no context, no device work
        // RU: перечисление обязано уважать max вызывающего на любой машине; здесь затрагивается
        // RU: только загрузчик OpenCL ICD (clGetPlatformIDs/clGetDeviceIDs): без контекста и без
        // RU: работы с устройством
        {
            GpuDeviceInfo one[1], many[32];
            int n1 = gpu_enumerate(one, 1);
            int n32 = gpu_enumerate(many, 32);
            tcheck(n1 >= 0 && n1 <= 1 && n32 >= 0 && n32 <= 32,
                   "gpulock: enumeration never exceeds the caller's max");
        }
    }
    // EN: 12. status module: the recent-hits ring (12a) and the public serialization path (12b).
    // EN: The production publication site (handle_hit) is exercised by the GPU suite; here the
    // EN: publisher is driven directly and the contract is checked through the JSON file, like
    // EN: docs/ui.md section 3 prescribes.
    // RU: 12. модуль статуса: кольцо recent_hits (12a) и публичный путь сериализации (12b).
    // RU: Производственное место публикации (handle_hit) проверяется GPU-набором; здесь публикатор
    // RU: вызывается напрямую, а контракт проверяется через JSON-файл, как предписывает
    // RU: docs/ui.md раздел 3.
    {
        // EN: own named targets of the block: the labels the serializer resolves for entries
        // RU: именованные цели блока: метки, которые сериализатор разрешает для записей
        n_targets = 0;
        for (int k = 0; k < 3; k++) {
            Target *t = new_target();
            snprintf(t->name, sizeof t->name, "S%d", k);
            snprintf(t->label, sizeof t->label, "S%d", k);
            t->name_given = 1;
            t->has_suffix = 1;
            char pat[16];
            snprintf(pat, sizeof pat, "N%d", k);
            strlist_add(&t->suffix, pat, strlen(pat));
            t->count_given = 1;
            t->count = 100;
            target_compile(t);
        }
        char bu[49], be[49];
        // EN: 12a. the ring driven directly, under stat_lock: > 8 publications (indices 5xx) with
        // EN: NULL interleaved. The ring is module-private, so newest-first order, the cap of 8,
        // EN: the eviction of the oldest entries (whole-element memmove) and the survival of
        // EN: files_path_truncated are asserted through the public JSON path in 12b: the eight
        // EN: (i)-(viii) forms evict the 12a leftovers completely, and a broken NULL publish would
        // EN: displace a form and break the exact 8-entry check below.
        // RU: 12a. кольцо напрямую, под stat_lock: больше 8 публикаций (индексы 5xx) с NULL между
        // RU: ними. Кольцо приватно для модуля, поэтому порядок newest-first, предел 8, вытеснение
        // RU: старейших (memmove целых элементов) и сохранность files_path_truncated проверяются
        // RU: через публичный JSON-путь в 12b: восемь форм (i)-(viii) вытесняют остаток 12a
        // RU: полностью, а сломанная NULL-публикация вытеснила бы форму и сломала бы точную
        // RU: проверку 8 записей ниже.
        mutex_lock(&stat_lock);
        for (int i = 0; i < 10; i++) {
            StatusHit old;
            memset(&old, 0, sizeof old);
            old.index = 500 + (uint64_t)i;
            snprintf(old.uq, sizeof old.uq, "UQOLD%02d%s", i, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
            snprintf(old.eq, sizeof old.eq, "EQOLD%02d%s", i, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
            old.n_targets = 1;
            old.targets[0] = 0;
            old.verified = i % 2;
            old.saved = 1;
            old.n_files = 1;
            old.files_truncated = i % 2;
            old.files_path_truncated = i % 3 == 0;
            snprintf(old.files[0], sizeof old.files[0], "hit-old-%d.txt", i);
            ts_iso(old.ts, sizeof old.ts);
            status_hit_publish(&old);
            if (i == 2 || i == 7) status_hit_publish(NULL); // EN: null is ignored | RU: null игнорируется
        }
        mutex_unlock(&stat_lock);
        // EN: 12b. the (i)-(viii) forms: every combination of the two flags and the owner's cases
        // EN: 3-7, published BEFORE status_init, so the starting record contains exactly them.
        // RU: 12b. формы (i)-(viii): все комбинации двух флагов и случаи владельца 3-7,
        // RU: публикуются ДО status_init, поэтому стартовая запись содержит ровно их.
        status_form_addr(0, bu, sizeof bu, be, sizeof be);
        status_test_publish(300, bu, be, 0, 1, 0, 0, NULL, 0, 0);            // (i)
        status_form_addr(1, bu, sizeof bu, be, sizeof be);
        status_test_publish(301, bu, be, 1, 1, 1, 1, "hit-form-ii-", 0, 0);  // (ii)
        status_form_addr(2, bu, sizeof bu, be, sizeof be);
        status_test_publish(302, bu, be, 2, 1, 1, 0, NULL, 0, 1);            // (iii)
        status_form_addr(3, bu, sizeof bu, be, sizeof be);
        status_test_publish(303, bu, be, 0, 1, 1, 8, "hit-form-iv-", 1, 0);  // (iv)
        status_form_addr(4, bu, sizeof bu, be, sizeof be);
        status_test_publish(304, bu, be, 1, 1, 1, 8, "hit-form-v-", 1, 1);   // (v)
        status_form_addr(5, bu, sizeof bu, be, sizeof be);
        status_test_publish(305, bu, be, 2, 1, 1, 3, "hit-form-vi-", 0, 1);  // (vi)
        status_form_addr(6, bu, sizeof bu, be, sizeof be);
        status_test_publish(306, bu, be, 0, 1, 1, 0, NULL, 0, 1);            // (vii)
        status_form_addr(7, bu, sizeof bu, be, sizeof be);
        status_test_publish(307, bu, be, 1, 0, 1, 1, "hit-form-viii-", 0, 0);// (viii)
        mutex_lock(&stat_lock);
        status_hit_publish(NULL); // EN: a null publish must not displace a form
                                  // RU: null-публикация не должна вытеснить форму
        mutex_unlock(&stat_lock);

        char stp[4096];
        snprintf(stp, sizeof stp, "%s%cstatus-test.json", job_dir, PATH_SEP);
        int init_rc = status_init(stp, 1000);
        // EN: any return other than 1 is a failure: 0 = the initial write failed, -1 = the path is
        // EN: unusable. The failed tcheck keeps the coverage loss visible; the file assertions of
        // EN: 12b are then skipped without crashing the process.
        // RU: любой возврат, кроме 1, - провал: 0 = начальная запись не удалась, -1 = путь
        // RU: непригоден. Проваленный tcheck делает потерю покрытия видимой; файловые проверки
        // RU: 12b тогда пропускаются без обвала процесса.
        tcheck(init_rc == 1, "status: init accepts the fixture path and writes the starting record");
        if (init_rc != 1) {
            printf("     status-test: status_init returned %d, the file assertions of block 12b are skipped\n",
                   init_rc);
        }
        char *txt = init_rc == 1 ? status_read_file(stp) : NULL;
        if (txt) {
            tcheck(strstr(txt, "\"state\":\"starting\"") && strstr(txt, "\"recent_hits\":["),
                   "status: the starting record with the ring is on disk");
            tcheck(status_entry_present(txt, 307, 7, "S1", 0, 1, 1, "hit-form-viii-", 0, 0),
                   "status: form (viii) verified=false, saved=true, one file, both flags false");
            tcheck(status_entry_present(txt, 306, 6, "S0", 1, 1, 0, NULL, 0, 1),
                   "status: form (vii) saved=true, file=null, files_path_truncated=true");
            tcheck(status_entry_present(txt, 305, 5, "S2", 1, 1, 3, "hit-form-vi-", 0, 1),
                   "status: form (vi) 3 files, files_path_truncated only (owner case 6)");
            tcheck(status_entry_present(txt, 304, 4, "S1", 1, 1, 8, "hit-form-v-", 1, 1),
                   "status: form (v) 8 files, both flags (owner case 5)");
            tcheck(status_entry_present(txt, 303, 3, "S0", 1, 1, 8, "hit-form-iv-", 1, 0),
                   "status: form (iv) 8 files, files_truncated only (owner case 4)");
            tcheck(status_entry_present(txt, 302, 2, "S2", 1, 1, 0, NULL, 0, 1),
                   "status: form (iii) empty files, files_path_truncated only (owner cases 3/7)");
            tcheck(status_entry_present(txt, 301, 1, "S1", 1, 1, 1, "hit-form-ii-", 0, 0),
                   "status: form (ii) one file, both flags false");
            tcheck(status_entry_present(txt, 300, 0, "S0", 1, 0, 0, NULL, 0, 0),
                   "status: form (i) empty files, both flags false, saved=false");
            // EN: newest first: the byte positions of the index markers must strictly increase
            // EN: from (viii) down to (i)
            // RU: новые первыми: позиции в байтах маркеров index должны строго расти от (viii)
            // RU: к (i)
            int ordered = 1, prev = -1;
            for (uint64_t idx = 307; idx >= 300; idx--) {
                int cur = status_entry_at(txt, idx);
                if (cur < 0 || (prev >= 0 && cur <= prev)) ordered = 0;
                prev = cur;
            }
            tcheck(ordered, "status: recent_hits order is newest-first");
            // EN: cap 8 kept, every 12a entry evicted, no zeroed entry from a NULL publish
            // RU: предел 8 сохранён, все записи 12a вытеснены, нулевых записей от NULL-публикаций нет
            int count = 0;
            for (const char *p = strstr(txt, "\"files_path_truncated\":"); p;
                 p = strstr(p + 1, "\"files_path_truncated\":"))
                count++;
            tcheck(count == 8 && !strstr(txt, "\"index\":\"50") && !strstr(txt, "\"uq\":\"\""),
                   "status: cap 8, older direct publications evicted, NULL publishes ignored");
            tcheck(status_ts_iso_all(txt, 8), "status: hit ts is ISO 8601 UTC on every entry");

            // EN: the force path: publish one more hit whose BOTH flags differ from the previous
            // EN: newest (form (viii): both false) and re-read the updated file
            // RU: путь force: публикуем ещё один хит, у которого ОБОА флага отличаются от
            // RU: предыдущего нового (форма (viii): оба false), и перечитываем обновлённый файл
            status_form_addr(99, bu, sizeof bu, be, sizeof be);
            status_test_publish(400, bu, be, 0, 1, 1, 1, "hit-form-force-", 1, 1);
            status_force();
            char *txt2 = status_read_file(stp);
            tcheck(txt2 && status_entry_present(txt2, 400, 99, "S0", 1, 1, 1, "hit-form-force-", 1, 1),
                   "status: the forced record refreshes both flags on the newest hit");
            int fpos = txt2 ? status_entry_at(txt2, 400) : -1;
            int spos = txt2 ? status_entry_at(txt2, 307) : -1;
            int count2 = 0;
            if (txt2)
                for (const char *p = strstr(txt2, "\"files_path_truncated\":"); p;
                     p = strstr(p + 1, "\"files_path_truncated\":"))
                    count2++;
            tcheck(fpos >= 0 && spos >= 0 && fpos < spos && count2 == 8,
                   "status: the forced hit is newest-first, cap 8 kept");
            free(txt2);
        } else if (init_rc == 1) {
            tcheck(0, "status: the status file is readable for the 12b assertions");
        }
        free(txt);
        // EN: cleanup: the fixture file and this process's write_file_replace temporaries
        // RU: очистка: файл фикстуры и временные файлы write_file_replace этого процесса
        remove(stp);
        status_remove_tmp(job_dir, "status-test.json.tmp.");
    }
    // EN: 13. control module (docs/ui.md section 5, PR 1 item 5 / Stage 5): the dormant stop
    // EN: reader. init semantics (reset-first, V1 normalization, fail-closed rejections), the
    // EN: token parse (first whitespace-delimited token, case-insensitive "stop", EOF rule
    // EN: n == size, partial -> ignore), the silent-0 anomaly policy, and the fixture hygiene
    // EN: rules: exclusive creation only, existing objects never touched, created files removed
    // EN: only after an identity re-check, created directories removed in reverse order. The
    // EN: global CWD is never changed and no mapped network drive is required. The relative
    // EN: fixture documents its CWD dependence: when CWD == root_dir it resolves inside job_dir
    // EN: (contained branch, the poll is exercised), otherwise only init semantics are asserted
    // EN: (init-only branch, reported) - both branches are valid outcomes.
    // RU: 13. модуль control (docs/ui.md раздел 5, пункт 5 PR 1 / Stage 5): спящий читатель
    // RU: остановки. Семантика init (reset-first, нормализация V1, отказы fail-closed), разбор
    // RU: токена (первый токен до пробельного разделителя, "stop" без учёта регистра, EOF-правило
    // RU: n == size, неполный -> игнор), политика молчаливого 0 при аномалиях и правила гигиены
    // RU: фикстур: только эксклюзивное создание, существующие объекты не трогаются, созданные
    // RU: файлы удаляются только после повторной проверки идентичности, созданные каталоги
    // RU: удаляются в обратном порядке. Глобальный CWD не меняется, примонтированный сетевой
    // RU: диск не требуется. Относительная фикстура документирует зависимость от CWD: при
    // RU: CWD == root_dir она разрешается внутри job_dir (ветвь contained, poll проверяется),
    // RU: иначе проверяется только семантика init (ветвь init-only, в отчёт) - обе ветви валидны.
    {
        ctrl_jd_prepare(job_dir);
        int create_ok = ctrl_jd_valid && ctrl_parent_walk(ctrl_jd_buf);
        if (!create_ok)
            printf("     control selftest: the job directory is not a walkable local directory "
                   "(jd_valid=%d), the creating cases run init-only\n",
                   ctrl_jd_valid);

        // EN: the module starts uninitialized: poll is 0, and NULL/empty keep it that way
        // RU: модуль стартует неинициализированным: poll равен 0, NULL/пусто это сохраняют
        tcheck(control_poll() == 0, "control: poll before any init returns 0");
        tcheck(control_init(NULL) == 0, "control: init(NULL) leaves the module uninitialized");
        tcheck(control_init("") == 0, "control: init(\"\") leaves the module uninitialized");

        // EN: fail-closed rejections. The UNC/device-namespace/drive V1 policy is
        // EN: Windows-specific: the same byte strings are ordinary (valid) POSIX paths, so the
        // EN: expected value forks per platform and the assertion stays cross-platform.
        // RU: Отказы fail-closed. Политика V1 для UNC/device-namespace/дисков специфична для
        // RU: Windows: те же байтовые строки - обычные (валидные) пути POSIX, поэтому ожидаемое
        // RU: значение ветвится по платформе, а проверка остаётся кроссплатформенной.
        int unc_want;
#ifdef _WIN32
        unc_want = -1;
#else
        unc_want = 1;
#endif
        tcheck(control_init("\\\\server\\share\\x") == unc_want,
               "control: the UNC-style prefix follows the platform V1 policy");
        tcheck(control_init("\\\\.\\pipe\\x") == unc_want,
               "control: the device-namespace prefix follows the platform V1 policy");
        tcheck(control_init("\\\\?\\C:\\x") == unc_want,
               "control: the extended-length prefix follows the platform V1 policy");
        tcheck(control_init("control-\xD0\xBF-test.txt") == -1,
               "control: a non-ASCII path is rejected (docs/ui.md section 7.1)");
        char name4096[4097];
        memset(name4096, 'a', 4096);
        name4096[4096] = 0;
        tcheck(control_init(name4096) == -1,
               "control: a 4096-character name has no resolution capacity");

#ifdef _WIN32
        // EN: prefix measurement and the long-name capacity case (GetFullPathNameA is
        // EN: Windows-only). The measured prefix of "a" is reported together with L and ret2.
        // RU: измерение префикса и длинноимённый случай ёмкости (GetFullPathNameA существует
        // RU: только на Windows). Измеренный префикс "a" попадает в отчёт вместе с L и ret2.
        {
            char buf_a[4096];
            DWORD ret_a = GetFullPathNameA("a", 4096, buf_a, NULL);
            if (ret_a == 0 || (ret_a < 4096 && strlen(buf_a) != (size_t)ret_a)) {
                // EN: STOP and report: without a trustworthy prefix the long-name cases are skipped
                // RU: ОСТАНОВКА и доклад: без доверительного префикса длинноимённые случаи пропускаются
                printf("     control selftest: the prefix probe failed (ret=%lu, strlen%sret) - STOP, "
                       "the long-name cases are skipped\n",
                       (unsigned long)ret_a, ret_a == 0 ? " n/a, error " : " != ");
            } else if (ret_a >= 4096) {
                // EN: degenerate environment (a huge CWD): the plain long name asserts the
                // EN: fail-closed rejection; the L-shaped name is skipped
                // RU: дегенерат окружения (огромный CWD): простой длинный код проверяет
                // RU: fail-closed отказ; L-имя пропускается
                tcheck(control_init(name4096) == -1,
                       "control: the degenerate CWD rejects the plain long name");
            } else {
                size_t L = (size_t)(4098 - (int)ret_a + 16);
                if (L < 64) L = 64;
                char name_L[4098 + 32];
                // EN: a single component longer than 255 chars is rejected by the path syntax
                // EN: itself (ERROR_FILENAME_EXCED_RANGE), so the L-shaped name is built from
                // EN: <= 200-char components joined by separators: the failure then isolates the
                // EN: total-resolution-length limit
                // RU: один компонент длиннее 255 символов отклоняется самой синтаксической
                // RU: проверкой пути (ERROR_FILENAME_EXCED_RANGE), поэтому L-имя собирается из
                // RU: компонентов по <= 200 символов с разделителями: тогда отказ изолирует
                // RU: именно предел суммарной длины разрешения
                size_t pos = 0;
                while (pos < L) {
                    size_t cl = L - pos;
                    if (cl > 200) cl = 200;
                    memset(name_L + pos, 'a', cl);
                    pos += cl;
                    if (pos < L) name_L[pos++] = '\\';
                }
                name_L[L] = 0;
                char buf2[4096];
                SetLastError(0);
                DWORD ret2 = GetFullPathNameA(name_L, 4096, buf2, NULL);
                DWORD ret2_err = GetLastError();
                if (ret2 >= 4096) {
                    // EN: the spec's expected capacity return; the file is NOT created:
                    // EN: control_init only validates the name
                    // RU: ожидаемый политикой возврат ёмкости; файл НЕ создаётся:
                    // RU: control_init только проверяет имя
                    tcheck(control_init(name_L) == -1,
                           "control: a name long enough to overflow the 4096 resolution is rejected");
                } else if (ret2 == 0) {
                    // EN: REPORT (discovered platform fact, audit item): the ANSI resolver refuses
                    // EN: to resolve anything beyond MAX_PATH with ERROR_FILENAME_EXCED_RANGE (206)
                    // EN: before the required-size return can ever be observed, so the
                    // EN: ret >= 4096 capacity branch is not observable through ANSI inputs; init
                    // EN: still rejects the name fail-closed via ret == 0, and that rejection is
                    // EN: asserted instead of being skipped
                    // RU: ДОКЛАД (обнаруженный факт платформы, пункт аудита): ANSI-резолвер
                    // RU: отказывается разрешать всё длиннее MAX_PATH с
                    // RU: ERROR_FILENAME_EXCED_RANGE (206) прежде, чем можно было бы увидеть
                    // RU: возврат требуемого размера, поэтому ветка ёмкости ret >= 4096 через
                    // RU: ANSI-входы не наблюдаема; init всё равно отклоняет имя fail-closed через
                    // RU: ret == 0, и проверяется именно этот отказ, а не пропуск
                    printf("     control selftest: REPORT: the %zu-char name resolved to ret=0 "
                           "(err=%lu) - the ret >= 4096 capacity return is not observable on the "
                           "ANSI resolver; the fail-closed init rejection is asserted instead\n",
                           L, (unsigned long)ret2_err);
                    tcheck(control_init(name_L) == -1,
                           "control: the long name is rejected fail-closed (ANSI resolver refusal)");
                } else {
                    // EN: STOP and report: the control name unexpectedly resolved within capacity
                    // RU: ОСТАНОВКА и доклад: контрольное имя неожиданно уложилось в ёмкость
                    printf("     control selftest: the %zu-char name resolved to %lu (< 4096) - STOP, "
                           "the long-name init case is skipped\n",
                           L, (unsigned long)ret2);
                }
                printf("     control selftest: prefix ret_a=%lu, L=%zu, ret2=%lu\n",
                       (unsigned long)ret_a, L, (unsigned long)ret2);
            }
        }
#endif

        // EN: token fixtures: 13 variants of the documented token matrix. Every fixture is
        // EN: created exclusively with a unique name; a conflict (the object already exists) or
        // EN: an owned-list capacity refusal skips the poll assertion of that variant without
        // EN: touching the existing object (reported below).
        // RU: токен-фикстуры: 13 вариантов документированной матрицы токенов. Каждая создаётся
        // RU: эксклюзивно с уникальным именем; конфликт (объект уже существует) или отказ
        // RU: owned-списка по вместимости пропускают poll-проверку варианта, не трогая
        // RU: существующий объект (сообщается ниже).
        char d64x2[64], d65[65], dw62[67], dw59[64], d70x[75];
        memset(d64x2, 'x', sizeof d64x2);
        memcpy(d64x2, "stop\nstop\n", 10);
        memset(d65, 'x', sizeof d65);
        memset(dw62, ' ', 62);
        memcpy(dw62 + 62, "stopx", 5);
        memset(dw59, ' ', 59);
        memcpy(dw59 + 59, "stop\n", 5);
        memcpy(d70x, "stop\n", 5);
        memset(d70x + 5, 'x', 70);
        const struct {
            const char *name, *label, *data;
            size_t len;
            int want;
        } toks[] = {
            {"control-stop-lf.txt", "stop newline", "stop\n", 5, 1},
            {"control-stop-upper.txt", "STOP newline", "STOP\n", 5, 1},
            {"control-stop-mixed.txt", "StOp without newline, exact EOF", "StOp", 4, 1},
            {"control-stop-spaces.txt", "whitespace around stop", "  stop  \n", 9, 1},
            {"control-st-short.txt", "st: complete, not stop", "st", 2, 0},
            {"control-stopping.txt", "stopping: complete, not stop (EOF)", "stopping", 8, 0},
            {"control-pause.txt", "pause: unknown token", "pause\n", 6, 0},
            {"control-stopx-eof.txt", "stopx: complete, not stop (EOF)", "stopx", 5, 0},
            {"control-64-two.txt", "64 bytes: two tokens, first wins", d64x2, 64, 1},
            {"control-65-flat.txt", "65 bytes, no separator: partial", d65, 65, 0},
            {"control-w62-stopx.txt", "62 spaces + stopx, cut by the 64-byte read", dw62, 67, 0},
            {"control-w59-stop.txt", "59 spaces + stop newline = 64 bytes", dw59, 64, 1},
            {"control-stop-70x.txt", "stop newline + 70 filler bytes = 75", d70x, 75, 1},
        };
        int tok_ok = create_ok && ctrl_parent_walk(ctrl_jd_buf); // EN: re-walk right before creating (the spec's parent_tok gate) | RU: повторный проход прямо перед созданием (gate parent_tok из задания)
        if (!tok_ok)
            printf("     control selftest: token fixtures are skipped (init-only mode)\n");
        int stop_fixture_ok = 0;
        char stop_fixture_path[4096];
        for (size_t ti = 0; ti < sizeof toks / sizeof toks[0]; ti++) {
            char fpath[4096];
            snprintf(fpath, sizeof fpath, "%s%c%s", ctrl_jd_buf, PATH_SEP, toks[ti].name);
            if (!tok_ok) continue;
            int rc = ctrl_excl_write(fpath, toks[ti].data, toks[ti].len);
            if (rc != 1) {
                printf("     control selftest: fixture %s creation returned %d (%s) - the poll "
                       "assertion is skipped, the existing object is not touched\n",
                       toks[ti].name, rc,
                       ctrl_reserve_failed ? "owned-list capacity"
                                           : (rc == 0 ? "already exists" : "error"));
                continue;
            }
            tcheck(control_init(fpath) == 1, "control: init accepts the created fixture path");
            tcheck(control_poll() == toks[ti].want, "control: poll matches the token expectation");
            if (ti == 0) {
                snprintf(stop_fixture_path, sizeof stop_fixture_path, "%s", fpath);
                stop_fixture_ok = 1;
            }
        }

        // EN: relative fixture (the documented CWD dependence): rel is nested, so when
        // EN: CWD == root_dir it resolves to <job_dir>/results/job-selftest/control-rel-test.txt.
        // RU: относительная фикстура (документированная зависимость от CWD): rel вложена, поэтому
        // RU: при CWD == root_dir она разрешается в
        // RU: <job_dir>/results/job-selftest/control-rel-test.txt.
        if (create_ok) {
            const char *rel = "results/job-selftest/results/job-selftest/control-rel-test.txt";
            char expected[4096];
            int resolved = 0;
#ifdef _WIN32
            DWORD eret = GetFullPathNameA(rel, 4096, expected, NULL);
            if (eret == 0) {
                // EN: defensive: an unresolvable relative path must be fail-closed; no poll, no creation
                // RU: защитно: неразрешимый относительный путь обязан быть fail-closed; без poll и создания
                tcheck(control_init(rel) == -1,
                       "control: an unresolvable relative path is fail-closed");
            } else if (eret >= 4096) {
                // EN: capacity: a truncated resolution buffer is never read; no poll, no creation
                // RU: ёмкость: усечённый буфер разрешения не читается; без poll и создания
                tcheck(control_init(rel) == -1,
                       "control: an overlong relative resolution is fail-closed");
            } else if (strlen(expected) != (size_t)eret) {
                printf("     control selftest: rel resolution strlen != ret (%zu vs %lu) - init-only, "
                       "the init value is not asserted\n",
                       strlen(expected), (unsigned long)eret);
            } else {
                resolved = 1;
            }
#else
            char cwd_buf[4096];
            if (!getcwd(cwd_buf, sizeof cwd_buf)) {
                printf("     control selftest: getcwd failed - init-only, the init value is not asserted\n");
            } else {
                int w = snprintf(expected, sizeof expected, "%s/%s", cwd_buf, rel);
                if (w < 0 || w >= 4096) {
                    // EN: capacity: the resolution does not fit; no poll, no creation
                    // RU: ёмкость: разрешение не помещается; без poll и создания
                    tcheck(control_init(rel) == -1,
                           "control: an overlong relative resolution is fail-closed");
                } else {
                    resolved = 1;
                }
            }
#endif
            if (resolved) {
                int predicted = -1;
                int form_ok;
#ifdef _WIN32
                unsigned char e0 = (unsigned char)expected[0];
                form_ok = ((e0 >= 'A' && e0 <= 'Z') || (e0 >= 'a' && e0 <= 'z')) &&
                          expected[1] == ':' && expected[2] == '\\';
#else
                form_ok = expected[0] == '/';
#endif
                if (form_ok && gpulock_path_ascii(expected) && strlen(expected) < 4096) {
#ifdef _WIN32
                    char drv[4] = {expected[0], ':', '\\', 0};
                    UINT dt = GetDriveTypeA(drv);
                    if (dt != DRIVE_REMOTE && dt != DRIVE_UNKNOWN && dt != DRIVE_NO_ROOT_DIR)
                        predicted = 1;
#else
                    predicted = 1;
#endif
                }
                tcheck(control_init(rel) == predicted,
                       "control: the relative control path resolves per the V1 policy");
                if (predicted == 1) {
                    int contained = ctrl_contained(expected);
                    if (!contained) {
                        // EN: CWD != root_dir: the resolved path is outside job_dir; init-only
                        // RU: CWD != root_dir: разрешённый путь вне job_dir; init-only
                        printf("     control selftest: CWD != root_dir, %s is outside job_dir - "
                               "init-only (no fixture created)\n",
                               expected);
                    } else {
                        // EN: stepwise creation of the nested parents (NOT bulk mkdir_p): each
                        // EN: component is created and registered, or verified as a pre-existing
                        // EN: real directory, or the case degrades with a rollback
                        // RU: пошаговое создание вложенных родителей (НЕ bulk mkdir_p): каждый
                        // RU: компонент создаётся и регистрируется, либо проверяется как
                        // RU: существующий настоящий каталог, либо случай деградирует с откатом
                        static const char *const comps[] = {"results", "job-selftest"};
                        int dirs_ok = 1;
                        char parent_rel[4096];
                        size_t prel_n = snprintf(parent_rel, sizeof parent_rel, "%s", ctrl_jd_buf);
                        for (int ci = 0; ci < 2 && dirs_ok; ci++) {
                            int w = snprintf(parent_rel + prel_n, sizeof parent_rel - prel_n,
                                             "%c%s", PATH_SEP, comps[ci]);
                            if (w < 0 || (size_t)w >= sizeof parent_rel - prel_n) {
                                printf("     control selftest: parent component %s does not fit the "
                                       "buffer - created dirs are rolled back, init-only\n",
                                       comps[ci]);
                                ctrl_dirs_remove_reverse();
                                dirs_ok = 0;
                                break;
                            }
                            prel_n += (size_t)w;
                            int mrc = ctrl_mkdir_component(parent_rel);
                            if (mrc == 1) {
                                ctrl_dirs_register(parent_rel);
                            } else if (mrc == 0) {
                                // EN: pre-existing: verified as a real directory without
                                // EN: reparse/symlink; not ours - not registered, not removed
                                // RU: существовал ранее: проверен как настоящий каталог без
                                // RU: reparse/symlink; не наш - не регистрируется, не удаляется
                            } else {
                                printf("     control selftest: parent component %s is unusable - "
                                       "created dirs are rolled back, init-only\n",
                                       parent_rel);
                                ctrl_dirs_remove_reverse();
                                dirs_ok = 0;
                            }
                        }
                        if (dirs_ok && !ctrl_parent_walk(parent_rel)) {
                            printf("     control selftest: parent_walk failed for %s - created dirs "
                                   "are rolled back, init-only\n",
                                   parent_rel);
                            ctrl_dirs_remove_reverse();
                            dirs_ok = 0;
                        }
                        if (dirs_ok) {
                            if (!ctrl_absent(expected)) {
                                printf("     control selftest: %s already exists - the poll is not "
                                       "run, the existing object is not touched\n",
                                       expected);
                            } else {
                                int rc = ctrl_excl_write(expected, "stop\n", 5);
                                if (rc == 1) {
                                    tcheck(control_poll() == 1,
                                           "control: the relative path polls the nested stop fixture");
                                } else {
                                    printf("     control selftest: the relative fixture creation "
                                           "returned %d - the poll is not run\n",
                                           rc);
                                }
                            }
                        }
                    }
                }
            }
        }

#ifdef _WIN32
        // EN: drive-relative form: the resolution uses the per-drive CWD, which the test cannot
        // EN: prove, so only init semantics are asserted and the poll is never run; no file is
        // EN: created anywhere.
        // RU: drive-relative форма: разрешение использует per-drive CWD, который тест доказать не
        // RU: может, поэтому проверяется только семантика init, poll не вызывается; файл нигде
        // RU: не создаётся.
        if (ctrl_jd_valid) {
            char dname[4096];
            snprintf(dname, sizeof dname, "%c:control-drv-test.txt", ctrl_jd_buf[0]);
            char ebuf[4096];
            DWORD dret = GetFullPathNameA(dname, 4096, ebuf, NULL);
            if (dret == 0 || dret >= 4096) {
                tcheck(control_init(dname) == -1,
                       "control: an unresolvable drive-relative path is fail-closed");
            } else if (strlen(ebuf) != (size_t)dret) {
                printf("     control selftest: drive-relative resolution strlen != ret - init-only, "
                       "the init value is not asserted\n");
            } else {
                int predicted_drv = -1;
                unsigned char e0 = (unsigned char)ebuf[0];
                if (((e0 >= 'A' && e0 <= 'Z') || (e0 >= 'a' && e0 <= 'z')) && ebuf[1] == ':' &&
                    ebuf[2] == '\\' && gpulock_path_ascii(ebuf) && strlen(ebuf) < 4096) {
                    char drv[4] = {ctrl_jd_buf[0], ':', '\\', 0};
                    UINT dt = GetDriveTypeA(drv);
                    if (dt != DRIVE_REMOTE && dt != DRIVE_UNKNOWN && dt != DRIVE_NO_ROOT_DIR)
                        predicted_drv = 1;
                }
                tcheck(control_init(dname) == predicted_drv,
                       "control: the drive-relative path resolves per the V1 policy");
            }
            tcheck(control_init(NULL) == 0, "control: init(NULL) resets after the drive-relative probe");
        }
#endif

        // EN: absent-file case: a syntactically valid path whose file does not exist (the name
        // EN: carries the pid, so a residue from an older run cannot collide)
        // RU: случай отсутствующего файла: синтаксически валидный путь, файла нет (в имени pid,
        // RU: поэтому остаток от старого запуска не столкнётся)
        if (ctrl_jd_valid) {
            char apath[4096];
            snprintf(apath, sizeof apath, "%s%ccontrol-absent-%d.txt", ctrl_jd_buf, PATH_SEP,
                     process_id());
            if (!ctrl_absent(apath)) {
                printf("     control selftest: %s exists - the absent-file case is skipped\n", apath);
            } else {
                tcheck(control_init(apath) == 1,
                       "control: init accepts a syntactically valid absent path");
                tcheck(control_poll() == 0, "control: an absent control file means no stop");
            }
        }

        // EN: reset semantics: after ANY non-1 return (or an explicit reset) the next poll is 0
        // EN: and the previous path is never used, although the fixture on disk still holds
        // EN: "stop"; and a poll never modifies or removes the control file.
        // RU: семантика сброса: после ЛЮБОГО не-1 возврата (или явного сброса) следующий poll
        // RU: равен 0 и прежний путь не используется, хотя фикстура на диске всё ещё содержит
        // RU: "stop"; и poll никогда не изменяет и не удаляет файл управления.
        if (stop_fixture_ok) {
            tcheck(control_init(stop_fixture_path) == 1, "control: re-init with the stop fixture");
            tcheck(control_poll() == 1, "control: the stop token is observed");
        } else {
            printf("     control selftest: the stop fixture was not created - the poll==1 reset "
                   "assertions are skipped\n");
        }
        tcheck(control_init(NULL) == 0, "control: init(NULL) resets the module");
        tcheck(control_poll() == 0, "control: poll after the reset is 0");
        if (stop_fixture_ok) {
            tcheck(control_init(stop_fixture_path) == 1,
                   "control: init re-accepts the fixture after the reset");
            tcheck(control_poll() == 1, "control: poll works again after the reset");
        }
        tcheck(control_init("control-\xD0\xBF-test.txt") == -1, "control: a failed non-ASCII re-init");
        tcheck(control_poll() == 0, "control: poll after the failed re-init ignores the old path");
        if (stop_fixture_ok) {
            tcheck(control_init(stop_fixture_path) == 1, "control: the module accepts the fixture again");
        }
        tcheck(control_init(name4096) == -1, "control: the long name fails the re-init (capacity)");
        tcheck(control_poll() == 0, "control: poll after the failed long re-init ignores the old path");
        if (stop_fixture_ok) {
            unsigned char got[64];
            size_t got_n = 0;
            int read_ok = ctrl_read_exact(stop_fixture_path, got, sizeof got, &got_n);
            tcheck(read_ok && got_n == 5 && !memcmp(got, "stop\n", 5),
                   "control: poll never modifies or removes the control file");
        }

        // EN: live power command via control_poll_cmd()
        // RU: живая команда power через control_poll_cmd()
        if (ctrl_jd_valid) {
            char ppath[4096];
            snprintf(ppath, sizeof ppath, "%s%ccontrol-power-%d.txt", ctrl_jd_buf, PATH_SEP,
                     process_id());
            const struct { const char *body; int want_cmd; int want_pow; } pcases[] = {
                {"power 45\n",  CONTROL_CMD_POWER, 45},
                {"POWER 100",   CONTROL_CMD_POWER, 100},
                {"  power\t1 ", CONTROL_CMD_POWER, 1},
                {"power 0\n",   CONTROL_CMD_NONE,  0},
                {"power 101\n", CONTROL_CMD_NONE,  0},
                {"power abc\n", CONTROL_CMD_NONE,  0},
                {"stop\n",      CONTROL_CMD_STOP,  0},
            };
            for (size_t pi = 0; pi < sizeof(pcases) / sizeof(pcases[0]); pi++) {
                FILE *pf = fopen(ppath, "wb");
                if (pf) {
                    fwrite(pcases[pi].body, 1, strlen(pcases[pi].body), pf);
                    fclose(pf);
                    int got_p = 0;
                    tcheck(control_init(ppath) == 1, "control: init power fixture");
                    int got_cmd = control_poll_cmd(&got_p);
                    tcheck(got_cmd == pcases[pi].want_cmd, "control: poll_cmd matches expected cmd");
                    if (pcases[pi].want_cmd == CONTROL_CMD_POWER) {
                        tcheck(got_p == pcases[pi].want_pow, "control: poll_cmd extracts power value");
                        tcheck(control_poll() == 0, "control: power command does not trigger stop");
                    }
                }
            }
            remove(ppath);
            control_init(NULL);
        }

        // EN: cleanup: owned files first (identity re-checked), then the created directories in
        // EN: reverse order, then the ls-confirmation that no control-* object remains
        // RU: очистка: сначала owned-файлы (с повторной проверкой идентичности), затем созданные
        // RU: каталоги в обратном порядке, затем ls-подтверждение отсутствия control-*
        ctrl_own_cleanup();
        ctrl_dirs_remove_reverse();
        if (ctrl_jd_valid) {
            tcheck(ctrl_scan_leftovers(ctrl_jd_buf) == 0,
                   "control: no control-* fixtures remain in the job dir");
            char nested[4096];
            snprintf(nested, sizeof nested, "%s%cresults%cjob-selftest", ctrl_jd_buf, PATH_SEP,
                     PATH_SEP);
            tcheck(ctrl_scan_leftovers(nested) == 0,
                   "control: no control-* fixtures remain in the nested results dir");
        }
    }

    // EN: 14. run.lock snapshot module (docs/ui.md section 2, PR 1 item 6 / Stage 6): the
    // EN: diagnostic JSON snapshot written for every real search once the GPU lock is held and
    // EN: the job folder exists (docs/ui.md section 1.3 step 8), removed on a clean exit
    // EN: (docs/ui.md section 3.1), kept as a trace otherwise. The assertions cover: the fresh
    // EN: state and the silent no-ops, the refusal semantics (NULL/empty arguments), the closed
    // EN: field set with its types and order (v:1, pid/device numbers, proc_start and the other
    // EN: 64-bit values as strings, "control":null, never a phrase/key/"words"), the run-id
    // EN: equality with status_run(), the remove state machine (written drops, ENOENT counts as
    // EN: removed, the second remove is silent), the atomic replace on a repeated init and the
    // EN: failed-init case (a non-writable path keeps written=1 and the previous snapshot). The
    // EN: fixture is the self-test job folder itself (results/job-selftest); the pre-check
    // EN: requires the documented absence of <job>/run.lock (the ctrl_absent semantics of block
    // EN: 13: exact not-found codes only) before any destructive case, an existing or ambiguous
    // EN: object skips the write/remove cases with a report and is never touched, and the
    // EN: cleanup removes only the snapshot this test created.
    // RU: 14. модуль snapshot run.lock (docs/ui.md раздел 2, пункт 6 PR 1 / Stage 6):
    // RU: диагностический JSON-snapshot, который пишется для каждого реального поиска после
    // RU: захвата GPU-блокировки и создания папки задания (docs/ui.md раздел 1.3, шаг 8),
    // RU: удаляется при чистом выходе (docs/ui.md раздел 3.1) и остаётся как след в остальных
    // RU: случаях. Проверки: свежее состояние и тихие no-op, семантика отказов (NULL/пустые
    // RU: аргументы), закрытый набор полей с их типами и порядком (v:1, pid/device - числа,
    // RU: proc_start и прочие 64-битные значения - строки, "control":null, никогда
    // RU: фраза/ключ/"words"), равенство run-id с status_run(), автомат удаления (written
    // RU: сбрасывается, ENOENT считается удалением, повторный remove молчит), атомарная замена
    // RU: при повторном init и случай неудачного init (неписуемый путь сохраняет written=1 и
    // RU: прежний snapshot). Фикстура - сама папка задания self-test (results/job-selftest);
    // RU: пред-проверка требует документированного отсутствия <job>/run.lock (семантика
    // RU: ctrl_absent блока 13: только точные коды not-found) до любых destructive-кейсов,
    // RU: существующий или неоднозначный объект пропускает write/remove-кейсы с диагностикой
    // RU: и никогда не затрагивается, а очистка удаляет только snapshot, созданный самим тестом.
    {
        ctrl_jd_prepare(job_dir);
        char rl_path[4096];
        snprintf(rl_path, sizeof rl_path, "%s%crun.lock", job_dir, PATH_SEP);
        // EN: the pre-check: the documented absence before any destructive case
        // RU: пред-проверка: документированное отсутствие до любых destructive-кейсов
        int rl_case_ok = ctrl_jd_valid && ctrl_absent(rl_path);
        if (ctrl_jd_valid && !rl_case_ok)
            printf("     runlock selftest: %s exists or the answer is ambiguous - the write and "
                   "remove cases are skipped, the object is not touched\n", rl_path);
        if (!ctrl_jd_valid)
            printf("     runlock selftest: the job directory is not a walkable local directory - "
                   "only the fresh-state assertions run\n");

        // EN: fresh module state: written is 0 and remove is a silent no-op that touches nothing
        // RU: свежее состояние модуля: written равен 0, remove - тихий no-op, ничего не трогает
        tcheck(runlock_written() == 0, "runlock: written is 0 before any init");
        runlock_remove(0); // EN: must stay silent | RU: должен остаться молчаливым
        tcheck(runlock_written() == 0, "runlock: remove before init is a silent no-op");
        if (ctrl_jd_valid) {
            if (rl_case_ok)
                tcheck(ctrl_absent(rl_path), "runlock: the pre-init remove creates no file");
            else
                tcheck(!ctrl_absent(rl_path),
                       "runlock: the pre-init remove leaves the pre-existing object alone");
        }

        if (rl_case_ok) {
            // EN: refusal semantics: NULL/empty arguments refuse with one warning, the state
            // EN: and the filesystem stay untouched
            // RU: семантика отказов: NULL/пустые аргументы отклоняются с одним предупреждением,
            // RU: состояние и файловая система не затрагиваются
            tcheck(runlock_init(NULL, "Test GPU", "uuid:0123456789abcdef0123456789abcdef") == 0,
                   "runlock: init with a NULL job_dir refuses");
            tcheck(runlock_init(job_dir, NULL, "uuid:0123456789abcdef0123456789abcdef") == 0,
                   "runlock: init with a NULL gpu name refuses");
            tcheck(runlock_init(job_dir, "Test GPU", NULL) == 0,
                   "runlock: init with a NULL device key refuses");
            tcheck(runlock_init("", "", "") == 0,
                   "runlock: init with empty arguments refuses");
            char rl_long[4100];
            memset(rl_long, 'a', sizeof rl_long - 1);
            rl_long[sizeof rl_long - 1] = 0;
            tcheck(runlock_init(rl_long, "Test GPU", "uuid:0123456789abcdef0123456789abcdef") == 0,
                   "runlock: init with an overlong job_dir refuses");
            tcheck(runlock_init("nonascii_\xd0\x9f", "Test GPU",
                                "uuid:0123456789abcdef0123456789abcdef") == 0,
                   "runlock: init with a non-ASCII job_dir refuses");
            tcheck(runlock_written() == 0, "runlock: the refusals keep written at 0");
            tcheck(ctrl_absent(rl_path), "runlock: the refusals write nothing");

            // EN: a successful init writes the snapshot; opt fields are pinned and restored so
            // EN: the content assertions are deterministic regardless of the earlier blocks
            // RU: успешный init записывает snapshot; поля opt фиксируются и восстанавливаются,
            // RU: чтобы проверки содержимого были детерминированными независимо от ранних блоков
            int sv_mode = opt.mode, sv_form = opt.form, sv_net = opt.testnet,
                sv_dev = opt.device;
            opt.mode = TG; opt.form = FORM_UQ; opt.testnet = 0; opt.device = 0;
            tcheck(runlock_init(job_dir, "Test GPU", "uuid:0123456789abcdef0123456789abcdef") == 1,
                   "runlock: init writes the snapshot");
            tcheck(runlock_written() == 1, "runlock: written is 1 after a successful init");
            opt.mode = sv_mode; opt.form = sv_form; opt.testnet = sv_net; opt.device = sv_dev;
            tcheck(!ctrl_absent(rl_path), "runlock: the snapshot file exists after init");

            // EN: content: the closed field set, its types and the run-id equality. Read back
            // EN: the file this test just wrote (owned fixture).
            // RU: содержимое: закрытый набор полей, их типы и равенство run-id. Читаем файл,
            // RU: который этот тест только что записал (owned-фикстура).
            static char rl_buf[65536];
            FILE *rf = fopen(rl_path, "rb");
            size_t rl_len = rf ? fread(rl_buf, 1, sizeof rl_buf - 1, rf) : 0;
            if (rf) fclose(rf);
            rl_buf[rl_len] = 0;
            tcheck(rl_len > 0, "runlock: the snapshot file is readable and non-empty");
            if (rl_len > 0) {
                char expect[4600];
                tcheck(strncmp(rl_buf, "{\"v\":1,", 7) == 0,
                       "runlock: the snapshot starts with {\"v\":1,");
                snprintf(expect, sizeof expect, "\"pid\":%d", process_id());
                tcheck(strstr(rl_buf, expect) != NULL,
                       "runlock: pid is the process id (number)");
                char tok[128];
                proc_start_token(tok, sizeof tok);
                snprintf(expect, sizeof expect, "\"proc_start\":\"%s\"", tok);
                tcheck(tok[0] != 0 && strstr(rl_buf, expect) != NULL,
                       "runlock: proc_start is the process-creation token (string)");
                const char *run = status_run(); // EN: run-id only | RU: только run-id
                snprintf(expect, sizeof expect, "\"run\":\"%s\"", run);
                tcheck(strlen(run) == 23 && run[8] == 'T' && run[15] == 'Z' && run[16] == '-' &&
                       strstr(rl_buf, expect) != NULL,
                       "runlock: run equals the status_run() id (YYYYMMDDTHHMMSSZ-6hex)");
                tcheck(rl_fraction_number(rl_buf, "started"),
                       "runlock: started is a number with a fractional part");
                tcheck(strstr(rl_buf, "\"mode\":\"tg-wallet\"") != NULL,
                       "runlock: mode follows opt (tg-wallet)");
                tcheck(strstr(rl_buf, "\"form\":\"uq\"") != NULL,
                       "runlock: form follows opt (uq)");
                tcheck(strstr(rl_buf, "\"net\":\"mainnet\"") != NULL,
                       "runlock: net follows opt (mainnet)");
                tcheck(strstr(rl_buf, "\"device\":0") != NULL,
                       "runlock: device is the opt.device number");
                tcheck(strstr(rl_buf, "\"device_key\":\"uuid:0123456789abcdef0123456789abcdef\"") != NULL,
                       "runlock: device_key is the canonical key");
                tcheck(strstr(rl_buf, "\"gpu\":\"Test GPU\"") != NULL,
                       "runlock: gpu is the device name");
                snprintf(expect, sizeof expect, "\"job_dir\":\"%s\"", job_dir);
                tcheck(strstr(rl_buf, expect) != NULL, "runlock: job_dir is the passed folder");
                tcheck(strstr(rl_buf, "\"control\":null") != NULL,
                       "runlock: control is null before the Stage 8 wiring");
                tcheck(strstr(rl_buf, "\"words\"") == NULL,
                       "runlock: no words/phrase/key fields ever");
                // EN: the closed field set in the contract order, ending with '}'
                // RU: закрытый набор полей в порядке контракта, завершается '}'
                static const char *const rl_keys[] = {
                    "\"pid\":", "\"proc_start\":", "\"run\":", "\"started\":", "\"mode\":",
                    "\"form\":", "\"net\":", "\"device\":", "\"device_key\":", "\"gpu\":",
                    "\"job_dir\":", "\"control\":"};
                int order_ok = rl_buf[rl_len - 1] == '}';
                const char *prev = rl_buf;
                for (size_t k = 0; k < sizeof rl_keys / sizeof rl_keys[0] && order_ok; k++) {
                    const char *p = strstr(prev, rl_keys[k]);
                    if (!p) order_ok = 0;
                    else prev = p + 1;
                }
                tcheck(order_ok, "runlock: the closed field set in the contract order");
            }

            // EN: removal: written drops, the file disappears, a repeated remove is silent
            // RU: удаление: written сбрасывается, файл исчезает, повторный remove молчит
            runlock_remove(0);
            tcheck(runlock_written() == 0, "runlock: written drops to 0 after remove");
            tcheck(ctrl_absent(rl_path), "runlock: the file is gone after remove");
            runlock_remove(0);
            tcheck(runlock_written() == 0 && ctrl_absent(rl_path),
                   "runlock: the second remove is a silent no-op");

            // EN: repeated init with the same job_dir: an idempotent atomic replace
            // RU: повторный init с тем же job_dir: идемпотентная атомарная замена
            tcheck(runlock_init(job_dir, "Test GPU", "uuid:0123456789abcdef0123456789abcdef") == 1,
                   "runlock: the first repeated init succeeds");
            tcheck(runlock_init(job_dir, "Test GPU", "uuid:0123456789abcdef0123456789abcdef") == 1,
                   "runlock: the second repeated init atomically replaces the snapshot");
            tcheck(runlock_written() == 1 && !ctrl_absent(rl_path),
                   "runlock: written stays 1 and the file survives the repeated init");
            rf = fopen(rl_path, "rb");
            rl_len = rf ? fread(rl_buf, 1, sizeof rl_buf - 1, rf) : 0;
            if (rf) fclose(rf);
            rl_buf[rl_len] = 0;
            tcheck(rl_len > 0 && strncmp(rl_buf, "{\"v\":1,", 7) == 0,
                   "runlock: the replaced snapshot keeps the contract form");

            // EN: failed init: a job path whose final component is a regular file makes the
            // EN: write fail deterministically on both platforms (the temporary name cannot be
            // EN: opened under a file component); the state and the previous snapshot survive
            // RU: неудачный init: путь задания, у которого конечный компонент - обычный файл,
            // RU: детерминированно проваливает запись на обеих платформах (временное имя нельзя
            // RU: открыть под файлом-компонентом); состояние и прежний snapshot выживают
            char rl_block[4096];
            snprintf(rl_block, sizeof rl_block, "%s%crunlock-block-%d", job_dir, PATH_SEP,
                     process_id());
            if (ctrl_absent(rl_block)) {
                FILE *bf = fopen(rl_block, "wb");
                if (bf) {
                    fclose(bf);
                    tcheck(runlock_init(rl_block, "Test GPU",
                                        "uuid:0123456789abcdef0123456789abcdef") == 0,
                           "runlock: an unwritable job path refuses the init");
                    tcheck(runlock_written() == 1,
                           "runlock: the failed init keeps written=1 (the previous target stays)");
                    tcheck(!ctrl_absent(rl_path),
                           "runlock: the failed init does not destroy the previous snapshot");
                    remove(rl_block); // EN: owned fixture | RU: owned-фикстура
                } else {
                    // EN: the blocking file could not be created (capacity/deny): skip with a
                    // EN: report, nothing was created and nothing is touched
                    // RU: блокирующий файл создать не удалось (ёмкость/отказ): пропуск с
                    // RU: докладом, ничего не создано и не затронуто
                    printf("     runlock selftest: %s could not be created - the failed-init case "
                           "is skipped\n", rl_block);
                }
            } else {
                printf("     runlock selftest: %s exists - the failed-init case is skipped\n",
                       rl_block);
            }

            // EN: cleanup + ENOENT branch: remove the snapshot externally, then verify
            // EN: runlock_remove(0) treats ENOENT as removed and resets written to 0
            // RU: очистка + ветка ENOENT: удаляем snapshot извне и проверяем, что
            // RU: runlock_remove(0) считает ENOENT удалением и сбрасывает written в 0
            remove(rl_path);
            tcheck(ctrl_absent(rl_path),
                   "runlock: the selftest fixture run.lock is removed (ls-confirmation)");
            runlock_remove(0);
            tcheck(runlock_written() == 0,
                   "runlock: remove after external deletion (ENOENT) resets written to 0");
        }
    }

    // EN: 15. die() fatal-status hook & status_finalized non-overwrite (PR 1 item 7 / Stage 7):
    // EN: verifies hook registration, lock-free-of-stat_lock terminal write (called while
    // EN: holding stat_lock to prove no deadlock), failed/gpu_error/message output, and that
    // EN: subsequent status_force()/status_tick()/status_fatal_hook() calls never overwrite.
    // RU: 15. фатальный хук die() и неперезаписываемость status_finalized (пункт 7 PR 1 / Stage 7):
    // RU: проверяет регистрацию хука, терминальную запись без взятия stat_lock (вызов под
    // RU: stat_lock доказывает отсутствие deadlock), вывод failed/gpu_error/message и то, что
    // RU: последующие status_force()/status_tick()/status_fatal_hook() никогда не перезаписывают файл.
    {
        set_fatal_hook(status_fatal_hook);
        if (status_is_active()) {
            char stp[4096];
            snprintf(stp, sizeof stp, "%s%cstatus-test.json", job_dir, PATH_SEP);
            // EN: invoke status_fatal_hook while holding stat_lock: must not deadlock
            // RU: вызываем status_fatal_hook под stat_lock: не должно быть deadlock
            mutex_lock(&stat_lock);
            status_fatal_hook("gpu_error", "simulated GPU self-test failure");
            mutex_unlock(&stat_lock);
            tcheck(!status_is_active(), "fatal hook: status becomes inactive after terminal write");
            char *ftxt = status_read_file(stp);
            tcheck(ftxt != NULL, "fatal hook: terminal status file written");
            if (ftxt) {
                tcheck(strstr(ftxt, "\"state\":\"failed\"") != NULL,
                       "fatal hook: state is failed");
                tcheck(strstr(ftxt, "\"reason\":\"gpu_error\"") != NULL,
                       "fatal hook: reason is gpu_error");
                tcheck(strstr(ftxt, "\"message\":\"simulated GPU self-test failure\"") != NULL,
                       "fatal hook: message preserved");
            }
            // EN: subsequent live and terminal attempts must not overwrite the terminal file
            // RU: последующие живые и терминальные попытки не должны перезаписывать файл
            status_set_state(ST_SEARCHING, NULL, "must be ignored");
            status_force();
            status_tick();
            status_fatal_hook("io_error", "must not overwrite");
            char *ftxt2 = status_read_file(stp);
            tcheck(ftxt && ftxt2 && strcmp(ftxt, ftxt2) == 0,
                   "fatal hook: status_finalized prevents any later overwrite");
            free(ftxt);
            free(ftxt2);
            remove(stp);
            status_remove_tmp(job_dir, "status-test.json.tmp.");
        } else {
            printf("     fatal hook selftest: status is inactive - assertions skipped\n");
        }
        set_fatal_hook(NULL);
        // EN: jb_reserve preallocates capacity without changing length
        // RU: jb_reserve заранее выделяет ёмкость, не меняя длину
        {
            JsonBuf rjb;
            jb_init(&rjb);
            jb_reserve(&rjb, 65536);
            tcheck(jb_ok(&rjb) && rjb.cap >= 65537 && rjb.len == 0,
                   "json: jb_reserve preallocates requested capacity");
            jb_free(&rjb);
        }
    }

    // EN: 16. Concurrent atomic write_file_replace writer + reader (PR 1 item 11 / Stage 11):
    // EN: verifies atomic replacement never exposes truncated/corrupt payloads to a concurrent
    // EN: reader on Windows or POSIX and handles Windows sharing-violation retries cleanly.
    // RU: 16. Конкурентный писатель write_file_replace и читатель (пункт 11 PR 1 / Stage 11):
    // RU: проверяет, что атомарная замена не показывает обрезанных/битых данных конкурентному
    // RU: читателю на Windows и POSIX и корректно отрабатывает повторы sharing violation на Windows.
    {
        char cpath[4096];
        snprintf(cpath, sizeof cpath, "%s%cconc-rw-test.json", job_dir, PATH_SEP);
        if (ctrl_jd_valid && ctrl_absent(cpath)) {
            ConcRwCtx ctx = {0};
            ctx.path = cpath;
            parallel(2, conc_rw_worker, &ctx);
            tcheck(ctx.writes_ok == 100 && ctx.write_errs == 0,
                   "write_file_replace: 100 concurrent atomic replaces succeed");
            tcheck(ctx.reads_ok > 0 && ctx.reads_corrupt == 0,
                   "write_file_replace: concurrent reader observes zero torn/corrupt reads");
            remove(cpath);
            status_remove_tmp(job_dir, "conc-rw-test.json.tmp.");
        } else {
            printf("     concurrent-rw selftest: fixture skipped (job dir invalid or file exists)\n");
        }
    }

    // EN: 17. GV_LOCK_DEBUG lock-order contract (docs/architecture.md "Rules for new code",
    // EN: PR 1 items 10-11): verifies every legal and illegal lock-nesting pair via the pure
    // EN: predicate and exercises all legal runtime lock chains on the tagged mutexes.
    // RU: 17. Контракт порядка блокировок GV_LOCK_DEBUG (docs/architecture.md "Rules for new code",
    // RU: пункты 10-11 PR 1): проверяет все допустимые и недопустимые пары вложения через чистый
    // RU: предикат и прогоняет допустимые цепочки на помеченных мьютексах в рантайме.
    {
        unsigned b_fin = 1u << GV_LOCK_FINISH;
        unsigned b_hit = 1u << GV_LOCK_HIT;
        unsigned b_chk = 1u << GV_LOCK_CHECKPOINT;
        unsigned b_sta = 1u << GV_LOCK_STAT;
        unsigned b_sts = 1u << GV_LOCK_STATUS;
        unsigned b_sch = 1u << GV_LOCK_SCHED;
        // EN: legal transitions | RU: допустимые переходы
        tcheck(gv_lock_order_ok(0, GV_LOCK_FINISH, 0) &&
               gv_lock_order_ok(0, GV_LOCK_HIT, 0) &&
               gv_lock_order_ok(0, GV_LOCK_CHECKPOINT, 0) &&
               gv_lock_order_ok(0, GV_LOCK_STAT, 0) &&
               gv_lock_order_ok(0, GV_LOCK_STATUS, 0) &&
               gv_lock_order_ok(0, GV_LOCK_SCHED, 0),
               "lockdbg: every lock is allowed standalone");
        tcheck(gv_lock_order_ok(b_hit, GV_LOCK_STAT, 0) &&
               gv_lock_order_ok(b_chk, GV_LOCK_STAT, 0) &&
               gv_lock_order_ok(b_sch, GV_LOCK_STAT, 0) &&
               gv_lock_order_ok(b_fin, GV_LOCK_CHECKPOINT, 0) &&
               gv_lock_order_ok(b_fin | b_chk, GV_LOCK_STAT, 0) &&
               gv_lock_order_ok(b_fin, GV_LOCK_STAT, 0),
               "lockdbg: documented nesting chains are allowed");
        // EN: illegal transitions | RU: запрещённые переходы
        tcheck(!gv_lock_order_ok(b_sta, GV_LOCK_HIT, 0) &&
               !gv_lock_order_ok(b_sta, GV_LOCK_CHECKPOINT, 0) &&
               !gv_lock_order_ok(b_sta, GV_LOCK_FINISH, 0) &&
               !gv_lock_order_ok(b_sta, GV_LOCK_STATUS, 0) &&
               !gv_lock_order_ok(b_sta, GV_LOCK_SCHED, 0),
               "lockdbg: stat_lock cannot nest any lock on normal paths");
        tcheck(!gv_lock_order_ok(b_sts, GV_LOCK_STAT, 0) &&
               !gv_lock_order_ok(b_sts, GV_LOCK_HIT, 0) &&
               !gv_lock_order_ok(b_sts, GV_LOCK_CHECKPOINT, 0) &&
               !gv_lock_order_ok(b_sts, GV_LOCK_FINISH, 0) &&
               !gv_lock_order_ok(b_sts, GV_LOCK_SCHED, 0) &&
               !gv_lock_order_ok(b_fin, GV_LOCK_STATUS, 0) &&
               !gv_lock_order_ok(b_hit, GV_LOCK_CHECKPOINT, 0) &&
               !gv_lock_order_ok(b_chk, GV_LOCK_FINISH, 0) &&
               !gv_lock_order_ok(b_sch, GV_LOCK_HIT, 0) &&
               !gv_lock_order_ok(b_sch, GV_LOCK_CHECKPOINT, 0) &&
               !gv_lock_order_ok(b_sch, GV_LOCK_FINISH, 0) &&
               !gv_lock_order_ok(b_hit, GV_LOCK_SCHED, 0) &&
               !gv_lock_order_ok(b_chk, GV_LOCK_SCHED, 0) &&
               !gv_lock_order_ok(b_fin, GV_LOCK_SCHED, 0),
               "lockdbg: status_lock is standalone and reversed orders are forbidden");
        tcheck(!gv_lock_order_ok(b_fin, GV_LOCK_FINISH, 0) &&
               !gv_lock_order_ok(b_hit, GV_LOCK_HIT, 0) &&
               !gv_lock_order_ok(b_chk, GV_LOCK_CHECKPOINT, 0) &&
               !gv_lock_order_ok(b_sta, GV_LOCK_STAT, 0) &&
               !gv_lock_order_ok(b_sts, GV_LOCK_STATUS, 0) &&
               !gv_lock_order_ok(b_sch, GV_LOCK_SCHED, 0),
               "lockdbg: recursive re-lock is forbidden for every lock");
        tcheck(gv_lock_order_ok(b_sta, GV_LOCK_STATUS, 1) &&
               gv_lock_order_ok(b_fin | b_chk | b_sta, GV_LOCK_STATUS, 1) &&
               !gv_lock_order_ok(b_sts, GV_LOCK_STATUS, 1) &&
               !gv_lock_order_ok(b_sts, GV_LOCK_STAT, 1),
               "lockdbg: fatal-hook path allows leaf status_lock beneath other locks");
        // EN: live runtime acquisitions on the real tagged mutexes
        // RU: живые захваты реальных помеченных мьютексов
        mutex_lock(&hit_lock);
        mutex_lock(&stat_lock);
        mutex_unlock(&stat_lock);
        mutex_unlock(&hit_lock);
        mutex_lock(&finish_lock);
        mutex_lock(&checkpoint_lock);
        mutex_lock(&stat_lock);
        mutex_unlock(&stat_lock);
        mutex_unlock(&checkpoint_lock);
        mutex_unlock(&finish_lock);
        tcheck(gv_lock_held_mask() == 0u,
               "lockdbg: legal runtime lock chains succeed with empty held mask afterwards");
    }

    // EN: 18. Non-ASCII checkpoint job_dir / target out rejection (docs/ui.md section 7.1,
    // EN: PR 1 item 11): verifies checkpoint_load preserves the raw values without mutating the
    // EN: file, and gpulock_path_ascii() rejects both non-ASCII job_dir and non-ASCII target out.
    // RU: 18. Отклонение не-ASCII job_dir / target out из checkpoint (docs/ui.md раздел 7.1,
    // RU: пункт 11 PR 1): проверяет, что checkpoint_load читает значения без изменения файла, а
    // RU: gpulock_path_ascii() отклоняет и не-ASCII job_dir, и не-ASCII target out.
    {
        char npath[4096];
        snprintf(npath, sizeof npath, "%s%cnonascii-ckpt.checkpoint", job_dir, PATH_SEP);
        if (ctrl_jd_valid && ctrl_absent(npath) && n_targets > 0) {
            char save_jd[4096], save_cp[4096];
            snprintf(save_jd, sizeof save_jd, "%s", job_dir);
            snprintf(save_cp, sizeof save_cp, "%s", det.checkpoint_path);
            // EN: craft a valid signed checkpoint with non-ASCII job_dir and non-ASCII target out
            // RU: создаём валидный подписанный checkpoint с не-ASCII job_dir и не-ASCII target out
            snprintf(job_dir, sizeof job_dir, "results/job-\xd0\xbf\xd0\xb0\xd0\xbf\xd0\xba\xd0\xb0");
            snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", npath);
            char save_out[4096];
            snprintf(save_out, sizeof save_out, "%s", targets[0].out_dir);
            int save_og = targets[0].out_given;
            snprintf(targets[0].out_dir, sizeof targets[0].out_dir, "results/out-\xd1\x86\xd0\xb5\xd0\xbb\xd1\x8c");
            targets[0].out_given = 1;
            int wrc = checkpoint_save();
            snprintf(job_dir, sizeof job_dir, "%s", save_jd);
            snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", save_cp);
            snprintf(targets[0].out_dir, sizeof targets[0].out_dir, "%s", save_out);
            targets[0].out_given = save_og;
            tcheck(wrc == 0, "checkpoint non-ASCII: signed fixture written");
            if (wrc == 0) {
                char *before = status_read_file(npath);
                struct Checkpoint in;
                char err[256];
                int lrc = checkpoint_load(npath, &in, err, sizeof err);
                tcheck(lrc == 0, "checkpoint non-ASCII: checkpoint_load reads the signed fixture");
                if (lrc == 0) {
                    tcheck(!gpulock_path_ascii(in.job_dir),
                           "checkpoint non-ASCII: non-ASCII job_dir rejected by gpulock_path_ascii");
                    tcheck(in.n_targets > 0 && !gpulock_path_ascii(in.targets[0].out),
                           "checkpoint non-ASCII: non-ASCII target out rejected by gpulock_path_ascii");
                    checkpoint_free(&in);
                }
                char *after = status_read_file(npath);
                tcheck(before && after && strcmp(before, after) == 0,
                       "checkpoint non-ASCII: checkpoint file remains untouched");
                free(before);
                free(after);
            }
            remove(npath);
            status_remove_tmp(job_dir, "nonascii-ckpt.checkpoint.tmp.");
        } else {
            printf("     non-ASCII checkpoint selftest: fixture skipped (job dir invalid or file exists)\n");
        }
    }

    // EN: 19. Direct child-process spawn via run_child_io (PR 0.1): verifies nonexistent binary
    // EN: failure, direct execution of gramvanity --pattern-info without a shell, and (when
    // EN: built) direct stdin/stdout pipe verification against verify-go/w5addr without MSYS2
    // EN: bash or scratch files.
    // RU: 19. Прямой запуск дочернего процесса через run_child_io (PR 0.1): проверяет отказ на
    // RU: несуществующем файле, прямой запуск gramvanity --pattern-info без shell и (если
    // RU: собран) прямой stdin/stdout-обмен с verify-go/w5addr без bash MSYS2 и временных файлов.
    {
        char out[4096];
        size_t olen = 0;
        int rc = 0;
        int sp = run_child_io("/nonexistent/gramvanity-missing-bin", NULL, NULL, 0,
                              out, sizeof out, &olen, 0, &rc);
        tcheck(sp == -1, "run_child_io: nonexistent executable returns -1");

        char self_exe[4096];
        tcheck(exe_path(self_exe, sizeof self_exe) == 0 && self_exe[0] != 0,
               "exe_path: resolves the running executable");
        const char *av_null[7] = {self_exe, "--pattern-info", "--target", "my \"target\" \\1\\", "--suffix", "777", NULL};
        sp = run_child_io(self_exe, av_null, NULL, 0, out, sizeof out, &olen, 5000, &rc);
        tcheck(sp == 0 && rc == 0 && olen > 0 && strstr(out, "\"ok\":true") != NULL &&
               strstr(out, "\"777\"") != NULL && strstr(out, "my \\\"target\\\" \\\\1\\\\") != NULL,
               "run_child_io: direct self --pattern-info preserves spaces, quotes and backslashes");

        // EN: Verify UTF-8 round-trip (CreateProcessW + CommandLineToArgvW on Windows) and
        // EN: fail-closed rejection of invalid UTF-8 sequences in argv on Windows.
        // RU: Проверяем UTF-8 round-trip (CreateProcessW + CommandLineToArgvW в Windows) и
        // RU: fail-closed отказ на некорректных UTF-8 байтах в argv в Windows.
        const char *utf8_label = "\xD0\x9F\xD0\xB0\xD1\x88\xD0\xB0"; // "Паша"
        const char *av_utf8[7] = {self_exe, "--pattern-info", "--target", utf8_label, "--suffix", "777", NULL};
        sp = run_child_io(self_exe, av_utf8, NULL, 0, out, sizeof out, &olen, 5000, &rc);
        tcheck(sp == 0 && rc == 0 && olen > 0 && strstr(out, "\"ok\":true") != NULL &&
               strstr(out, utf8_label) != NULL,
               "run_child_io: direct self --pattern-info preserves UTF-8 Cyrillic target label");
#ifdef _WIN32
        const char *av_bad_utf8[7] = {self_exe, "--pattern-info", "--target", "\xFF\xFE", "--suffix", "777", NULL};
        sp = run_child_io(self_exe, av_bad_utf8, NULL, 0, out, sizeof out, &olen, 5000, &rc);
        tcheck(sp == -1 && olen == 0,
               "run_child_io: invalid UTF-8 byte sequence in argv is rejected fail-closed on Windows");
#endif

        char big_in[4097];
        memset(big_in, 'a', sizeof big_in);
        sp = run_child_io(self_exe, av_null, big_in, sizeof big_in, out, sizeof out, &olen, 5000, &rc);
        tcheck(sp == -1 && olen == 0, "run_child_io: stdin_len > 4096 is rejected fail-closed");
        sp = run_child_io(self_exe, av_null, NULL, 16, out, sizeof out, &olen, 5000, &rc);
        tcheck(sp == -1 && olen == 0, "run_child_io: NULL stdin_data with non-zero len is rejected");

        char tiny[16];
        sp = run_child_io(self_exe, av_null, NULL, 0, tiny, sizeof tiny, &olen, 5000, &rc);
        tcheck(sp == 0 && rc == 0 && olen == sizeof tiny - 1 && tiny[sizeof tiny - 1] == 0 &&
               strncmp(tiny, "{\"ok\":true", 10) == 0,
               "run_child_io: small out_cap truncates cleanly and drains remaining stdout");

        char v_exe[4200];
#ifdef _WIN32
        snprintf(v_exe, sizeof v_exe, "%s%cverify-go%cw5addr.exe", root_dir, PATH_SEP, PATH_SEP);
#else
        snprintf(v_exe, sizeof v_exe, "%s%cverify-go%cw5addr", root_dir, PATH_SEP, PATH_SEP);
#endif
        FILE *vf = fopen(v_exe, "rb");
        if (vf) {
            fclose(vf);
            const char *v_av[2] = {v_exe, NULL};
            const char *req = "{\"words\":\"abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about\"}\n";
            sp = run_child_io(v_exe, v_av, req, strlen(req), out, sizeof out, &olen, 0, &rc);
            tcheck(sp == 0 && rc == 0 &&
                   strstr(out, "\"uq\":\"UQBHyu-oZVDHRYQ1-rKlGqpHy5yAqanPBirEQNMNOmfHLtaT\"") != NULL &&
                   strstr(out, "\"as\":\"bip39\"") != NULL,
                   "run_child_io: direct w5addr stdin/stdout pipe verifies known vector");
        } else {
            printf("     run_child_io w5addr selftest: fixture skipped (w5addr binary not built)\n");
        }
    }

    // EN: 20. Dynamic OpenCL loader (PR 0.2): verifies dynlib_open failure, missing-library
    // EN: probe failure, and incomplete-symbol rejection against an unrelated system library
    // EN: without requiring an OpenCL runtime or GPU.
    // RU: 20. Динамический загрузчик OpenCL (PR 0.2): проверяет отказ dynlib_open, отказ
    // RU: ocl_probe_library на несуществующей библиотеке и отклонение посторонней системной
    // RU: библиотеки с неполным набором символов без требования рантайма OpenCL или GPU.
    {
        char oerr[256];
        tcheck(dynlib_open("/nonexistent/gramvanity-missing-lib.so") == NULL,
               "dynlib: missing library returns NULL");
        tcheck(ocl_probe_library("", oerr, sizeof oerr) == 0 && oerr[0] != 0,
               "ocl_loader: empty library name fails with diagnostic");
        tcheck(ocl_probe_library("/nonexistent/libOpenCL-missing.so", oerr, sizeof oerr) == 0 && oerr[0] != 0,
               "ocl_loader: missing library fails with diagnostic");
#ifdef _WIN32
        const char *unrelated = "kernel32.dll";
#else
        const char *unrelated = "libc.so.6";
#endif
        dynlib_t probe_h = dynlib_open(unrelated);
        if (probe_h) {
            dynlib_close(probe_h);
            tcheck(ocl_probe_library(unrelated, oerr, sizeof oerr) == 0 &&
                   strstr(oerr, "missing required OpenCL 1.2 symbol") != NULL,
                   "ocl_loader: library missing OpenCL 1.2 symbols is rejected cleanly");
        } else {
            printf("     ocl_loader unrelated-lib selftest: fixture skipped (%s not loadable)\n", unrelated);
        }
    }

    // EN: 21. F2 cursor synchronization stress test (PR 0.3): concurrent det_alloc/det_commit
    // EN: against checkpoint_save() and stat_lock reads under GV_LOCK_DEBUG.
    // RU: 21. Стресс-тест синхронизации курсоров F2 (PR 0.3): конкурентные det_alloc/det_commit
    // RU: против checkpoint_save() и чтений под stat_lock при GV_LOCK_DEBUG.
    {
        char f2path[4096];
        snprintf(f2path, sizeof f2path, "%s%cf2-stress.checkpoint", job_dir, PATH_SEP);
        if (ctrl_jd_valid && ctrl_absent(f2path) && n_targets > 0) {
            char save_cp[4096];
            snprintf(save_cp, sizeof save_cp, "%s", det.checkpoint_path);
            int save_en = det.enabled, save_he = det.has_end, save_mode = opt.mode, save_net = opt.testnet;
            int save_iv = opt.checkpoint_interval, save_dump = opt.dump;
            double save_bench = opt.bench, save_ls;
            uint64_t save_st, save_cu, save_nx, save_s1, save_end;

            mutex_lock(&stat_lock);
            save_st = det.start; save_cu = det.cursor; save_nx = det.next;
            save_s1 = det.s1_next; save_end = det.end; save_ls = det.last_save;
            det.enabled = 1;
            det.start = det.cursor = det.next = det.s1_next = 0;
            det.has_end = 0;
            det.end = 0;
            det.last_save = 0;
            mutex_unlock(&stat_lock);
            opt.mode = BIP12;
            opt.testnet = 0;
            opt.checkpoint_interval = 0; // EN: also exercises concurrent autosave from tid 0 | RU: проверяет и конкурентный autosave из tid 0
            opt.dump = 0;
            opt.bench = 0;
            snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", f2path);

            F2StressCtx f2 = {0, 1, 0};
            parallel(2, f2_stress_fn, &f2);

            struct Checkpoint in;
            char err[256] = "";
            int lrc = checkpoint_load(f2path, &in, err, sizeof err);
            tcheck(f2.mono_ok && f2.save_fails == 0 && lrc == 0 &&
                   in.next == 6400 && in.s1_next == 6400 &&
                   gv_lock_held_mask() == 0u,
                   "F2 stress: concurrent cursor commits and checkpoint saves stay monotonic and valid");
            if (lrc == 0) checkpoint_free(&in);

            remove(f2path);
            status_remove_tmp(job_dir, "f2-stress.checkpoint.tmp.");
            mutex_lock(&stat_lock);
            det.enabled = save_en;
            det.start = save_st;
            det.cursor = save_cu;
            det.next = save_nx;
            det.s1_next = save_s1;
            det.has_end = save_he;
            det.end = save_end;
            det.last_save = save_ls;
            mutex_unlock(&stat_lock);
            opt.mode = save_mode;
            opt.testnet = save_net;
            opt.checkpoint_interval = save_iv;
            opt.dump = save_dump;
            opt.bench = save_bench;
            snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", save_cp);
        } else {
            printf("     F2 stress selftest: fixture skipped (job dir invalid or file exists)\n");
        }
    }
    // EN: 22. address form "both" (UQ/EQ on mainnet, 0Q/kQ on testnet)
    // RU: 22. форма адреса "both" (UQ/EQ в mainnet, 0Q/kQ в testnet)
    {
        int sv_mode = opt.mode, sv_form = opt.form, sv_net = opt.testnet;
        int sv_verify = opt.verify, sv_dump = opt.dump;
        int sv_en = det.enabled;
        int sv_hits = hits_found, sv_ver = verified, sv_skip = skipped;
        int sv_nhf = n_hit_files, sv_uhp = unverified_hint_printed;
        double sv_ls;
        char sv_cp[4096];
        snprintf(sv_cp, sizeof sv_cp, "%s", det.checkpoint_path);
        mutex_lock(&stat_lock);
        sv_ls = det.last_save;
        mutex_unlock(&stat_lock);
        int sv_nt = n_targets;
        Target *sv_t = sv_nt > 0 ? malloc((size_t)sv_nt * sizeof *sv_t) : NULL;
        if (sv_t) memcpy(sv_t, targets, (size_t)sv_nt * sizeof *sv_t);

        opt.testnet = 0; opt.form = FORM_UQ;
        tcheck(!strcmp(form_id(), "uq") && !strcmp(form_name(), "UQ"), "form: mainnet uq label/id");
        opt.form = FORM_EQ;
        tcheck(!strcmp(form_id(), "eq") && !strcmp(form_name(), "EQ"), "form: mainnet eq label/id");
        opt.form = FORM_BOTH;
        tcheck(!strcmp(form_id(), "both") && !strcmp(form_name(), "UQ/EQ"), "form: mainnet both label/id");
        opt.testnet = 1; opt.form = FORM_UQ;
        tcheck(!strcmp(form_id(), "uq") && !strcmp(form_name(), "0Q"), "form: testnet uq label/id");
        opt.form = FORM_EQ;
        tcheck(!strcmp(form_id(), "eq") && !strcmp(form_name(), "kQ"), "form: testnet eq label/id");
        opt.form = FORM_BOTH;
        tcheck(!strcmp(form_id(), "both") && !strcmp(form_name(), "0Q/kQ"), "form: testnet both label/id");
        tcheck(form_from_flags(0) == FORM_UQ && form_from_flags(1) == FORM_EQ &&
               form_from_flags(4) == FORM_BOTH && !strcmp(form_id_from_flags(4), "both") &&
               !strcmp(form_name_from_flags(4), "UQ/EQ") && !strcmp(form_name_from_flags(6), "0Q/kQ"),
               "form: flag decoding helpers");

        // EN: Verify GF(2) CRC16 XOR constant (0x5dc5) -> exact 6-bit Base64url masks 0x05, 0x37, 0x05
        // RU: Проверка XOR-константы CRC16 (0x5dc5) -> точные 6-битные маски Base64url 0x05, 0x37, 0x05
        static const char B64_T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        uint8_t fid[32];
        for (int i = 0; i < 32; i++) fid[i] = (uint8_t)(i * 7 + 3);
        char fu[49], fe[49];
        int tail_ok = 1;
        opt.testnet = 0;
        friendly(fid, 0, fu);
        friendly(fid, 1, fe);
        for (int p = 45; p <= 47; p++) {
            const char *pu = strchr(B64_T, fu[p]), *pe = strchr(B64_T, fe[p]);
            int want = (p == 46) ? 0x37 : 0x05;
            if (!pu || !pe || (((pu - B64_T) ^ (pe - B64_T)) != want)) tail_ok = 0;
        }
        tcheck(strncmp(fu, "UQ", 2) == 0 && strncmp(fe, "EQ", 2) == 0 &&
               memcmp(fu + 1, fe + 1, 44) == 0 && tail_ok,
               "form: mainnet UQ/EQ share chars 1..44 and CRC tail XORs are 0x05/0x37/0x05");
        tail_ok = 1;
        opt.testnet = 1;
        friendly(fid, 0, fu);
        friendly(fid, 1, fe);
        for (int p = 45; p <= 47; p++) {
            const char *pu = strchr(B64_T, fu[p]), *pe = strchr(B64_T, fe[p]);
            int want = (p == 46) ? 0x37 : 0x05;
            if (!pu || !pe || (((pu - B64_T) ^ (pe - B64_T)) != want)) tail_ok = 0;
        }
        tcheck(strncmp(fu, "0Q", 2) == 0 && strncmp(fe, "kQ", 2) == 0 &&
               memcmp(fu + 1, fe + 1, 44) == 0 && tail_ok,
               "form: testnet 0Q/kQ share chars 1..44 and CRC tail XORs are 0x05/0x37/0x05");

        // EN: Probability math: prefix-only = 1x, literal suffix = 2x, full-alphabet = 1.0, AND/OR
        // RU: Вероятности: только префикс = 1x, литеральный суффикс = 2x, полный алфавит = 1.0, AND/OR
        opt.testnet = 0; opt.mode = TG;
        n_targets = 0;
        Target *bp = new_target();
        target_add_patterns(bp, 1, "ATON");
        target_compile(bp);
        double p1 = target_probability_ex(bp, 0), p2 = target_probability_ex(bp, 1);
        tcheck(fabs(p1 - p2) < 1e-18, "form both: prefix-only probability stays 1x");

        n_targets = 0;
        Target *bs = new_target();
        target_add_patterns(bs, 0, "HELLO");
        target_compile(bs);
        p1 = target_probability_ex(bs, 0);
        p2 = target_probability_ex(bs, 1);
        tcheck(fabs(p2 - 2.0 * p1) < 1e-18, "form both: literal suffix probability is exact 2x");

        n_targets = 0;
        Target *bf = new_target();
        target_add_patterns(bf, 0, "[A-Za-z0-9_-]");
        target_compile(bf);
        p2 = target_probability_ex(bf, 1);
        tcheck(fabs(p2 - 1.0) < 1e-15, "form both: full-alphabet suffix probability is exact 1.0");

        // EN: Partial overlap in pattern_overlap_both(): pos 47 mask 0x05, pos 46 mask 0x37
        // RU: Частичное перекрытие в pattern_overlap_both(): поз. 47 маска 0x05, поз. 46 маска 0x37
        n_targets = 0;
        Target *bo1 = new_target();
        target_add_patterns(bo1, 0, "[AF]"); // A(0)^0x05=F(5): 100% overlap
        target_compile(bo1);
        p1 = target_probability_ex(bo1, 0);
        p2 = target_probability_ex(bo1, 1);
        tcheck(fabs(p2 - p1) < 1e-18 && fabs(p2 - (2.0 / 64.0)) < 1e-18,
               "form both: [AF] at pos 47 has full overlap (1x)");

        n_targets = 0;
        Target *bo2 = new_target();
        target_add_patterns(bo2, 0, "[ABF]"); // A/F overlap (2/64), B(1)^5=E(4) disjoint -> 4/64
        target_compile(bo2);
        p2 = target_probability_ex(bo2, 1);
        tcheck(fabs(p2 - (4.0 / 64.0)) < 1e-18,
               "form both: [ABF] at pos 47 has partial overlap (4/64)");

        n_targets = 0;
        Target *bo3 = new_target();
        target_add_patterns(bo3, 0, "[AB3][AF]"); // pos 46: A(0)^0x37=3(55) overlap 2/64; pos 47: 2/64
        target_compile(bo3);
        p2 = target_probability_ex(bo3, 1);
        tcheck(fabs(p2 - (8.0 / 4096.0)) < 1e-18,
               "form both: [AB3][AF] at pos 46-47 has partial overlap (8/4096)");

        n_targets = 0;
        Target *bc = new_target();
        target_add_patterns(bc, 1, "A");
        target_add_patterns(bc, 0, "HELLO");
        target_compile(bc);
        p1 = target_probability_ex(bc, 0);
        p2 = target_probability_ex(bc, 1);
        tcheck(fabs(p2 - 2.0 * p1) < 1e-18, "form both: AND prefix+literal-suffix is exact 2x");

        bc->match_or = 1;
        double pp = 0.25; // prefix "A" = 1/4
        double ps = 1.0 / (64.0 * 64.0 * 64.0 * 64.0 * 64.0);
        double exp_or = pp + 2.0 * ps - pp * 2.0 * ps;
        tcheck(fabs(target_probability_ex(bc, 1) - exp_or) < 1e-15,
               "form both: OR prefix+literal-suffix matches formula");

        // EN: --all-patterns under both: prefix counted once, overlapping suffix counted once
        // RU: --all-patterns в режиме both: префикс и перекрывающийся суффикс считаются по одному разу
        opt.testnet = 0;
        friendly(fid, 0, fu);
        friendly(fid, 1, fe);
        n_targets = 0;
        Target *bap = new_target();
        bap->count_given = 1; bap->count = 1; bap->all_patterns = 1;
        char sfx_u[5], sfx_e[5], pfx_u[5];
        memcpy(sfx_u, fu + 44, 4); sfx_u[4] = 0;
        memcpy(sfx_e, fe + 44, 4); sfx_e[4] = 0;
        memcpy(pfx_u, fu + 2, 4); pfx_u[4] = 0;
        target_add_patterns(bap, 1, pfx_u);
        target_add_patterns(bap, 0, sfx_u);
        target_add_patterns(bap, 0, sfx_e);
        target_compile(bap);
        mutex_lock(&stat_lock);
        int bap_fills = target_fills_pattern_locked(bap, fu) || target_fills_pattern_locked(bap, fe);
        target_count_pattern_hits_locked_both(bap, fu, fe);
        int bap_done = target_done_locked(bap);
        uint64_t ph0 = bap->pre_hits[0], sh0 = bap->suf_hits[0], sh1 = bap->suf_hits[1];
        mutex_unlock(&stat_lock);
        tcheck(bap_fills && bap_done && ph0 == 1 && sh0 == 1 && sh1 == 1,
               "form both: all-patterns counts prefix once and both UQ/EQ suffixes once each");

        // EN: targets_have_suffix() reports 0 for prefix-only after build, 1 with suffixes
        // RU: targets_have_suffix() возвращает 0 для только-префиксов после сборки и 1 с суффиксами
        n_targets = 0;
        Target *po = new_target();
        target_add_patterns(po, 1, "ATON");
        target_compile(po);
        targets_match_build();
        int has_suf_po = targets_have_suffix();
        target_add_patterns(po, 0, "ZZ");
        target_compile(po);
        targets_match_build();
        int has_suf_yes = targets_have_suffix();
        tcheck(!has_suf_po && has_suf_yes, "form both: targets_have_suffix() reflects compiled matcher");

        // EN: checkpoint round-trip for form = both, conflict checks, and fix normalization
        // RU: round-trip checkpoint для form = both, проверки конфликтов и нормализация fix
        {
            char bp1[4200], bp2[4200], bp3[4200], cerr[256] = "";
            snprintf(bp1, sizeof bp1, "%s%cselftest-both.checkpoint", job_dir, PATH_SEP);
            snprintf(bp2, sizeof bp2, "%s%cselftest-both-bad.checkpoint", job_dir, PATH_SEP);
            snprintf(bp3, sizeof bp3, "%s%cselftest-both-fix.checkpoint", job_dir, PATH_SEP);
            remove(bp1); remove(bp2); remove(bp3);
            opt.mode = TG; opt.form = FORM_BOTH; opt.testnet = 0;
            n_targets = 0;
            Target *bt = new_target();
            snprintf(bt->name, sizeof bt->name, "B");
            target_add_patterns(bt, 0, "HELLO");
            target_compile(bt);
            snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", bp1);
            int sv_en = det.enabled; det.enabled = 1;
            int src = checkpoint_save();
            det.enabled = sv_en;
            struct Checkpoint cin;
            int lrc = checkpoint_load(bp1, &cin, cerr, sizeof cerr);
            tcheck(src == 0 && lrc == 0 && (cin.flags & 4u) && !(cin.flags & 1u) &&
                   form_from_flags(cin.flags) == FORM_BOTH && form_from_flags(cin.flags) != FORM_UQ,
                   "form both: checkpoint saves and reloads with form = both");
            if (lrc == 0) checkpoint_free(&cin);

            // EN: merge refuses to mix both and uq
            // RU: merge отклоняет смешивание both и uq
            struct Checkpoint mout;
            int drp = 0, ren = 0;
            const char *m_both[2] = {bp1, bp1};
            int m_ok = checkpoint_merge_build(m_both, 2, &mout, &drp, &ren, cerr, sizeof cerr);
            tcheck(m_ok == 0 && (mout.flags & 4u), "form both: checkpoint merge accepts two both files");
            if (m_ok == 0) checkpoint_free(&mout);

            opt.form = FORM_UQ;
            snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", bp3);
            det.enabled = 1;
            checkpoint_save();
            det.enabled = sv_en;
            const char *m_mix[2] = {bp1, bp3};
            int m_bad = checkpoint_merge_build(m_mix, 2, &mout, &drp, &ren, cerr, sizeof cerr);
            tcheck(m_bad != 0, "form both: checkpoint merge rejects mixing both and uq");

            // EN: job_dir_from_checkpoint derives folder from resume_path when job_dir is empty (merged checkpoints)
            // RU: job_dir_from_checkpoint берёт папку из resume_path при пустом job_dir (объединённые чекпоинты)
            {
                char sv_jd[4096];
                snprintf(sv_jd, sizeof sv_jd, "%s", job_dir);
                int sv_og = opt.out_given;
                opt.out_given = 0;
                struct Checkpoint empty_jd;
                memset(&empty_jd, 0, sizeof empty_jd);
                job_dir_from_checkpoint(&empty_jd, "/tmp/job-merged/job.checkpoint");
                tcheck(!strcmp(job_dir, "/tmp/job-merged"), "job_dir_from_checkpoint: POSIX resume_path");
#ifdef _WIN32
                job_dir_from_checkpoint(&empty_jd, "D:\\jobs\\job-merged-1\\job.checkpoint");
                tcheck(!strcmp(job_dir, "D:\\jobs\\job-merged-1"), "job_dir_from_checkpoint: Windows backslash resume_path");
                job_dir_from_checkpoint(&empty_jd, "C:\\job.checkpoint");
                tcheck(!strcmp(job_dir, "C:\\"), "job_dir_from_checkpoint: Windows drive root resume_path");
#endif
                snprintf(job_dir, sizeof job_dir, "%s", sv_jd);
                opt.out_given = sv_og;
            }

            // EN: reject simultaneous bounceable + form in one file
            // RU: отказ при одновременных bounceable и form в одном файле
            FILE *fp = fopen(bp2, "wb");
            if (fp) {
                fputs("format = gramvanity-checkpoint\nversion = 1\nmode = tg-wallet\n"
                      "bounceable = no\nform = both\nnet = mainnet\n"
                      "start = 0\nnext = 0\ns1_next = 0\nend = 0\n"
                      "done = 0\nunique_hits = 0\nverified = 0\n"
                      "key = 0000000000000000000000000000000000000000000000000000000000000000\n"
                      "[target]\nname = T\nsuffix = HELLO\nsuffix_hits = 0\n", fp);
                fclose(fp);
                struct Checkpoint fix_cp;
                int c_bad = checkpoint_fix(bp2, &fix_cp, cerr, sizeof cerr);
                if (c_bad == 0) checkpoint_free(&fix_cp);
                tcheck(c_bad != 0, "form both: checkpoint rejects bounceable + form together");
            }

            // EN: reject form inside [target] section
            // RU: отказ при указании form внутри секции [target]
            fp = fopen(bp2, "wb");
            if (fp) {
                fputs("format = gramvanity-checkpoint\nversion = 1\nmode = tg-wallet\n"
                      "bounceable = no\nnet = mainnet\n"
                      "start = 0\nnext = 0\ns1_next = 0\nend = 0\n"
                      "done = 0\nunique_hits = 0\nverified = 0\n"
                      "key = 0000000000000000000000000000000000000000000000000000000000000000\n"
                      "[target]\nname = T\nform = both\nsuffix = HELLO\nsuffix_hits = 0\n", fp);
                fclose(fp);
                struct Checkpoint fix_cp;
                int t_bad = checkpoint_fix(bp2, &fix_cp, cerr, sizeof cerr);
                if (t_bad == 0) checkpoint_free(&fix_cp);
                tcheck(t_bad != 0, "form both: checkpoint rejects form inside [target]");
            }

            // EN: checkpoint_fix accepts hand-edited form = both and preserves form = both
            // RU: checkpoint_fix принимает form = both и сохраняет form = both
            fp = fopen(bp2, "wb");
            if (fp) {
                fputs("format = gramvanity-checkpoint\nversion = 1\nmode = tg-wallet\n"
                      "form = both\nnet = mainnet\n"
                      "start = 0\nnext = 0\ns1_next = 0\nend = 0\n"
                      "done = 0\nunique_hits = 0\nverified = 0\n"
                      "key = 0000000000000000000000000000000000000000000000000000000000000000\n"
                      "[target]\nname = T\nsuffix = HELLO\nsuffix_hits = 0\n", fp);
                fclose(fp);
                struct Checkpoint fix_cp;
                int fb_ok = checkpoint_fix(bp2, &fix_cp, cerr, sizeof cerr);
                int fb_flag = (fb_ok == 0 && (fix_cp.flags & 4u) && !(fix_cp.flags & 1u));
                if (fb_ok == 0) checkpoint_free(&fix_cp);
                tcheck(fb_flag, "form both: checkpoint_fix accepts hand-edited form = both");
            }

            // EN: checkpoint_fix accepts hand-edited form = uq and normalizes to bounceable = no
            // RU: checkpoint_fix принимает form = uq и нормализует обратно к bounceable = no
            fp = fopen(bp2, "wb");
            if (fp) {
                fputs("format = gramvanity-checkpoint\nversion = 1\nmode = tg-wallet\n"
                      "form = uq\nnet = mainnet\n"
                      "start = 0\nnext = 0\ns1_next = 0\nend = 0\n"
                      "done = 0\nunique_hits = 0\nverified = 0\n"
                      "key = 0000000000000000000000000000000000000000000000000000000000000000\n"
                      "[target]\nname = T\nsuffix = HELLO\nsuffix_hits = 0\n", fp);
                fclose(fp);
                struct Checkpoint fix_cp;
                int f_ok = checkpoint_fix(bp2, &fix_cp, cerr, sizeof cerr);
                tcheck(f_ok == 0, "form both: checkpoint_fix accepts hand-edited form = uq");
                if (f_ok == 0) {
                    checkpoint_free(&fix_cp);
                    FILE *rf = fopen(bp2, "rb");
                    char buf[2048] = "";
                    if (rf) { size_t nr = fread(buf, 1, sizeof buf - 1, rf); buf[nr] = 0; fclose(rf); }
                    tcheck(strstr(buf, "\nbounceable") != NULL && strstr(buf, "= no") != NULL &&
                           strstr(buf, "\nform ") == NULL && strstr(buf, "\nform=") == NULL,
                           "form both: checkpoint_fix normalizes form = uq to bounceable = no");
                }
            }
            remove(bp1); remove(bp2); remove(bp3);
        }

        // EN: Direct matched form output checks (--all-patterns EQ-only and CPU mismatch -> none)
        // RU: Прямая проверка вывода matched form (--all-patterns только EQ и расхождение CPU -> none)
        {
            int idx12[12] = {0};
            char ph12[256];
            size_t pl12 = phrase_bytes(idx12, 12, ph12);
            uint8_t priv12[32], pub12[32], id12[32], pub_bad[32];
            opt.mode = TG; opt.form = FORM_BOTH; opt.testnet = 0; opt.verify = 0; opt.dump = 0;
            det.enabled = 0;
            bip39_key(ph12, pl12, priv12);
            ed25519_public(priv12, pub12);
            account_id_for_mode(pub12, id12);
            friendly(id12, 0, fu);
            friendly(id12, 1, fe);
            char su[5], se[5];
            memcpy(su, fu + 44, 4); su[4] = 0;
            memcpy(se, fe + 44, 4); se[4] = 0;

            n_targets = 0;
            Target *ht = new_target();
            snprintf(ht->name, sizeof ht->name, "MF1");
            snprintf(ht->out_dir, sizeof ht->out_dir, "%s", job_dir);
            ht->count_given = 1; ht->count = 1; ht->all_patterns = 1;
            target_add_patterns(ht, 0, su);
            target_add_patterns(ht, 0, se);
            target_compile(ht);
            ht->suf_hits[0] = 1; // UQ suffix already full; only EQ suffix is still needed
            ht->suf_hits[1] = 0;
            targets_match_build();
            int prev_nhf = n_hit_files;
            finish(idx12, 12, priv12, pub12, 0);
            int mf_eq_ok = 0;
            if (n_hit_files > prev_nhf) {
                char hfpath[300];
                snprintf(hfpath, sizeof hfpath, "%s", hit_files[n_hit_files - 1]);
                FILE *rf = fopen(hfpath, "rb");
                char buf[4096] = "";
                if (rf) { size_t nr = fread(buf, 1, sizeof buf - 1, rf); buf[nr] = 0; fclose(rf); }
                mf_eq_ok = strstr(buf, "\nmatched form: EQ\n") != NULL;
                remove(hfpath);
            }
            tcheck(mf_eq_ok, "form both: all-patterns hit file reports matched form: EQ (not UQ+EQ)");

            // Mismatch path: GPU pub differs from CPU pub so neither form matches after re-derivation
            memcpy(pub_bad, pub12, 32);
            pub_bad[0] ^= 0xff;
            uint8_t id_bad[32];
            char fu_bad[49], su_bad[5];
            account_id_for_mode(pub_bad, id_bad);
            friendly(id_bad, 0, fu_bad);
            memcpy(su_bad, fu_bad + 44, 4); su_bad[4] = 0;
            n_targets = 0;
            Target *hm = new_target();
            snprintf(hm->name, sizeof hm->name, "MF2");
            snprintf(hm->out_dir, sizeof hm->out_dir, "%s", job_dir);
            target_add_patterns(hm, 0, su_bad);
            target_compile(hm);
            targets_match_build();
            prev_nhf = n_hit_files;
            finish(idx12, 12, priv12, pub_bad, 0);
            int mf_none_ok = 0;
            if (n_hit_files > prev_nhf) {
                char hfpath[300];
                snprintf(hfpath, sizeof hfpath, "%s", hit_files[n_hit_files - 1]);
                FILE *rf = fopen(hfpath, "rb");
                char buf[4096] = "";
                if (rf) { size_t nr = fread(buf, 1, sizeof buf - 1, rf); buf[nr] = 0; fclose(rf); }
                mf_none_ok = strstr(buf, "\nmatched form: none\n") != NULL;
                remove(hfpath);
            }
            tcheck(mf_none_ok, "form both: mismatch hit file reports matched form: none");
            crypto_wipe(priv12, sizeof priv12);
            crypto_wipe(ph12, sizeof ph12);
        }

        // EN: Restore every mutated global so later selftest blocks see untouched state
        // RU: Восстанавливаем все изменённые глобалы, чтобы следующие блоки видели исходное состояние
        if (sv_t) {
            memcpy(targets, sv_t, (size_t)sv_nt * sizeof *sv_t);
            free(sv_t);
        }
        n_targets = sv_nt;
        targets_match_build();
        snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", sv_cp);
        det.enabled = sv_en;
        mutex_lock(&stat_lock);
        det.last_save = sv_ls;
        hits_found = sv_hits; verified = sv_ver; skipped = sv_skip;
        n_hit_files = sv_nhf; unverified_hint_printed = sv_uhp;
        mutex_unlock(&stat_lock);
        opt.mode = sv_mode; opt.form = sv_form; opt.testnet = sv_net;
        opt.verify = sv_verify; opt.dump = sv_dump;
    }

    // EN: Native CPU backend and SIMD SHA-512 verification (PR 1.2): compare every compiled
    // EN: and CPUID-supported SIMD path bit-for-bit against Monocypher cpu_pbkdf2() on keys
    // EN: spanning 40..200 bytes (including >128B pre-hashed keys) and all three salts.
    // RU: Проверка нативного CPU-бэкенда и SIMD SHA-512 (PR 1.2): побитовая сверка каждого
    // RU: доступного по CPUID SIMD-пути с эталонным cpu_pbkdf2() (Monocypher) на ключах
    // RU: длиной 40..200 байт (включая >128 байт) и всех трёх солях.
    {
        // EN: 13 candidates exercise AVX-512F's 8 + 4 + 1 tiered tails in a single call.
        // RU: 13 кандидатов покрывают все уровни хвостов AVX-512F (8 + 4 + 1) за один вызов.
        enum { SIMD_N = 13 };
        static const size_t boundary_lens[SIMD_N] = {
            40, 63, 64, 127, 128, 129, 150, 175, 199, 200, 55, 111, 160
        };
        uint8_t pws[SIMD_N][200];
        size_t lens[SIMD_N];
        uint64_t keys[SIMD_N * 16];
        uint64_t out_simd[SIMD_N * 8];
        uint64_t salt_m[16], salt_tv[16], salt_td[16];
        salt_block(SALT_MNEMONIC, 8, salt_m);
        salt_block(SALT_TON_VERSION, 16, salt_tv);
        salt_block(SALT_TON_DEFAULT, 16, salt_td);
        for (int i = 0; i < SIMD_N; i++) {
            lens[i] = boundary_lens[i];
            random_bytes(pws[i], lens[i]);
            key_block(pws[i], lens[i], keys + (size_t)i * 16);
        }
        struct { const uint64_t *sb; const uint8_t *raw; size_t slen; uint32_t iters; const char *name; } salts[3] = {
            {salt_m,  SALT_MNEMONIC,    8,  2048,            "mnemonic"},
            {salt_tv, SALT_TON_VERSION, 16, TON_BASIC_ITERS, "ton-version"},
            {salt_td, SALT_TON_DEFAULT, 16, 17,              "ton-default"},
        };
        uint32_t mask = sha512_simd_available_mask();
        tcheck((mask & (1u << SHA512_SIMD_SCALAR)) != 0, "cpu simd: scalar path available");
        int cancel_all_ok = 1;
        for (int k = 0; k < 4; k++) {
            if (!(mask & (1u << (unsigned)k))) continue;
            Sha512SimdKind kind = (Sha512SimdKind)k;
            int all_ok = 1;
            for (int si = 0; si < 3; si++) {
                int rc = pbkdf2_sha512_dispatch(kind, keys, SIMD_N, salts[si].sb,
                                                salts[si].iters, 700, NULL, out_simd);
                if (rc != 0) { all_ok = 0; break; }
                for (int i = 0; i < SIMD_N; i++) {
                    uint8_t ref[64], got[64];
                    cpu_pbkdf2(pws[i], lens[i], salts[si].raw, salts[si].slen, salts[si].iters, ref);
                    words_to_bytes(out_simd + (size_t)i * 8, 8, got);
                    if (memcmp(ref, got, 64) != 0) { all_ok = 0; break; }
                }
                if (!all_ok) break;
            }
            char msg[128];
            snprintf(msg, sizeof msg, "cpu simd: %s matches Monocypher across 3 salts (40..200B boundary keys, n=%d)",
                     sha512_simd_name(kind), SIMD_N);
            tcheck(all_ok, msg);
            volatile sig_atomic_t cancel = 1;
            if (pbkdf2_sha512_dispatch(kind, keys, SIMD_N, salt_m, 1, 64, &cancel, out_simd) != GV_JOB_CANCELLED ||
                pbkdf2_sha512_dispatch(kind, keys, SIMD_N, salt_m, 2048, 64, &cancel, out_simd) != GV_JOB_CANCELLED)
                cancel_all_ok = 0;
        }
        tcheck(cancel_all_ok, "cpu simd: cancel flag interrupts PBKDF2 cleanly on all paths (iters=1 and 2048)");
        // EN: Check slip10_words() against cpu_slip10()
        // RU: Проверяем slip10_words() против cpu_slip10()
        {
            uint8_t seed_ref[64], priv_ref[32], priv_got[32];
            uint64_t seed_w[8], mkey_kb[16], mkey_st[16], priv_w[4];
            random_bytes(seed_ref, 64);
            for (int w = 0; w < 8; w++) {
                uint64_t v = 0;
                for (int b = 0; b < 8; b++) v = (v << 8) | seed_ref[w * 8 + b];
                seed_w[w] = v;
            }
            key_block((const uint8_t *)"ed25519 seed", 12, mkey_kb);
            sha512_hmac_precompute(mkey_kb, mkey_st);
            slip10_words(seed_w, mkey_st, priv_w);
            words_to_bytes(priv_w, 4, priv_got);
            cpu_slip10(seed_ref, priv_ref);
            tcheck(memcmp(priv_ref, priv_got, 32) == 0, "cpu simd: slip10_words matches cpu_slip10");
        }
        // EN: End-to-end backend_cpu vtable + full self_test()
        // RU: Сквозной тест backend_cpu vtable + полный self_test()
        {
            char diag[128] = "", cerr[256] = "";
            BackendDeviceDesc cdev;
            int ncpu = g_backend_cpu.enumerate(&cdev, 1);
            tcheck(g_backend_cpu.probe(diag, sizeof diag) == 1 && ncpu == 1 &&
                   cdev.backend == BACKEND_CPU && cdev.kind == DEV_TYPE_CPU,
                   "backend_cpu: probe and enumerate return Host CPU");
            ComputeContext *cctx = ncpu == 1 ? g_backend_cpu.ctx_create(&cdev, 2, cerr, sizeof cerr) : NULL;
            tcheck(cctx != NULL, "backend_cpu: ctx_create succeeds");
            if (cctx) {
                uint32_t init_n = 0, max_n = 0;
                g_backend_cpu.batch_bounds(cctx, TG, &init_n, &max_n);
                tcheck(init_n >= 256 && init_n <= 512 && max_n == 8192,
                       "backend_cpu: batch_bounds keeps CPU batches responsive");
                self_test(&g_backend_cpu, cctx);
                tcheck(1, "backend_cpu: full self_test() passed");
                g_backend_cpu.ctx_destroy(cctx);
            }
        }
    }

    // EN: CUDA Driver API loader negative tests (GPU-free, PR 1.3).
    // RU: Негативные тесты загрузчика CUDA Driver API (без GPU, PR 1.3).
    {
        char cerr[256] = "";
        tcheck(cuda_probe_library("", cerr, sizeof cerr) == 0 && cerr[0] != 0,
               "cuda_loader: empty library name fails with diagnostic");
        cerr[0] = 0;
        tcheck(cuda_probe_library("gramvanity_nonexistent_cuda_lib.dll", cerr, sizeof cerr) == 0 && cerr[0] != 0,
               "cuda_loader: missing library fails with diagnostic");
        cerr[0] = 0;
#ifdef _WIN32
        tcheck(cuda_probe_library("kernel32.dll", cerr, sizeof cerr) == 0 && strstr(cerr, "missing required symbol") != NULL,
               "cuda_loader: library missing CUDA symbols is rejected cleanly");
#else
        tcheck(cuda_probe_library("libc.so.6", cerr, sizeof cerr) == 0 && cerr[0] != 0,
               "cuda_loader: library missing CUDA symbols is rejected cleanly");
#endif
    }

    // EN: Physical device deduplication, scoring and probe JSON parser tests (PR 1.4).
    // RU: Тесты дедупликации физических устройств, сортировки и JSON-парсера probe (PR 1.4).
    {
        BackendDeviceDesc raw[5];
        memset(raw, 0, sizeof raw);
        // 0: Host CPU
        raw[0].backend = BACKEND_CPU; raw[0].kind = DEV_TYPE_CPU; raw[0].compute_units = 16;
        snprintf(raw[0].name, sizeof raw[0].name, "Host CPU");
        // 1: Weak AMD iGPU (gfx1036)
        raw[1].backend = BACKEND_OPENCL; raw[1].kind = DEV_TYPE_IGPU; raw[1].vendor_id = 0x1002;
        raw[1].compute_units = 1; raw[1].has_pci = 1; raw[1].pci_bus = 0x0c;
        snprintf(raw[1].name, sizeof raw[1].name, "gfx1036");
        // 2: OpenCL view of NVIDIA RTX (same PCI + UUID as entry 3)
        raw[2].backend = BACKEND_OPENCL; raw[2].kind = DEV_TYPE_DGPU; raw[2].vendor_id = 0x10DE;
        raw[2].compute_units = 66; raw[2].global_mem = 16ULL << 30;
        raw[2].has_pci = 1; raw[2].pci_bus = 1;
        raw[2].has_uuid = 1; raw[2].uuid[0] = 0xab; raw[2].uuid[15] = 0xcd;
        snprintf(raw[2].name, sizeof raw[2].name, "RTX OpenCL");
        // 3: CUDA view of the exact same NVIDIA RTX
        raw[3].backend = BACKEND_CUDA; raw[3].kind = DEV_TYPE_DGPU; raw[3].vendor_id = 0x10DE;
        raw[3].compute_units = 66; raw[3].global_mem = 16ULL << 30;
        raw[3].has_pci = 1; raw[3].pci_bus = 1;
        raw[3].has_uuid = 1; raw[3].uuid[0] = 0xab; raw[3].uuid[15] = 0xcd;
        snprintf(raw[3].name, sizeof raw[3].name, "RTX CUDA");
        // 4: OpenCL CPU ICD (must be filtered out so it does not duplicate native CPU)
        raw[4].backend = BACKEND_OPENCL; raw[4].kind = DEV_TYPE_CPU; raw[4].compute_units = 16;
        snprintf(raw[4].name, sizeof raw[4].name, "OpenCL CPU ICD");

        PhysicalDevice pds[8];
        int np = device_dedup_and_sort(raw, 5, pds, 8);
        tcheck(np == 3, "device: dedup merges CUDA+OpenCL RTX and drops OpenCL CPU ICD");
        tcheck(np == 3 && pds[0].kind == DEV_TYPE_DGPU && pds[1].kind == DEV_TYPE_IGPU && pds[2].kind == DEV_TYPE_CPU,
               "device: sort orders dGPU -> iGPU -> CPU");
        tcheck(np == 3 && pds[0].n_backends == 2 &&
               pds[0].backends[0].backend == BACKEND_CUDA && pds[0].backends[1].backend == BACKEND_OPENCL,
               "device: NVIDIA device prefers cuda over opencl");
        tcheck(np == 3 && strncmp(pds[0].device_key, "uuid:ab", 7) == 0 &&
               strstr(pds[0].device_key, "cuda") == NULL && strstr(pds[0].device_key, "opencl") == NULL,
               "device: canonical device_key is backend-independent");
        tcheck(np == 3 && strcmp(pds[1].warning, "low_cu_igpu") == 0,
               "device: low-CU iGPU gets low_cu_igpu warning");
        tcheck(np == 3 && strcmp(pds[2].device_key, "cpu:host") == 0,
               "device: native CPU key is cpu:host");

        // PCI-only dedup test (when one backend lacks UUID)
        BackendDeviceDesc pci_raw[2];
        memset(pci_raw, 0, sizeof pci_raw);
        pci_raw[0].backend = BACKEND_OPENCL; pci_raw[0].kind = DEV_TYPE_DGPU; pci_raw[0].vendor_id = 0x10DE;
        pci_raw[0].has_pci = 1; pci_raw[0].pci_domain = 0; pci_raw[0].pci_bus = 2; pci_raw[0].pci_device = 0;
        pci_raw[1].backend = BACKEND_CUDA; pci_raw[1].kind = DEV_TYPE_DGPU; pci_raw[1].vendor_id = 0x10DE;
        pci_raw[1].has_pci = 1; pci_raw[1].pci_domain = 0; pci_raw[1].pci_bus = 2; pci_raw[1].pci_device = 0;
        pci_raw[1].has_uuid = 1; pci_raw[1].uuid[0] = 0x11;
        np = device_dedup_and_sort(pci_raw, 2, pds, 8);
        tcheck(np == 1 && pds[0].n_backends == 2 && pds[0].has_uuid == 1,
               "device: PCI-only dedup merges and propagates UUID");

        // Probe JSON parser checks (valid + malformed)
        ProbeStatus ps;
        const char *good = "{\"v\":1,\"backend\":\"cuda\",\"available\":true,\"error\":\"\",\"devices\":[{\"ordinal\":0,\"type\":\"dgpu\",\"name\":\"RTX\",\"runtime_ver\":\"CUDA 13.1\",\"vendor_id\":4318,\"global_mem\":17179869184,\"compute_units\":66,\"flags\":0,\"has_uuid\":true,\"uuid\":\"0123456789abcdef0123456789abcdef\",\"has_pci\":true,\"pci_domain\":0,\"pci_bus\":1,\"pci_device\":0,\"pci_function\":0}]}";
        tcheck(device_parse_probe_json(good, BACKEND_CUDA, &ps) == 1 && ps.available == 1 &&
               ps.n_devices == 1 && ps.devices[0].compute_units == 66 && ps.devices[0].has_uuid == 1,
               "device: parse valid probe JSON");
        tcheck(device_parse_probe_json("{broken", BACKEND_OPENCL, &ps) == 0,
               "device: reject malformed probe JSON");
        tcheck(device_parse_probe_json("{\"v\":1,\"available\":true,\"devices\":[]} trailing", BACKEND_OPENCL, &ps) == 0,
               "device: reject trailing garbage in probe JSON");
        tcheck(device_parse_probe_json("{\"v\":1,\"available\":true,\"devices\":[],}", BACKEND_OPENCL, &ps) == 0,
               "device: reject trailing comma in probe JSON");
        // All-zero UUID/PCI must NOT merge two distinct GPUs.
        {
            BackendDeviceDesc z[2];
            memset(z, 0, sizeof z);
            z[0].backend = BACKEND_OPENCL; z[0].kind = DEV_TYPE_DGPU; z[0].vendor_id = 0x10DE;
            z[0].has_uuid = 1; z[0].has_pci = 1; snprintf(z[0].name, sizeof z[0].name, "GPU A");
            z[1].backend = BACKEND_CUDA; z[1].kind = DEV_TYPE_DGPU; z[1].vendor_id = 0x10DE;
            z[1].has_uuid = 1; z[1].has_pci = 1; snprintf(z[1].name, sizeof z[1].name, "GPU B");
            PhysicalDevice zp[4];
            tcheck(device_dedup_and_sort(z, 2, zp, 4) == 2,
                   "device: all-zero UUID/PCI do not merge distinct GPUs");
        }
        // Probe JSON with escaped unicode and all-zero uuid sanitization
        {
            const char *uj = "{\"v\":1,\"available\":true,\"error\":\"\",\"devices\":[{\"ordinal\":0,\"type\":\"dgpu\",\"name\":\"A\\u0042\",\"has_uuid\":true,\"uuid\":\"00000000000000000000000000000000\",\"has_pci\":true,\"pci_domain\":0,\"pci_bus\":0,\"pci_device\":0,\"pci_function\":0}]}";
            tcheck(device_parse_probe_json(uj, BACKEND_CUDA, &ps) == 1 &&
                   strcmp(ps.devices[0].name, "AB") == 0 &&
                   ps.devices[0].has_uuid == 0 && ps.devices[0].has_pci == 0,
                   "device: probe JSON decodes \\uXXXX and clears all-zero uuid/pci");
        }

        // Isolated child --probe-backend cpu --json smoke test
        char self_exe[4096] = "";
        if (exe_path(self_exe, sizeof self_exe) == 0 && self_exe[0]) {
            const char *argv[5] = {self_exe, "--probe-backend", "cpu", "--json", NULL};
            char pbuf[4096] = "";
            size_t plen = 0;
            int ec = -1;
            int rc = run_child_io(self_exe, argv, NULL, 0, pbuf, sizeof pbuf, &plen, 5000, &ec);
            tcheck(rc == 0 && ec == 0 && device_parse_probe_json(pbuf, BACKEND_CPU, &ps) == 1 &&
                   ps.available == 1 && ps.n_devices == 1,
                   "device: isolated --probe-backend cpu --json succeeds");
        }
    }

    // EN: PR 2.1 tests: strong CPU vs low_cu_igpu ranking, --devices selector, g_ctrl_stop cancel,
    // EN: gpulock_order_targets() and atomic all-or-nothing gpulock_acquire_many() rollback.
    // RU: Тесты PR 2.1: ранжирование сильного CPU против low_cu_igpu, разбор --devices, отмена по
    // RU: g_ctrl_stop, gpulock_order_targets() и атомарный откат gpulock_acquire_many().
    {
        BackendDeviceDesc raw[4];
        memset(raw, 0, sizeof raw);
        raw[0].backend = BACKEND_CPU; raw[0].kind = DEV_TYPE_CPU;
        raw[0].compute_units = 16; raw[0].flags = DEV_FLAG_STRONG_CPU;
        snprintf(raw[0].name, sizeof raw[0].name, "Strong CPU");
        raw[1].backend = BACKEND_OPENCL; raw[1].kind = DEV_TYPE_IGPU;
        raw[1].vendor_id = 0x1002; raw[1].compute_units = 1; raw[1].global_mem = 16ULL << 30;
        raw[1].has_pci = 1; raw[1].pci_bus = 0x0c;
        snprintf(raw[1].name, sizeof raw[1].name, "gfx1036");
        raw[2].backend = BACKEND_OPENCL; raw[2].kind = DEV_TYPE_IGPU;
        raw[2].vendor_id = 0x8086; raw[2].compute_units = 24; raw[2].global_mem = 8ULL << 30;
        raw[2].has_pci = 1; raw[2].pci_bus = 0x02;
        snprintf(raw[2].name, sizeof raw[2].name, "Intel Iris");
        raw[3].backend = BACKEND_CUDA; raw[3].kind = DEV_TYPE_DGPU;
        raw[3].vendor_id = 0x10DE; raw[3].compute_units = 66; raw[3].global_mem = 16ULL << 30;
        raw[3].has_pci = 1; raw[3].pci_bus = 0x01;
        snprintf(raw[3].name, sizeof raw[3].name, "RTX");

        PhysicalDevice pds[8];
        int np = device_dedup_and_sort(raw, 4, pds, 8);
        tcheck(np == 4 &&
               strcmp(pds[0].name, "RTX") == 0 &&
               strcmp(pds[1].name, "Intel Iris") == 0 &&
               strcmp(pds[2].name, "Strong CPU") == 0 &&
               strcmp(pds[3].name, "gfx1036") == 0,
               "device: ranking orders dGPU -> normal iGPU -> strong CPU -> low_cu_igpu");

        int sel[8];
        char derr[256] = "";
        tcheck(device_select_spec(pds, np, "0,1", sel, 8, derr, sizeof derr) == 2 && sel[0] == 0 && sel[1] == 1,
               "devices: parses 0,1");
        tcheck(device_select_spec(pds, np, "0,cpu", sel, 8, derr, sizeof derr) == 2 && sel[0] == 0 && sel[1] == 2,
               "devices: parses 0,cpu");
        tcheck(device_select_spec(pds, np, "all-dgpu", sel, 8, derr, sizeof derr) == 1 && sel[0] == 0,
               "devices: all-dgpu selects only discrete GPUs");
        tcheck(device_select_spec(pds, np, "all-gpu", sel, 8, derr, sizeof derr) == 3 &&
               sel[0] == 0 && sel[1] == 1 && sel[2] == 3,
               "devices: all-gpu selects dGPUs and iGPUs without CPU");
        tcheck(device_select_spec(pds, np, "all", sel, 8, derr, sizeof derr) == 4,
               "devices: all selects every device");
        tcheck(device_select_spec(pds, np, "0,0", sel, 8, derr, sizeof derr) == -1,
               "devices: rejects duplicate index");
        tcheck(device_select_spec(pds, np, "2,cpu", sel, 8, derr, sizeof derr) == -1,
               "devices: rejects duplicate device via cpu alias");
        tcheck(device_select_spec(pds, np, "99", sel, 8, derr, sizeof derr) == -1,
               "devices: rejects out-of-range index");
        tcheck(device_select_spec(pds, np, "0,", sel, 8, derr, sizeof derr) == -1,
               "devices: rejects trailing comma");
        tcheck(device_select_spec(pds, np, "", sel, 8, derr, sizeof derr) == -1,
               "devices: rejects empty spec");
        tcheck(device_select_spec(pds, np, " 0", sel, 8, derr, sizeof derr) == -1 &&
               device_select_spec(pds, np, "-0", sel, 8, derr, sizeof derr) == -1 &&
               device_select_spec(pds, np, "+0", sel, 8, derr, sizeof derr) == -1,
               "devices: rejects leading whitespace and signed zero tokens");
        tcheck(device_select_spec(&pds[2], 1, "all-dgpu", sel, 8, derr, sizeof derr) == -1,
               "devices: all-dgpu fails when no dGPU exists");

        // EN: device_select_default matrix: hybrid CPU > low_cu_igpu, AMD + NVIDIA, CPU-only,
        // EN: and explicit --device pinning without silent remap.
        // RU: Матрица device_select_default: гибрид CPU > low_cu_igpu, AMD + NVIDIA, только CPU
        // RU: и явный --device без скрытой подмены устройства.
        {
            int chosen = -1;
            PhysicalDevice cpu_over_igpu[2];
            memset(cpu_over_igpu, 0, sizeof cpu_over_igpu);
            cpu_over_igpu[0] = pds[2]; // Host CPU (backend: cpu)
            cpu_over_igpu[1] = pds[3]; // low_cu_igpu (backend: opencl)
            tcheck(device_select_default(cpu_over_igpu, 2, 0, 0, BACKEND_NONE, 0, &chosen, derr, sizeof derr) == 0 &&
                   chosen == 0,
                   "device_select_default: auto picks CPU[0] over low_cu_igpu[1]");
            tcheck(device_select_default(cpu_over_igpu, 2, 0, 0, BACKEND_NONE, 1, &chosen, derr, sizeof derr) == 0 &&
                   chosen == 1,
                   "device_select_default: --no-cpu-fallback skips CPU[0] and picks low_cu_igpu[1]");
            tcheck(device_select_default(cpu_over_igpu, 2, 0, 0, BACKEND_OPENCL, 0, &chosen, derr, sizeof derr) == 0 &&
                   chosen == 1,
                   "device_select_default: --backend opencl without --device picks low_cu_igpu[1]");
            tcheck(device_select_default(cpu_over_igpu, 2, 0, 0, BACKEND_CPU, 0, &chosen, derr, sizeof derr) == 0 &&
                   chosen == 0,
                   "device_select_default: --backend cpu without --device picks CPU[0]");
            tcheck(device_select_default(cpu_over_igpu, 2, 0, 0, BACKEND_CUDA, 0, &chosen, derr, sizeof derr) == -1,
                   "device_select_default: --backend cuda fails with usage_error when absent");

            PhysicalDevice amd_nv_cpu[3];
            memset(amd_nv_cpu, 0, sizeof amd_nv_cpu);
            amd_nv_cpu[0] = pds[1]; // OpenCL-only GPU
            amd_nv_cpu[1] = pds[0]; // CUDA + OpenCL NVIDIA dGPU
            if (amd_nv_cpu[1].n_backends < MAX_DEV_BACKENDS) {
                BackendDeviceDesc ocl_alt = amd_nv_cpu[1].backends[0];
                ocl_alt.backend = BACKEND_OPENCL;
                amd_nv_cpu[1].backends[amd_nv_cpu[1].n_backends++] = ocl_alt;
            }
            amd_nv_cpu[2] = pds[2]; // Host CPU
            tcheck(device_select_default(amd_nv_cpu, 3, 0, 0, BACKEND_CUDA, 0, &chosen, derr, sizeof derr) == 0 &&
                   chosen == 1,
                   "device_select_default: --backend cuda without --device picks NVIDIA[1] over OpenCL-only[0]");
            tcheck(device_select_default(amd_nv_cpu, 3, 0, 0, BACKEND_OPENCL, 0, &chosen, derr, sizeof derr) == 0 &&
                   chosen == 0,
                   "device_select_default: --backend opencl without --device picks first OpenCL device[0]");
            tcheck(device_select_default(amd_nv_cpu, 3, 0, 0, BACKEND_CPU, 0, &chosen, derr, sizeof derr) == 0 &&
                   chosen == 2,
                   "device_select_default: --backend cpu without --device picks Host CPU[2]");
            tcheck(device_select_default(amd_nv_cpu, 3, 0, 1, BACKEND_CUDA, 0, &chosen, derr, sizeof derr) == -1,
                   "device_select_default: explicit --device 0 --backend cuda rejects OpenCL-only[0]");
            tcheck(device_select_default(cpu_over_igpu, 2, 0, 1, BACKEND_OPENCL, 0, &chosen, derr, sizeof derr) == -1,
                   "device_select_default: explicit --device 0 --backend opencl rejects CPU[0] without remap");
            tcheck(device_select_default(amd_nv_cpu, 3, -1, 1, BACKEND_NONE, 0, &chosen, derr, sizeof derr) == -1,
                   "device_select_default: negative --device returns usage_error");
            tcheck(device_select_default(amd_nv_cpu, 3, 5, 1, BACKEND_NONE, 0, &chosen, derr, sizeof derr) == -1,
                   "device_select_default: out-of-range --device returns usage_error");
            tcheck(device_select_default(NULL, 0, 0, 0, BACKEND_NONE, 0, &chosen, derr, sizeof derr) == -2,
                   "device_select_default: empty device list returns gpu_error");
            tcheck(device_select_default(&pds[2], 1, 0, 0, BACKEND_NONE, 1, &chosen, derr, sizeof derr) == -2,
                   "device_select_default: CPU-only host with --no-cpu-fallback returns gpu_error");
        }

        // Explicit cancel flag interrupts CPU PBKDF2 cleanly across all available SIMD paths
        // and backend_cpu.set_cancel wires a scheduler stop flag into CPU jobs.
        {
            uint64_t kbuf[8 * 16], sbuf[16] = {0}, obuf[8 * 8];
            memset(kbuf, 0, sizeof kbuf);
            volatile sig_atomic_t cancel_now = 1;
            uint32_t mask = sha512_simd_available_mask();
            int cancel_ok = 1;
            for (int sk = 0; sk <= 3; sk++) {
                if ((mask & (1u << (unsigned)sk)) == 0) continue;
                int crc = pbkdf2_sha512_dispatch((Sha512SimdKind)sk, kbuf, 8, sbuf, 2048, 64, &cancel_now, obuf);
                if (crc != GV_JOB_CANCELLED) cancel_ok = 0;
            }
            tcheck(cancel_ok, "cpu simd: explicit cancel flag interrupts PBKDF2 cleanly on all available paths");

            BackendDeviceDesc cdesc;
            memset(&cdesc, 0, sizeof cdesc);
            int cnd = g_backend_cpu.enumerate(&cdesc, 1);
            int cb_ok = 0;
            if (cnd == 1 && g_backend_cpu.set_cancel) {
                char cerr[256] = "";
                ComputeContext *cctx = g_backend_cpu.ctx_create(&cdesc, 2, cerr, sizeof cerr);
                if (cctx) {
                    volatile sig_atomic_t sched_stop = 1;
                    g_backend_cpu.set_cancel(cctx, &sched_stop);
                    uint64_t out_priv[8 * 4] = {0};
                    uint8_t out_pub[8 * 32] = {0};
                    ComputeJob *cj = NULL;
                    if (g_backend_cpu.job_submit(cctx, &cj, kbuf, 8, SALT_KIND_MNEMONIC, 2048, 1, 0, out_priv, out_pub) == 0) {
                        int wrc = g_backend_cpu.job_wait(cctx, cj, NULL);
                        g_backend_cpu.job_release(cctx, cj);
                        cb_ok = (wrc == GV_JOB_CANCELLED);
                    }
                    g_backend_cpu.ctx_destroy(cctx);
                }
            }
            tcheck(cb_ok, "backend_cpu: set_cancel interrupts submitted job with GV_JOB_CANCELLED");
        }

        // Post-sort fallback device_key uses final sorted index (0..n-1)
        {
            BackendDeviceDesc fb_raw[2];
            memset(fb_raw, 0, sizeof fb_raw);
            fb_raw[0].backend = BACKEND_OPENCL; fb_raw[0].kind = DEV_TYPE_IGPU;
            fb_raw[0].vendor_id = 0x1002; fb_raw[0].compute_units = 2; fb_raw[0].global_mem = 2ULL << 30;
            snprintf(fb_raw[0].name, sizeof fb_raw[0].name, "SlowGPU");
            fb_raw[1].backend = BACKEND_OPENCL; fb_raw[1].kind = DEV_TYPE_DGPU;
            fb_raw[1].vendor_id = 0x10DE; fb_raw[1].compute_units = 60; fb_raw[1].global_mem = 12ULL << 30;
            snprintf(fb_raw[1].name, sizeof fb_raw[1].name, "FastGPU");
            PhysicalDevice fb_pds[4];
            int fnp = device_dedup_and_sort(fb_raw, 2, fb_pds, 4);
            tcheck(fnp == 2 &&
                   strstr(fb_pds[0].device_key, ":0:FastGPU") != NULL &&
                   strstr(fb_pds[1].device_key, ":1:SlowGPU") != NULL,
                   "device: fallback device_key uses post-sort index 0..n-1");
        }

#ifdef _WIN32
        // CWD DLL hijack resistance (CWE-427): bare filename must not load from CWD
        {
            const char *fake_dll = "gramvanity_fake_cwd_test.dll";
            FILE *fp = fopen(fake_dll, "wb");
            if (fp) {
                fputs("not-a-dll", fp);
                fclose(fp);
                dynlib_t dl = dynlib_open(fake_dll);
                int blocked = (dl == NULL);
                if (dl) dynlib_close(dl);
                remove(fake_dll);
                tcheck(blocked, "platform: dynlib_open refuses bare DLL from CWD (System32-only)");
            }
        }
#endif

        // gpulock_order_targets & gpulock_acquire_many rollback
        {
            GpuLockTarget tg[3] = {
                {"pci:0000:0b:00.0", 0, "Dev B"},
                {"pci:0000:01:00.0", 1, "Dev A"},
                {"pci:0000:0c:00.0", 2, "Dev C"},
            };
            int ord[3] = {-1, -1, -1};
            tcheck(gpulock_order_targets(tg, 3, ord) == 0 && ord[0] == 1 && ord[1] == 0 && ord[2] == 2,
                   "gpulock: orders targets lexicographically by device_key");
            GpuLockTarget dup[2] = {
                {"cpu:host", 0, "CPU 0"},
                {"cpu:host", 1, "CPU 1"},
            };
            tcheck(gpulock_order_targets(dup, 2, ord) == -1,
                   "gpulock: rejects duplicate device_key");

            char lroot[4096];
            snprintf(lroot, sizeof lroot, "%s%cmultilock-test", job_dir, PATH_SEP);
            if (gpulock_path_ascii(lroot)) {
                GpuLock held = {-1}, ml[2] = {{-1}, {-1}}, probe_a = {-1};
                char pheld[4096] = "", mp[2][4096] = {"", ""}, pa[4096] = "";
                GpuLockTarget pair[2] = {
                    {"test:ml:aaa", 0, "Mock A"},
                    {"test:ml:bbb", 1, "Mock B"},
                };
                int rc_hold = gpulock_acquire(lroot, pair[1].device_key, 1, "Mock B", &held, pheld, sizeof pheld);
                tcheck(rc_hold == 0, "gpulock: fixture lock acquired for rollback test");
                if (rc_hold == 0) {
                    int rc_many = gpulock_acquire_many(lroot, pair, 2, ml, mp);
                    tcheck(rc_many == -1 && ml[0].handle < 0 && ml[1].handle < 0,
                           "gpulock_acquire_many: fails when one target is busy");
                    int rc_a = gpulock_acquire(lroot, pair[0].device_key, 0, "Mock A", &probe_a, pa, sizeof pa);
                    tcheck(rc_a == 0,
                           "gpulock_acquire_many: rolls back earlier lock so other device stays free");
                    if (rc_a == 0) gpulock_release(&probe_a);
                    gpulock_release(&held);

                    // Both free: reversed order [B, A] succeeds and keeps caller index order.
                    GpuLockTarget rev[2] = {pair[1], pair[0]};
                    int rc_ok = gpulock_acquire_many(lroot, rev, 2, ml, mp);
                    tcheck(rc_ok == 0 && ml[0].handle >= 0 && ml[1].handle >= 0 &&
                           strcmp(mp[0], pheld) == 0 && strcmp(mp[1], pa) == 0,
                           "gpulock_acquire_many: acquires all free locks and preserves caller order");
                    if (rc_ok == 0) {
                        gpulock_release(&ml[0]);
                        gpulock_release(&ml[1]);
                    }
                    // Clean up synthetic test files under job_dir/multilock-test.
                    remove(pa);
                    remove(pheld);
                    char d1[4096], d2[4096];
                    snprintf(d1, sizeof d1, "%s%cdata%clocks", lroot, PATH_SEP, PATH_SEP);
                    snprintf(d2, sizeof d2, "%s%cdata", lroot, PATH_SEP);
#ifdef _WIN32
                    RemoveDirectoryA(d1);
                    RemoveDirectoryA(d2);
                    RemoveDirectoryA(lroot);
#else
                    rmdir(d1);
                    rmdir(d2);
                    rmdir(lroot);
#endif
                }
            }
        }
    }

    printf("%s: %d failure(s)\n", fails ? "SELF-TEST FAILED" : "deterministic-search self-test passed", fails);
    if (!fails) {
#ifdef _WIN32
        RemoveDirectoryA(job_dir);
#else
        rmdir(job_dir);
#endif
    }
}

// ---------------------------------------------------------------- PR 2.2 test helpers

typedef struct { HostPool *pool; int hits[16]; int ok; } HpTestCtx;

static void hp_test_slice(void *p, int tid, int nt) {
    int *arr = (int *)p;
    for (int i = tid; i < 16; i += nt)
        __atomic_fetch_add(&arr[i], 1, __ATOMIC_RELAXED);
}

static void hp_test_caller(void *p) {
    HpTestCtx *c = (HpTestCtx *)p;
    for (int r = 0; r < 10; r++) hostpool_run(c->pool, 8, hp_test_slice, c->hits);
    c->ok = 1;
    for (int i = 0; i < 16; i++)
        if (c->hits[i] != 10) c->ok = 0;
}

typedef struct {
    RangeScheduler *rs;
    int slow;
    uint8_t *seen;
    int dup;
    uint64_t count;
} SchedStressArg;

static void sched_stress_fn(void *p) {
    SchedStressArg *a = (SchedStressArg *)p;
    int step = 0;
    for (;;) {
        int slot = -1; uint64_t base = 0; uint32_t got = 0;
        if (!sched_alloc_bip(a->rs, a->slow ? 5 : 20, &slot, &base, &got)) break;
        if (a->slow && (step % 2 == 0)) sleep_ms(10);
        else sleep_ms(0);
        for (uint32_t i = 0; i < got; i++) {
            if (__atomic_exchange_n(&a->seen[base + i], 1, __ATOMIC_RELAXED) != 0)
                a->dup = 1;
        }
        a->count += got;
        sched_complete_bip(a->rs, slot, got);
        step++;
    }
}

typedef struct {
    RangeScheduler *rs;
    int is_gpu;
    uint32_t surv_count;
} TonStressArg;

static void ton_stress_fn(void *p) {
    TonStressArg *a = (TonStressArg *)p;
    for (;;) {
        int did = 0;
        int s2_slot = -1; TonCand *s2_out = NULL; uint32_t s2_n = 0;
        if (sched_alloc_ton_s2(a->rs, 4, a->is_gpu, 0, &s2_slot, &s2_out, &s2_n) > 0) {
            did = 1;
            sleep_ms(a->is_gpu ? 1 : 0);
            sched_complete_ton_s2(a->rs, s2_slot, s2_n);
            free(s2_out);
        }
        int s1_slot = -1, is_bf = 0; uint64_t s1_base = 0; uint32_t s1_got = 0;
        if (sched_alloc_ton_s1(a->rs, 10, a->is_gpu, &s1_slot, &s1_base, &s1_got, &is_bf)) {
            did = 1;
            TonCand *sv = NULL;
            uint32_t ns = 0;
            if (s1_got > 0 && (s1_base % 20 == 0)) {
                sv = calloc(1, sizeof(TonCand));
                if (sv) { sv->index = s1_base + (s1_got / 2); ns = 1; }
                __atomic_fetch_add(&a->surv_count, ns, __ATOMIC_RELAXED);
            }
            sleep_ms(a->is_gpu ? 0 : 2);
            sched_complete_ton_s1(a->rs, s1_slot, s1_got, sv, ns);
        }
        if (!did) {
            if (sched_ton_check_exhausted(a->rs)) break;
            if (sched_is_exhausted(a->rs)) break;
            sleep_ms(1);
        }
    }
}

int selftest_det(void) {
    det_unit_tests();
    if (fails) return 1;

    // EN: PR 2.2 tests: HostPool budget + concurrent dispatch, RangeScheduler out-of-order
    // EN: monotonic watermarks, cancel safety, ton-24 FIFO merge + backfill + Stage-2 GPU
    // EN: preference, and a 2-thread heterogeneous stress test under GV_LOCK_DEBUG.
    // RU: Тесты PR 2.2: бюджет HostPool + конкурентный запуск, RangeScheduler (out-of-order
    // RU: отметки, отмена, ton-24 FIFO слияние + backfill + приоритет GPU на стадии 2) и
    // RU: стресс-тест 2 гетерогенных потоков под GV_LOCK_DEBUG.
    int ft = 0, ct = 0;
    hostpool_compute_budget(16, 1, 0, 0, &ft, &ct);
    tcheck(ft == 16 && ct == 0, "hostpool: GPU-only gives all cores to feeders");
    hostpool_compute_budget(16, 1, 1, 0, &ft, &ct);
    tcheck(ft == 4 && ct == 12, "hostpool: 1 GPU + CPU reserves max(2*gpu, cores/4) feeder threads");
    hostpool_compute_budget(16, 2, 1, 0, &ft, &ct);
    tcheck(ft == 4 && ct == 12, "hostpool: 2 GPUs + CPU reserves 4 feeder threads");
    hostpool_compute_budget(8, 8, 1, 0, &ft, &ct);
    tcheck(ft == 4 && ct == 4, "hostpool: feeder share clamps at half of cores");
    hostpool_compute_budget(16, 1, 1, 3, &ft, &ct);
    tcheck(ft == 4 && ct == 3, "hostpool: explicit cpu_threads overrides CPU share");
    hostpool_compute_budget(12, 0, 1, 0, &ft, &ct);
    tcheck(ft == 12 && ct == 12, "hostpool: CPU-only uses all cores");

    HostPool *hp = hostpool_create(4, 0);
    tcheck(hp != NULL && hostpool_size(hp) == 4, "hostpool: creates 4 persistent worker threads");
    if (hp) {
        HpTestCtx c1, c2;
        memset(&c1, 0, sizeof c1); memset(&c2, 0, sizeof c2);
        c1.pool = hp; c2.pool = hp;
        thread_t t1, t2;
        int s1 = thread_start(&t1, hp_test_caller, &c1, 0);
        int s2 = thread_start(&t2, hp_test_caller, &c2, 0);
        if (s1 == 0) thread_join(&t1);
        if (s2 == 0) thread_join(&t2);
        tcheck(s1 == 0 && s2 == 0 && c1.ok && c2.ok,
               "hostpool: concurrent callers execute every slice exactly once");
        hostpool_destroy(hp);
    }

    DetSearch saved_det = det;
    double saved_total = total_done;
    memset(&det, 0, sizeof det);
    det.enabled = 1;
    det.has_end = 1; det.end = 60;
    total_done = 0;
    RangeScheduler rs;
    sched_init(&rs, 0, 1, 1, 0, 0);
    int sl[4]; uint64_t bs[4]; uint32_t gt[4];
    int aok = 1;
    for (int i = 0; i < 4; i++) aok &= sched_alloc_bip(&rs, 10, &sl[i], &bs[i], &gt[i]);
    sched_complete_bip(&rs, sl[3], 10);
    sched_complete_bip(&rs, sl[2], 10);
    sched_complete_bip(&rs, sl[1], 10);
    mutex_lock(&stat_lock); uint64_t mid_next = det.next; mutex_unlock(&stat_lock);
    tcheck(aok && mid_next == 0, "scheduler bip: watermark holds at 0 until head span finishes");
    sched_complete_bip(&rs, sl[0], 10);
    mutex_lock(&stat_lock); uint64_t after_next = det.next; mutex_unlock(&stat_lock);
    tcheck(after_next == 40, "scheduler bip: watermark jumps atomically to 40 on head completion");

    int cs0 = -1, cs1 = -1; uint64_t cb0 = 0, cb1 = 0; uint32_t cg0 = 0, cg1 = 0;
    int cok = sched_alloc_bip(&rs, 10, &cs0, &cb0, &cg0) && sched_alloc_bip(&rs, 10, &cs1, &cb1, &cg1);
    sched_cancel_bip(&rs, cs0);
    sched_complete_bip(&rs, cs1, 10);
    mutex_lock(&stat_lock); uint64_t cancel_next = det.next; mutex_unlock(&stat_lock);
    tcheck(cok && cancel_next == 40, "scheduler bip: cancelled head blocks watermark from skipping unchecked indices");
    sched_destroy(&rs);

    // Ordered hit commit regression (F-03): out-of-order hit behind a cancelled head must NOT
    // invoke finish() or advance det.next; sched_destroy() wipes and frees buffered hits.
    {
        memset(&det, 0, sizeof det);
        det.enabled = 1; det.has_end = 1; det.end = 40; total_done = 0;
        int prev_hits = hits_found;
        sched_init(&rs, 0, 1, 1, 0, 0);
        int hs0 = -1, hs1 = -1; uint64_t hb0 = 0, hb1 = 0; uint32_t hg0 = 0, hg1 = 0;
        int haok = sched_alloc_bip(&rs, 10, &hs0, &hb0, &hg0) &&
                   sched_alloc_bip(&rs, 10, &hs1, &hb1, &hg1);
        PendingHit *ghost = calloc(1, sizeof(PendingHit));
        if (ghost) { ghost->index = 15; ghost->nw = 12; }
        sched_cancel_bip(&rs, hs0);
        sched_complete_bip_hits(&rs, hs1, hg1, ghost, ghost ? 1 : 0);
        mutex_lock(&stat_lock);
        uint64_t gn = det.next;
        int gh = hits_found;
        mutex_unlock(&stat_lock);
        tcheck(haok && gn == 0 && gh == prev_hits,
               "scheduler bip: out-of-order hit behind cancelled head is never committed");
        sched_destroy(&rs);
    }

    // Sticky targets_completed guard (audit finding #1): once targets_completed is set,
    // a subsequent empty span completing on another worker must NOT jump det.next past the
    // mid-span boundary, and sched_ton_check_exhausted() must NOT overwrite det.next = det.end.
    {
        memset(&det, 0, sizeof det);
        det.enabled = 1; det.has_end = 1; det.end = 200; total_done = 0;
        sched_init(&rs, 0, 1, 1, 0, 0);
        int ts0 = -1, ts1 = -1; uint64_t tb0 = 0, tb1 = 0; uint32_t tg0 = 0, tg1 = 0;
        int taok = sched_alloc_bip(&rs, 100, &ts0, &tb0, &tg0) &&
                   sched_alloc_bip(&rs, 100, &ts1, &tb1, &tg1);
        // Simulate mid-span completion at index 50 -> det.next = 51 and targets_completed = 1
        mutex_lock(&rs.mu);
        rs.s1_watermark = 51;
        rs.targets_completed = 1;
        rs.stop_alloc = 1;
        mutex_lock(&stat_lock);
        det.next = 51; det.s1_next = 51;
        mutex_unlock(&stat_lock);
        rs.s1_ring[ts0].in_use = 0;
        rs.s1_head = (rs.s1_head + 1) % SCHED_RING_CAP;
        rs.s1_count--;
        mutex_unlock(&rs.mu);
        // Worker B finishes Span 1 [100, 200) with 0 hits
        sched_complete_bip_hits(&rs, ts1, tg1, NULL, 0);
        mutex_lock(&stat_lock);
        uint64_t guarded_next = det.next;
        mutex_unlock(&stat_lock);
        tcheck(taok && guarded_next == 51,
               "scheduler bip: sticky targets_completed blocks later empty span from advancing det.next");
        sched_destroy(&rs);

        // ton-24 exhaustion check must not overwrite det.next = det.end when targets_completed == 1
        memset(&det, 0, sizeof det);
        det.enabled = 1; det.has_end = 1; det.end = 200; det.cursor = 200; det.next = 51; det.s1_next = 200;
        sched_init(&rs, 1, 1, 1, 0, 0);
        mutex_lock(&rs.mu);
        rs.targets_completed = 1;
        rs.stop_alloc = 1;
        mutex_unlock(&rs.mu);
        int ex_rc = sched_ton_check_exhausted(&rs);
        mutex_lock(&stat_lock);
        uint64_t ton_guarded_next = det.next;
        mutex_unlock(&stat_lock);
        tcheck(ex_rc == 0 && ton_guarded_next == 51,
               "scheduler ton: sched_ton_check_exhausted does not overwrite det.next after targets_completed");
        sched_destroy(&rs);
    }

    // --random ring bypass regression (F-13): > SCHED_RING_CAP allocations without completing
    // an earlier slow span must never stall when det_enabled == 0.
    {
        memset(&det, 0, sizeof det);
        det.enabled = 0; total_done = 0;
        sched_init(&rs, 0, 0, 1, 0, 0);
        int slow_slot = -1; uint64_t sb = 0; uint32_t sg = 0;
        int rok = sched_alloc_bip(&rs, 10, &slow_slot, &sb, &sg);
        for (int i = 0; i < SCHED_RING_CAP + 50 && rok; i++) {
            int fsl = -1; uint64_t fb = 0; uint32_t fg = 0;
            if (!sched_alloc_bip(&rs, 10, &fsl, &fb, &fg)) { rok = 0; break; }
            sched_complete_bip(&rs, fsl, fg);
        }
        tcheck(rok && rs.s1_committed == (uint64_t)(SCHED_RING_CAP + 50) * 10u,
               "scheduler bip: --random mode bypasses s1_ring without stalling behind slow worker");
        sched_destroy(&rs);
    }

    memset(&det, 0, sizeof det);
    det.enabled = 1;
    det.s1_next = 10; det.cursor = 10;
    det.backfill_base = 0; det.backfill_end = 10;
    det.has_end = 1; det.end = 30;
    total_done = 0;
    sched_init(&rs, 1, 1, 1, 0, 0);
    int ts[3], bf[3]; uint64_t tb[3]; uint32_t tg[3];
    int tok = sched_alloc_ton_s1(&rs, 10, 1, &ts[0], &tb[0], &tg[0], &bf[0]) &&
              sched_alloc_ton_s1(&rs, 10, 1, &ts[1], &tb[1], &tg[1], &bf[1]) &&
              sched_alloc_ton_s1(&rs, 10, 1, &ts[2], &tb[2], &tg[2], &bf[2]);
    tcheck(tok && bf[0] == 1 && bf[1] == 0 && bf[2] == 0 && tb[0] == 0 && tb[1] == 10 && tb[2] == 20,
           "scheduler ton: backfill span drains before fresh cursor spans");
    TonCand *sv2 = calloc(1, sizeof(TonCand)); sv2->index = 25;
    TonCand *sv1 = calloc(1, sizeof(TonCand)); sv1->index = 15;
    TonCand *sv0 = calloc(1, sizeof(TonCand)); sv0->index = 5;
    sched_complete_ton_s1(&rs, ts[2], tg[2], sv2, 1);
    sched_complete_ton_s1(&rs, ts[1], tg[1], sv1, 1);
    mutex_lock(&stat_lock); uint64_t s1_mid = det.s1_next; mutex_unlock(&stat_lock);
    tcheck(sched_ton_fifo_len(&rs) == 0 && s1_mid == 10,
           "scheduler ton: out-of-order stage-1 survivors wait at ring head");
    sched_complete_ton_s1(&rs, ts[0], tg[0], sv0, 1);
    mutex_lock(&stat_lock); uint64_t s1_end = det.s1_next; mutex_unlock(&stat_lock);
    tcheck(sched_ton_fifo_len(&rs) == 3 && s1_end == 30,
           "scheduler ton: FIFO merges all 3 survivors and advances s1_next to 30");
    int s2_slot = -1; TonCand *s2_out = NULL; uint32_t s2_n = 0;
    tcheck(sched_alloc_ton_s2(&rs, 16, 0, 1, &s2_slot, &s2_out, &s2_n) == 0,
           "scheduler ton: CPU worker skips stage 2 when GPU worker is present");
    tcheck(sched_alloc_ton_s2(&rs, 16, 1, 1, &s2_slot, &s2_out, &s2_n) == 1 && s2_n == 3 &&
           s2_out[0].index == 5 && s2_out[1].index == 15 && s2_out[2].index == 25,
           "scheduler ton: GPU stage 2 pops survivors in exact ascending FIFO order");
    if (s2_out) {
        sched_complete_ton_s2(&rs, s2_slot, s2_n);
        free(s2_out);
    }
    mutex_lock(&stat_lock); uint64_t n_after_s2 = det.next; mutex_unlock(&stat_lock);
    tcheck(n_after_s2 == 26, "scheduler ton: stage-2 completion advances det.next to last_index + 1");
    sched_destroy(&rs);

    // ton-24 cancel safety (s1 backfill rewind + cancelled s2 head blocking det.next)
    memset(&det, 0, sizeof det);
    det.enabled = 1; det.s1_next = 20; det.cursor = 20;
    det.backfill_base = 0; det.backfill_end = 20;
    det.has_end = 1; det.end = 40; total_done = 0;
    sched_init(&rs, 1, 1, 1, 0, 0);
    int bsl0 = -1, bsl1 = -1, bbf0 = 0, bbf1 = 0;
    uint64_t bb0 = 0, bb1 = 0; uint32_t bg0 = 0, bg1 = 0;
    sched_alloc_ton_s1(&rs, 10, 1, &bsl0, &bb0, &bg0, &bbf0);
    sched_alloc_ton_s1(&rs, 10, 1, &bsl1, &bb1, &bg1, &bbf1);
    sched_complete_ton_s1(&rs, bsl1, bg1, NULL, 0);
    sched_cancel_ton_s1(&rs, bsl0);
    mutex_lock(&stat_lock); uint64_t bf_after_cancel = det.backfill_base; mutex_unlock(&stat_lock);
    tcheck(bf_after_cancel == 20, "scheduler ton: cancel does not rewind backfill_base past completed later span");
    sched_destroy(&rs);

    memset(&det, 0, sizeof det);
    det.enabled = 1; det.has_end = 1; det.end = 20; total_done = 0;
    sched_init(&rs, 1, 1, 1, 0, 0);
    int ts1_slot = -1, cbf = 0; uint64_t cb = 0; uint32_t cg = 0;
    sched_alloc_ton_s1(&rs, 20, 1, &ts1_slot, &cb, &cg, &cbf);
    TonCand *cs = calloc(2, sizeof(TonCand)); cs[0].index = 3; cs[1].index = 12;
    sched_complete_ton_s1(&rs, ts1_slot, cg, cs, 2);
    int sc0 = -1, sc1 = -1; TonCand *so0 = NULL, *so1 = NULL; uint32_t sn0 = 0, sn1 = 0;
    int a0 = sched_alloc_ton_s2(&rs, 1, 1, 1, &sc0, &so0, &sn0);
    int a1 = sched_alloc_ton_s2(&rs, 1, 1, 1, &sc1, &so1, &sn1);
    sched_cancel_ton_s2(&rs, sc0);
    sched_complete_ton_s2(&rs, sc1, sn1);
    free(so0); free(so1);
    mutex_lock(&stat_lock); uint64_t s2_cancel_next = det.next; mutex_unlock(&stat_lock);
    tcheck(a0 > 0 && a1 > 0 && s2_cancel_next == 0,
           "scheduler ton: cancelled s2 head blocks det.next");
    sched_destroy(&rs);

    // ton-24 exhaustion with 0 survivors advances det.next == det.end
    memset(&det, 0, sizeof det);
    det.enabled = 1; det.has_end = 1; det.end = 50; total_done = 0;
    sched_init(&rs, 1, 1, 1, 0, 0);
    int zs = -1, zbf = 0; uint64_t zb = 0; uint32_t zg = 0;
    sched_alloc_ton_s1(&rs, 50, 1, &zs, &zb, &zg, &zbf);
    sched_complete_ton_s1(&rs, zs, zg, NULL, 0);
    int zex = sched_ton_check_exhausted(&rs);
    mutex_lock(&stat_lock); uint64_t znext = det.next; mutex_unlock(&stat_lock);
    tcheck(zex == 1 && znext == 50, "scheduler ton: 0-survivor exhaustion advances det.next to det.end");
    sched_destroy(&rs);

    // Ring wraparound across SCHED_RING_CAP (max_lag = 0)
    memset(&det, 0, sizeof det);
    det.enabled = 1; det.has_end = 1; det.end = (uint64_t)(SCHED_RING_CAP + 40); total_done = 0;
    sched_init(&rs, 0, 1, 1, 0, 0);
    int wrap_ok = 1;
    for (int i = 0; i < SCHED_RING_CAP + 40; i++) {
        int ws = -1; uint64_t wb = 0; uint32_t wg = 0;
        if (!sched_alloc_bip(&rs, 1, &ws, &wb, &wg)) { wrap_ok = 0; break; }
        sched_complete_bip(&rs, ws, wg);
    }
    mutex_lock(&stat_lock); uint64_t wnext = det.next; mutex_unlock(&stat_lock);
    tcheck(wrap_ok && wnext == (uint64_t)(SCHED_RING_CAP + 40),
           "scheduler bip: ring wraps cleanly past SCHED_RING_CAP");
    sched_destroy(&rs);

    // HostPool edge cases: nt > nthreads+1, nt == 1, low_priority = 1
    {
        HostPool *lhp = hostpool_create(3, 1);
        int edge_hits[16];
        memset(edge_hits, 0, sizeof edge_hits);
        hostpool_run(lhp, 32, hp_test_slice, edge_hits); // > nthreads+1
        hostpool_run(lhp, 1, hp_test_slice, edge_hits);  // inline single slice
        int edge_ok = lhp != NULL;
        for (int i = 0; i < 16; i++) if (edge_hits[i] != 2) edge_ok = 0;
        tcheck(edge_ok, "hostpool: low_priority pool handles nt > nthreads+1 and nt == 1");
        hostpool_destroy(lhp);
    }

    // Multi-threaded ton-24 stress test (s1 + backfill + s2 + FIFO merge + exhausted)
    {
        memset(&det, 0, sizeof det);
        det.enabled = 1; det.s1_next = 40; det.cursor = 40;
        det.backfill_base = 0; det.backfill_end = 40;
        det.has_end = 1; det.end = 400; total_done = 0;
        sched_init(&rs, 1, 1, 1, 100, 0);
        TonStressArg ta0 = {&rs, 1, 0}; // GPU
        TonStressArg ta1 = {&rs, 0, 0}; // CPU (stage 1 only)
        thread_t tt0, tt1;
        int ts0 = thread_start(&tt0, ton_stress_fn, &ta0, 0);
        int ts1 = thread_start(&tt1, ton_stress_fn, &ta1, 1);
        if (ts0 == 0) thread_join(&tt0);
        if (ts1 == 0) thread_join(&tt1);
        mutex_lock(&stat_lock);
        uint64_t tn = det.next, ts1n = det.s1_next;
        double td = total_done;
        mutex_unlock(&stat_lock);
        uint32_t expected_surv = ta0.surv_count + ta1.surv_count;
        tcheck(ts0 == 0 && ts1 == 0 && tn == 400 && ts1n == 400 &&
               (uint32_t)td == expected_surv && sched_ton_fifo_len(&rs) == 0,
               "scheduler ton stress: heterogeneous s1+backfill+s2 drains cleanly with exact survivor count");
        sched_destroy(&rs);
    }

    // EN: Phase 5 unit tests: GPU VRAM/max_alloc batch bounds and --random ton-24 scheduler bypass.
    // RU: Unit-тесты Фазы 5: границы пакета GPU по VRAM/max_alloc и обход s1_ring в --random ton-24.
    {
        uint32_t in_n = 0, mx_n = 0;
        backend_gpu_batch_bounds(16ull << 30, 4ull << 30, &in_n, &mx_n);
        tcheck(in_n == 16384u && mx_n == (1u << 20),
               "batch_bounds: 16 GiB GPU keeps full 1M cap");
        backend_gpu_batch_bounds(2ull << 30, 512ull << 20, &in_n, &mx_n);
        tcheck(in_n == 16384u && mx_n == (1u << 19),
               "batch_bounds: 2 GiB GPU caps max_n at 512K (1<<19) to avoid OOM");
        backend_gpu_batch_bounds(1ull << 30, 256ull << 20, &in_n, &mx_n);
        tcheck(in_n == 16384u && mx_n == (1u << 18),
               "batch_bounds: 1 GiB GPU caps max_n at 256K (1<<18)");
        backend_gpu_batch_bounds(16ull << 30, 128ull << 20, &in_n, &mx_n);
        tcheck(in_n == 16384u && mx_n == (1u << 19),
               "batch_bounds: 128 MiB max_alloc caps d_state (256 B/item) at 512K");
        backend_gpu_batch_bounds(16ull << 30, 2ull << 20, &in_n, &mx_n);
        tcheck(in_n == 8192u && mx_n == 8192u,
               "batch_bounds: tiny max_alloc keeps init_n <= max_n");
        backend_gpu_batch_bounds(8ull << 20, 512ull << 10, &in_n, &mx_n);
        tcheck(in_n == 4096u && mx_n == 4096u,
               "batch_bounds: ultra-small VRAM/max_alloc clamps cleanly to 4096 floor");
        backend_gpu_batch_bounds(0, 0, &in_n, &mx_n);
        tcheck(in_n == 16384u && mx_n == (1u << 20),
               "batch_bounds: unknown (0,0) preserves default bounds");
        mx_n = 0;
        backend_gpu_batch_bounds(1ull << 30, 0, NULL, &mx_n);
        in_n = 0;
        backend_gpu_batch_bounds(1ull << 30, 0, &in_n, NULL);
        tcheck(mx_n == (1u << 18) && in_n == 16384u,
               "batch_bounds: accepts NULL init_n or max_n pointers safely");

        // EN: --random ton-24 must allow > SCHED_RING_CAP in-flight s1 and s2 batches without
        // EN: blocking, track s1_committed, and never deadlock on TON_FIFO_HIGH_WATER (GPU returns
        // EN: 0 immediately to drain s2, while CPU producer unblocks once GPU drains below high-water).
        // RU: --random ton-24 должен выдавать > SCHED_RING_CAP пачек s1 и s2 без блокировки,
        // RU: считать s1_committed и не попадать в deadlock на TON_FIFO_HIGH_WATER (GPU сразу
        // RU: возвращает 0 и разбирает s2, а CPU-продюсер разблокируется после разбора).
        memset(&det, 0, sizeof det);
        total_done = 0;
        sched_init(&rs, 1, 0, 1, 0, 0);
        int ok_rand = 1;
        for (int k = 0; k < SCHED_RING_CAP + 24; k++) {
            int s1s = -1, bf = 0;
            uint64_t b = 0;
            uint32_t g = 0;
            if (!sched_alloc_ton_s1(&rs, 32, 1, &s1s, &b, &g, &bf) || g != 32) {
                ok_rand = 0;
                break;
            }
        }
        uint32_t s2_total = (uint32_t)(SCHED_RING_CAP + 16);
        TonCand *sv = calloc(s2_total, sizeof(TonCand));
        if (sv) {
            if (sched_complete_ton_s1(&rs, 0, 64, sv, s2_total) != 0) ok_rand = 0;
        } else {
            ok_rand = 0;
        }
        // Allocate > SCHED_RING_CAP concurrent s2 batches in --random mode before completing them.
        TonCand *s2_bufs[SCHED_RING_CAP + 16];
        int s2_got_cnt = 0;
        for (uint32_t k = 0; k < s2_total; k++) {
            int s2s = -1;
            uint32_t cn = 0;
            s2_bufs[k] = NULL;
            if (sched_alloc_ton_s2(&rs, 1, 1, 0, &s2s, &s2_bufs[k], &cn) != 1 || cn != 1 || !s2_bufs[k]) {
                ok_rand = 0;
                break;
            }
            s2_got_cnt++;
        }
        for (int k = 0; k < s2_got_cnt; k++) {
            sched_complete_ton_s2(&rs, 0, 1);
            free(s2_bufs[k]);
        }
        tcheck(ok_rand && s2_got_cnt == (int)s2_total && rs.s1_committed == 64 &&
               total_done == s2_total && sched_ton_fifo_len(&rs) == 0,
               "scheduler ton --random: bypasses s1_ring and s2_ring caps and drains cleanly");

        // EN: High-water non-deadlock check: simulate ton_fifo at TON_FIFO_HIGH_WATER; GPU s1
        // EN: returns 0 immediately (never deadlocks) so it can drain s2, while non-GPU worker
        // EN: still gets blocked until drained below TON_FIFO_HIGH_WATER.
        // RU: Проверка отсутствия deadlock на TON_FIFO_HIGH_WATER: при полном ton_fifo GPU s1
        // RU: сразу возвращает 0 (без блокировки) и разбирает s2.
        TonCand *hw = calloc(TON_FIFO_HIGH_WATER, sizeof(TonCand));
        int hw_ok = 0;
        if (hw && sched_complete_ton_s1(&rs, 0, 1, hw, TON_FIFO_HIGH_WATER) == 0) {
            int s1s = -1, bf = 0;
            uint64_t b = 0;
            uint32_t g = 0;
            int gpu_s1 = sched_alloc_ton_s1(&rs, 32, 1, &s1s, &b, &g, &bf);
            int s2s = -1;
            TonCand *pop = NULL;
            uint32_t popn = 0;
            int gpu_s2 = sched_alloc_ton_s2(&rs, 64, 1, 0, &s2s, &pop, &popn);
            if (pop) {
                sched_complete_ton_s2(&rs, s2s, popn);
                free(pop);
            }
            int cpu_s1_after = sched_alloc_ton_s1(&rs, 32, 0, &s1s, &b, &g, &bf);
            hw_ok = (gpu_s1 == 0 && gpu_s2 == 1 && popn == 64 && cpu_s1_after == 1 && g == 32);
        } else {
            free(hw);
        }
        tcheck(hw_ok,
               "scheduler ton --random: GPU returns 0 at TON_FIFO_HIGH_WATER to drain s2 and unblock CPU");
        sched_destroy(&rs);
    }

    const uint64_t STRESS_N = 1000;
    uint8_t *seen = calloc((size_t)STRESS_N, 1);
    memset(&det, 0, sizeof det);
    det.enabled = 1; det.has_end = 1; det.end = STRESS_N;
    total_done = 0;
    sched_init(&rs, 0, 1, 1, 120, 0);
    SchedStressArg sa0 = {&rs, 0, seen, 0, 0};
    SchedStressArg sa1 = {&rs, 1, seen, 0, 0};
    thread_t st0, st1;
    int ss0 = thread_start(&st0, sched_stress_fn, &sa0, 0);
    int ss1 = thread_start(&st1, sched_stress_fn, &sa1, 0);
    if (ss0 == 0) thread_join(&st0);
    if (ss1 == 0) thread_join(&st1);
    int all_seen = 1;
    for (uint64_t i = 0; i < STRESS_N; i++) if (!seen[i]) { all_seen = 0; break; }
    mutex_lock(&stat_lock);
    uint64_t final_next = det.next;
    double final_done = total_done;
    mutex_unlock(&stat_lock);
    tcheck(ss0 == 0 && ss1 == 0 && all_seen && !sa0.dup && !sa1.dup &&
           final_next == STRESS_N && (uint64_t)final_done == STRESS_N &&
           sa0.count + sa1.count == STRESS_N,
           "scheduler stress: 2 heterogeneous workers cover [0,1000) with zero gaps or duplicates");
    sched_destroy(&rs);
    free(seen);

    det = saved_det;
    total_done = saved_total;

    printf("PR 2.2 scheduler/pool self-test %s: %d failure(s)\n", fails ? "FAILED" : "passed", fails);

    // EN: PR 3.1 unit tests: hwprobe PCI ID parsing, vendor mapping, missing_deps[] rules.
    // RU: Unit-тесты PR 3.1: разбор PCI ID, имена вендоров, правила missing_deps[].
    int pr31_before = fails;
    {
        uint32_t vid = 0, did = 0;
        tcheck(hwprobe_parse_win_pci_id("PCI\\VEN_10DE&DEV_2705&SUBSYS_00000000&REV_A1\\4&1234", &vid, &did) == 1 &&
               vid == 0x10DEu && did == 0x2705u,
               "hwprobe: parses uppercase Windows PCI VEN/DEV");
        tcheck(hwprobe_parse_win_pci_id("pci\\ven_1002&dev_164e", &vid, &did) == 1 &&
               vid == 0x1002u && did == 0x164Eu,
               "hwprobe: parses lowercase Windows PCI VEN/DEV");
        tcheck(hwprobe_parse_win_pci_id("ROOT\\BASICDISPLAY\\0000", &vid, &did) == 0,
               "hwprobe: rejects non-PCI DeviceID");
        tcheck(hwprobe_parse_win_pci_id("USB\\VID_1234&PID_5678&VEN_10DE&DEV_2705", &vid, &did) == 0,
               "hwprobe: rejects non-PCI prefix with embedded VEN/DEV");
        tcheck(hwprobe_parse_win_pci_id("PCI\\FOOVEN_10DE&DEV_2705", &vid, &did) == 0,
               "hwprobe: rejects missing delimiter before VEN_");
        tcheck(hwprobe_parse_win_pci_id("PCI\\VEN_10DE&DEV_27051", &vid, &did) == 0,
               "hwprobe: rejects 5-digit DEV_ token");
        tcheck(hwprobe_parse_win_pci_id("PCI\\VEN_10GG&DEV_2705", &vid, &did) == 0,
               "hwprobe: rejects invalid hex digits");
        tcheck(strcmp(hwprobe_vendor_name(0x10DEu), "nvidia") == 0 &&
               strcmp(hwprobe_vendor_name(0x1002u), "amd") == 0 &&
               strcmp(hwprobe_vendor_name(0x8086u), "intel") == 0 &&
               strcmp(hwprobe_vendor_name(0x1414u), "microsoft") == 0 &&
               strcmp(hwprobe_vendor_name(0x9999u), "unknown") == 0,
               "hwprobe: vendor name mapping");

        HwMissingDep deps[HWPROBE_MAX_DEPS];
        HwPciGpu basic = {0x1414u, 0x008Cu, "microsoft", "Microsoft Basic Display Adapter", "", 1};
        int nd = hwprobe_build_missing_deps(&basic, 1, 0, 0, 0, 0, 0, 0, 1, 0, deps, HWPROBE_MAX_DEPS);
        tcheck(nd == 1 && strcmp(deps[0].code, "basic_display_adapter") == 0 && !deps[0].url[0],
               "hwprobe: basic adapter emits basic_display_adapter without hardcoded vendor URL");

        HwPciGpu nv = {0x10DEu, 0x2705u, "nvidia", "RTX", "0000:01:00.0", 0};
        nd = hwprobe_build_missing_deps(&nv, 1, 0, 0, 0, 0, 0, 0, 0, 1, deps, HWPROBE_MAX_DEPS);
        int has_w5 = 0, has_nv_miss = 0;
        for (int i = 0; i < nd; i++) {
            if (strcmp(deps[i].code, "w5addr_missing") == 0) has_w5 = 1;
            if (strcmp(deps[i].code, "cuda_driver_missing") == 0 &&
                strcmp(deps[i].severity, "warn") == 0 && !deps[i].pkg_apt[0]) has_nv_miss = 1;
        }
        tcheck(has_w5 && has_nv_miss,
               "hwprobe: NVIDIA missing CUDA + missing w5addr emit expected recs without apt pkg");

        nd = hwprobe_build_missing_deps(&nv, 1, 0, 0, 1, 0, 1, 0, 1, 1, deps, HWPROBE_MAX_DEPS);
        tcheck(nd == 1 && strcmp(deps[0].code, "cuda_driver_missing") == 0 &&
               strcmp(deps[0].severity, "info") == 0,
               "hwprobe: NVIDIA with OpenCL available downgrades cuda_driver_missing to info");

        HwPciGpu amd_intel[2] = {
            {0x1002u, 0x164Eu, "amd", "Radeon", "0000:0a:00.0", 0},
            {0x8086u, 0x56A0u, "intel", "Arc", "0000:0b:00.0", 0},
        };
        nd = hwprobe_build_missing_deps(amd_intel, 2, 0, 0, 0, 0, 0, 1, 1, 1, deps, HWPROBE_MAX_DEPS);
        tcheck(nd == 1 && strcmp(deps[0].code, "dri_permission_denied") == 0,
               "hwprobe: dri_eacces suppresses redundant ICD missing warnings");

        nd = hwprobe_build_missing_deps(amd_intel, 2, 0, 0, 0, 0, 0, 0, 1, 1, deps, HWPROBE_MAX_DEPS);
        int has_loader = 0, has_amd = 0, has_intel = 0;
        for (int i = 0; i < nd; i++) {
            if (strcmp(deps[i].code, "opencl_icd_loader_missing") == 0 && deps[i].pkg_apt[0]) has_loader = 1;
            if (strcmp(deps[i].code, "amd_opencl_icd_missing") == 0 && deps[i].pkg_apt[0]) has_amd = 1;
            if (strcmp(deps[i].code, "intel_opencl_icd_missing") == 0 && deps[i].pkg_apt[0]) has_intel = 1;
        }
        tcheck(has_loader && has_amd && has_intel,
               "hwprobe: Linux AMD+Intel missing ICD emits distro packages");

        nd = hwprobe_build_missing_deps(amd_intel, 2, 0, 0, 0, 0, 0, 0, 1, 0, deps, HWPROBE_MAX_DEPS);
        int any_linux_pkg = 0;
        for (int i = 0; i < nd; i++) {
            if (deps[i].pkg_apt[0] || deps[i].pkg_dnf[0] || deps[i].pkg_pacman[0] || deps[i].pkg_zypper[0])
                any_linux_pkg = 1;
        }
        tcheck(!any_linux_pkg, "hwprobe: Windows omits Linux distro package names");

        nd = hwprobe_build_missing_deps(&nv, 1, 0, 1, 0, 1, 1, 0, 1, 1, deps, HWPROBE_MAX_DEPS);
        int has_cc = 0, has_oc = 0;
        for (int i = 0; i < nd; i++) {
            if (strcmp(deps[i].code, "cuda_driver_crashed") == 0 &&
                strstr(deps[i].summary, "CPU fallback") != NULL) has_cc = 1;
            if (strcmp(deps[i].code, "opencl_driver_crashed") == 0) has_oc = 1;
        }
        tcheck(has_cc && has_oc, "hwprobe: crashed probes emit accurate fallback summaries");

        // Hybrid NVIDIA + AMD system: working NVIDIA OpenCL must not suppress missing AMD ICD.
        HwPciGpu hybrid[2] = {
            {0x10DEu, 0x2705u, "nvidia", "RTX", "0000:01:00.0", 0},
            {0x1002u, 0x164Eu, "amd", "Radeon", "0000:0a:00.0", 0},
        };
        nd = hwprobe_build_missing_deps_ex(hybrid, 2, 1, 0, 1, 0, 1, 0, 0, 1, 0, 1, 1, deps, HWPROBE_MAX_DEPS);
        int hybrid_amd = 0;
        for (int i = 0; i < nd; i++)
            if (strcmp(deps[i].code, "amd_opencl_icd_missing") == 0) hybrid_amd = 1;
        tcheck(hybrid_amd == 1, "hwprobe: working NVIDIA OpenCL does not suppress missing AMD ICD on hybrid GPU");
    }

    printf("PR 3.1 hwprobe self-test %s: %d failure(s)\n", (fails - pr31_before) ? "FAILED" : "passed", fails - pr31_before);

    // EN: Phase 3 self-test: OS process priority, extended control commands, and zero-downtime
    // EN: refcounted TargetSnapshot hot-reload (Variant B).
    // RU: Self-test Phase 3: приоритет процесса ОС, расширенные команды control и горячая
    // RU: перезагрузка целей через TargetSnapshot со счётчиком ссылок (Вариант B).
    int p3_before = fails;
    {
        // 1. Priority parsing & names + safe normal priority set
        tcheck(platform_parse_priority("below") == PRIO_BELOW &&
               platform_parse_priority("NORMAL") == PRIO_NORMAL &&
               platform_parse_priority("Above") == PRIO_ABOVE &&
               platform_parse_priority("high") == PRIO_HIGH &&
               platform_parse_priority("realtime") == -1 &&
               platform_parse_priority("") == -1,
               "priority: parses below/normal/above/high and rejects realtime/invalid");
        tcheck(!strcmp(platform_priority_name(PRIO_BELOW), "below") &&
               !strcmp(platform_priority_name(PRIO_NORMAL), "normal") &&
               !strcmp(platform_priority_name(PRIO_ABOVE), "above") &&
               !strcmp(platform_priority_name(PRIO_HIGH), "high"),
               "priority: canonical names match");
        tcheck(platform_set_process_priority(PRIO_NORMAL) == 0,
               "priority: setting normal process priority succeeds");

        // 2. Extended control_poll_ex: priority and reload commands
        char p3_base[4096], cdir[4096], cfile[4096], tfile[4096], ckfile[4096];
        selftest_temp_dir(p3_base, sizeof p3_base);
        snprintf(cdir, sizeof cdir, "%s%cp3-test-%d", p3_base, PATH_SEP, process_id());
        mkdir_p(cdir);
        snprintf(cfile, sizeof cfile, "%s%ccontrol.txt", cdir, PATH_SEP);
        snprintf(tfile, sizeof tfile, "%s%clive_targets.txt", cdir, PATH_SEP);
        snprintf(ckfile, sizeof ckfile, "%s%cjob.checkpoint", cdir, PATH_SEP);

        tcheck(control_init(cfile) == 1, "control_ex: control_init accepts local path");
        tcheck(control_targets_init(tfile) == 1, "control_ex: control_targets_init accepts local path");
        tcheck(control_targets_init("") == 0, "control_ex: empty targets path resets to uninitialized");
#ifdef _WIN32
        tcheck(control_targets_init("\\\\server\\share\\t.txt") == -1,
               "control_ex: UNC targets path rejected fail-closed");
#endif
        tcheck(control_targets_init(tfile) == 1, "control_ex: control_targets_init re-initialized");

        ControlCmd cmd = {0};
        FILE *cf = fopen(cfile, "wb");
        if (cf) { fputs("priority above\n", cf); fclose(cf); }
        tcheck(control_poll_ex(&cmd) == CONTROL_CMD_PRIORITY && cmd.priority == PRIO_ABOVE,
               "control_ex: parses 'priority above'");

        cf = fopen(cfile, "wb");
        if (cf) { fputs("PRIORITY realtime\n", cf); fclose(cf); }
        tcheck(control_poll_ex(&cmd) == CONTROL_CMD_NONE,
               "control_ex: rejects 'priority realtime'");

        cf = fopen(cfile, "wb");
        if (cf) { fputs("reload 42\n", cf); fclose(cf); }
        tcheck(control_poll_ex(&cmd) == CONTROL_CMD_RELOAD_TARGETS && cmd.reload_seq == 42,
               "control_ex: parses 'reload 42'");

        cf = fopen(cfile, "wb");
        if (cf) { fputs("reload 0\n", cf); fclose(cf); }
        tcheck(control_poll_ex(&cmd) == CONTROL_CMD_NONE,
               "control_ex: rejects 'reload 0'");

        cf = fopen(cfile, "wb");
        if (cf) { fputs("reload 9999999999999999999999999\n", cf); fclose(cf); }
        tcheck(control_poll_ex(&cmd) == CONTROL_CMD_NONE,
               "control_ex: rejects overflowing reload seq");

        // 3. Non-fatal live targets file parser: valid and invalid payloads
        const char *good_t1 =
            "format = gramvanity-targets\n"
            "version = 1\n"
            "\n"
            "[target]\n"
            "label = Alpha\n"
            "suffix = AAAA\n"
            "count = 5\n"
            "\n"
            "[target]\n"
            "label = Gamma\n"
            "suffix = GGGG\n"
            "count = 2\n";
        FILE *tf = fopen(tfile, "wb");
        if (tf) { fputs(good_t1, tf); fclose(tf); }
        char *rbuf = NULL;
        size_t rlen = 0;
        char rerr[256] = "";
        tcheck(control_targets_read(&rbuf, &rlen, CONTROL_TARGETS_MAX_BYTES, rerr, sizeof rerr) == 0 &&
               rbuf != NULL && rlen == strlen(good_t1),
               "live_targets: control_targets_read reads valid file");
        TargetSnapshot *snap1 = NULL;
        tcheck(targets_parse_live_text(rbuf, rlen, cdir, &snap1, rerr, sizeof rerr) == 0 &&
               snap1 != NULL && snap1->n_targets == 2 &&
               !strcmp(snap1->targets[0].label, "Alpha") &&
               !strcmp(snap1->targets[1].label, "Gamma"),
               "live_targets: parses valid 2-target file");
        free(rbuf);

        // Invalid payloads must fail cleanly (non-fatal) with error messages
        TargetSnapshot *bad_snap = NULL;
        const char *bad_hdr = "[target]\nsuffix = AAAA\n";
        tcheck(targets_parse_live_text(bad_hdr, strlen(bad_hdr), cdir, &bad_snap, rerr, sizeof rerr) != 0 &&
               bad_snap == NULL && rerr[0] != 0,
               "live_targets: rejects missing format/version header non-fatally");
        const char *bad_pre =
            "format = gramvanity-targets\nversion = 1\n[target]\nlabel = Bad\nprefix = ZZZZ\n";
        tcheck(targets_parse_live_text(bad_pre, strlen(bad_pre), cdir, &bad_snap, rerr, sizeof rerr) != 0 &&
               bad_snap == NULL,
               "live_targets: rejects impossible non-ABCD prefix non-fatally");
        const char *bad_rng =
            "format = gramvanity-targets\nversion = 1\n[target]\nlabel = Bad\nsuffix = [z-a]\n";
        tcheck(targets_parse_live_text(bad_rng, strlen(bad_rng), cdir, &bad_snap, rerr, sizeof rerr) != 0 &&
               bad_snap == NULL,
               "live_targets: rejects inverted character range non-fatally");
        const char *bad_empty =
            "format = gramvanity-targets\nversion = 1\n";
        tcheck(targets_parse_live_text(bad_empty, strlen(bad_empty), cdir, &bad_snap, rerr, sizeof rerr) != 0 &&
               bad_snap == NULL,
               "live_targets: rejects empty target list non-fatally");

        // 4. Zero-downtime refcounted swap, hit-count preservation, concurrent ref safety & propagation
        if (snap1) {
            snap1->targets[0].hits = 3;
            snap1->targets[0].suf_hits[0] = 3;
            mutex_lock(&stat_lock);
            TargetSnapshot *prev0 = target_snap_swap_locked(snap1, 1);
            mutex_unlock(&stat_lock);
            target_snap_release(prev0);

            // Simulate an in-flight worker batch + hit holding snap1 while reload swaps in snap2
            TargetSnapshot *held = target_snap_acquire();
            tcheck(held == snap1 && held->refcount == 2,
                   "live_targets: in-flight acquire increments refcount to 2");

            const char *good_t2 =
                "format = gramvanity-targets\n"
                "version = 1\n"
                "[target]\n"
                "label = Alpha\n"
                "suffix = AAAA\n"
                "count = 10\n"
                "[target]\n"
                "label = Beta\n"
                "suffix = BBBB\n"
                "count = 1\n";
            TargetSnapshot *snap2 = NULL;
            tcheck(targets_parse_live_text(good_t2, strlen(good_t2), cdir, &snap2, rerr, sizeof rerr) == 0 &&
                   snap2 != NULL && snap2->n_targets == 2,
                   "live_targets: parses reload generation 5");

            if (snap2) {
                mutex_lock(&stat_lock);
                TargetSnapshot *old1 = target_snap_swap_locked(snap2, 5);
                mutex_unlock(&stat_lock);
                target_snap_release(old1); // engine drops its ref; held still keeps snap1 alive!

                char addrA[49] = "UQA00000000000000000000000000000000000000000AAAA";
                char addrB[49] = "UQA00000000000000000000000000000000000000000BBBB";
                char addrG[49] = "UQA00000000000000000000000000000000000000000GGGG";

                tcheck(targets_snap_match_all(held, addrG, NULL) == 1,
                       "live_targets: held old snapshot still matches dropped target safely");
                tcheck(targets_snap_match_all(snap2, addrG, NULL) == 0 &&
                       targets_snap_match_all(snap2, addrB, NULL) == 1 &&
                       targets_snap_match_all(snap2, addrA, NULL) == 1,
                       "live_targets: active snapshot matches new set and drops removed target");
                tcheck(snap2->gen == 5 && snap2->targets[0].hits == 3 && snap2->targets[0].suf_hits[0] == 3 &&
                       snap2->targets[0].count == 10 && snap2->targets[1].hits == 0,
                       "live_targets: swap preserves unchanged target hits and applies updated count");

                // Concurrent hit on held snap1 propagates to active snap2
                mutex_lock(&stat_lock);
                targets_propagate_hit_locked(held, 0, 0, 1, addrA, addrA, addrA);
                mutex_unlock(&stat_lock);
                tcheck(snap2->targets[0].hits == 4 && snap2->targets[0].suf_hits[0] == 4,
                       "live_targets: concurrent hit on old snapshot propagates to active snapshot");

                // Oversized target label (> MAX_TARGET_LABEL - 1 bytes) must fail non-fatally (no die())
                char big_lbl[256];
                memset(big_lbl, 'A', 200);
                big_lbl[200] = 0;
                char bad_lbl_txt[512];
                snprintf(bad_lbl_txt, sizeof bad_lbl_txt,
                         "format = gramvanity-targets\nversion = 1\n[target]\nlabel = %s\nsuffix = AAAA\n", big_lbl);
                TargetSnapshot *bad_lbl_snap = NULL;
                tcheck(targets_parse_live_text(bad_lbl_txt, strlen(bad_lbl_txt), cdir, &bad_lbl_snap, rerr, sizeof rerr) != 0 &&
                       bad_lbl_snap == NULL,
                       "live_targets: oversized label rejected non-fatally");

                // Unsafe live out path (UNC / traversal) rejected non-fatally
                const char *bad_out_txt = "format = gramvanity-targets\nversion = 1\n[target]\nsuffix = AAAA\nout = \\\\server\\share\n";
                TargetSnapshot *bad_out_snap = NULL;
                tcheck(targets_parse_live_text(bad_out_txt, strlen(bad_out_txt), cdir, &bad_out_snap, rerr, sizeof rerr) != 0 &&
                       bad_out_snap == NULL,
                       "live_targets: UNC out path rejected non-fatally");

                // all_targets_done() flips 0 -> 1 and 1 -> 0 across live hot-reload
                const char *done_txt = "format = gramvanity-targets\nversion = 1\n[target]\nlabel = Alpha\nsuffix = AAAA\ncount = 4\n";
                TargetSnapshot *snap3 = NULL;
                tcheck(targets_parse_live_text(done_txt, strlen(done_txt), cdir, &snap3, rerr, sizeof rerr) == 0 && snap3 != NULL,
                       "live_targets: parse snap3 with count=4 matching existing hits=4");
                if (snap3) {
                    mutex_lock(&stat_lock);
                    TargetSnapshot *old2 = target_snap_swap_locked(snap3, 3);
                    mutex_unlock(&stat_lock);
                    target_snap_release(old2);
                    tcheck(all_targets_done() == 1, "live_targets: all_targets_done() flips 0->1 when reloaded count reached");

                    const char *more_txt = "format = gramvanity-targets\nversion = 1\n[target]\nlabel = Alpha\nsuffix = AAAA\ncount = 10\n[target]\nlabel = Beta\nsuffix = BBBB\ncount = 2\n";
                    TargetSnapshot *snap4 = NULL;
                    tcheck(targets_parse_live_text(more_txt, strlen(more_txt), cdir, &snap4, rerr, sizeof rerr) == 0 && snap4 != NULL,
                           "live_targets: parse snap4 restoring unfinished targets");
                    if (snap4) {
                        mutex_lock(&stat_lock);
                        TargetSnapshot *old3 = target_snap_swap_locked(snap4, 4);
                        mutex_unlock(&stat_lock);
                        target_snap_release(old3);
                        tcheck(all_targets_done() == 0 && snap4->targets[0].hits == 4 && snap4->targets[1].hits == 0,
                               "live_targets: all_targets_done() flips 1->0 and preserves Alpha=4 without corrupting Beta");
                    }
                }

                // Checkpoint save + load roundtrip reflects reloaded targets
                opt.mode = TG;
                opt.form = FORM_UQ;
                opt.testnet = 0;
                det.enabled = 1;
                snprintf(det.checkpoint_path, sizeof det.checkpoint_path, "%s", ckfile);
                snprintf(job_dir, sizeof job_dir, "%s", cdir);
                memset(det.key, 0x5A, 32);
                tcheck(checkpoint_save() == 0, "live_targets: checkpoint_save succeeds after hot-reload");
                struct Checkpoint ckin = {0};
                tcheck(checkpoint_load(ckfile, &ckin, rerr, sizeof rerr) == 0 &&
                       ckin.n_targets == 2 &&
                       !strcmp(ckin.targets[0].label, "Alpha") && ckin.targets[0].hits == 4 &&
                       ckin.targets[0].count == 10 &&
                       !strcmp(ckin.targets[1].label, "Beta") && !strcmp(ckin.targets[1].suffix[0], "BBBB"),
                       "live_targets: checkpoint roundtrip preserves hot-reloaded targets and hits");
                checkpoint_free(&ckin);
            }
            target_snap_release(held);
        }

        // 5. Per-target --exclude pre:suf pairs (AND Any-of selective pair muting)
        {
            const char *excl_txt =
                "format = gramvanity-targets\n"
                "version = 1\n"
                "[target]\n"
                "label = ExclTest\n"
                "prefix = A,B\n"
                "suffix = XX,YY\n"
                "match = and\n"
                "exclude = B:YY\n"
                "count = 1\n";
            TargetSnapshot *esnap = NULL;
            tcheck(targets_parse_live_text(excl_txt, strlen(excl_txt), cdir, &esnap, rerr, sizeof rerr) == 0 &&
                   esnap != NULL && esnap->n_targets == 1 && esnap->targets[0].n_excl == 1,
                   "exclude: live parser accepts valid exclude pair");
            if (esnap) {
                char a_ax[49] = "UQA0000000000000000000000000000000000000000000XX";
                char a_ay[49] = "UQA0000000000000000000000000000000000000000000YY";
                char a_bx[49] = "UQB0000000000000000000000000000000000000000000XX";
                char a_by[49] = "UQB0000000000000000000000000000000000000000000YY";
                uint8_t m = 0;
                tcheck(target_matches(&esnap->targets[0], a_ax) == 1 &&
                       target_matches(&esnap->targets[0], a_ay) == 1 &&
                       target_matches(&esnap->targets[0], a_bx) == 1 &&
                       target_matches(&esnap->targets[0], a_by) == 0,
                       "exclude: target_matches accepts 3 active pairs and rejects excluded B:YY");
                tcheck(targets_snap_match_all(esnap, a_ax, &m) == 1 && m == 1 &&
                       targets_snap_match_all(esnap, a_ay, &m) == 1 && m == 1 &&
                       targets_snap_match_all(esnap, a_bx, &m) == 1 && m == 1,
                       "exclude: fast NFA matcher accepts all 3 active pairs");
                m = 0;
                tcheck(targets_snap_match_all(esnap, a_by, &m) == 0 && m == 0,
                       "exclude: fast NFA matcher rejects excluded B:YY");

                double p_got = target_probability_ex(&esnap->targets[0], 0);
                double p_want = 3.0 * (1.0 / 4.0) * (1.0 / (64.0 * 64.0));
                tcheck(fabs(p_got - p_want) < 1e-12,
                       "exclude: single-form probability subtracts excluded pair accurately");
                double p_both_got = target_probability_ex(&esnap->targets[0], 1);
                tcheck(p_both_got > p_got * 1.9 && p_both_got <= p_got * 2.0 + 1e-12,
                       "exclude: FORM_BOTH probability accounts for excluded pair");

                // Swap in and verify checkpoint save + load roundtrip preserves exclude
                mutex_lock(&stat_lock);
                TargetSnapshot *old_e = target_snap_swap_locked(esnap, 6);
                mutex_unlock(&stat_lock);
                target_snap_release(old_e);

                tcheck(checkpoint_save() == 0, "exclude: checkpoint_save writes exclude lines");
                struct Checkpoint cke = {0};
                tcheck(checkpoint_load(ckfile, &cke, rerr, sizeof rerr) == 0 &&
                       cke.n_targets == 1 && cke.targets[0].n_exclude == 1 &&
                       !strcmp(cke.targets[0].exclude[0], "B:YY"),
                       "exclude: checkpoint_load restores exclude pair");
                checkpoint_free(&cke);

                // Changing exclusions must NOT preserve hits across hot-reload (different spec)
                esnap->targets[0].hits = 2;
                const char *excl_txt2 =
                    "format = gramvanity-targets\n"
                    "version = 1\n"
                    "[target]\n"
                    "label = ExclTest\n"
                    "prefix = A,B\n"
                    "suffix = XX,YY\n"
                    "match = and\n"
                    "exclude = A:XX\n"
                    "count = 5\n";
                TargetSnapshot *esnap2 = NULL;
                tcheck(targets_parse_live_text(excl_txt2, strlen(excl_txt2), cdir, &esnap2, rerr, sizeof rerr) == 0 &&
                       esnap2 != NULL,
                       "exclude: parses modified exclude set");
                if (esnap2) {
                    mutex_lock(&stat_lock);
                    TargetSnapshot *old_e2 = target_snap_swap_locked(esnap2, 7);
                    mutex_unlock(&stat_lock);
                    target_snap_release(old_e2);
                    tcheck(esnap2->targets[0].hits == 0,
                           "exclude: changing excluded pairs resets target hits cleanly");
                }
            }

            // Invalid exclude specifications must be rejected non-fatally
            const char *bad_excl_or =
                "format = gramvanity-targets\nversion = 1\n[target]\nprefix = A,B\nsuffix = XX,YY\nmatch = or\nexclude = B:YY\n";
            const char *bad_excl_fmt =
                "format = gramvanity-targets\nversion = 1\n[target]\nprefix = A,B\nsuffix = XX,YY\nmatch = and\nexclude = BYY\n";
            const char *bad_excl_all =
                "format = gramvanity-targets\nversion = 1\n[target]\nprefix = A,B\nsuffix = XX,YY\nmatch = and\nall_patterns = 1\nexclude = B:YY\n";
            const char *bad_excl_zero =
                "format = gramvanity-targets\nversion = 1\n[target]\nprefix = A,B\nsuffix = XX,YY\nmatch = and\nexclude = A:XX,A:YY,B:XX,B:YY\n";
            const char *ood_dup_excl =
                "format = gramvanity-targets\nversion = 1\n[target]\nprefix = A,B\nsuffix = XX,YY\nmatch = and\nexclude = B:YY,B:YY,[A-D]:Z\n";
            TargetSnapshot *bs1 = NULL, *bs2 = NULL, *bs3 = NULL, *bs4 = NULL, *es_ood = NULL;
            tcheck(targets_parse_live_text(bad_excl_or, strlen(bad_excl_or), cdir, &bs1, rerr, sizeof rerr) != 0 && bs1 == NULL,
                   "exclude: rejects exclude combined with match = or");
            tcheck(targets_parse_live_text(bad_excl_fmt, strlen(bad_excl_fmt), cdir, &bs2, rerr, sizeof rerr) != 0 && bs2 == NULL,
                   "exclude: rejects malformed pair without ':'");
            tcheck(targets_parse_live_text(bad_excl_all, strlen(bad_excl_all), cdir, &bs3, rerr, sizeof rerr) != 0 && bs3 == NULL,
                   "exclude: rejects exclude combined with all_patterns = 1");
            tcheck(targets_parse_live_text(bad_excl_zero, strlen(bad_excl_zero), cdir, &bs4, rerr, sizeof rerr) != 0 && bs4 == NULL,
                   "exclude: rejects target when exclusions leave zero matching probability");
            tcheck(targets_parse_live_text(ood_dup_excl, strlen(ood_dup_excl), cdir, &es_ood, rerr, sizeof rerr) == 0 && es_ood != NULL,
                   "exclude: accepts deduplicated and out-of-domain excludes without false zero");
            if (es_ood) {
                double p_ood = target_probability_ex(&es_ood->targets[0], 0);
                double p_expect3 = 3.0 * (1.0 / 4.0) * (1.0 / (64.0 * 64.0));
                tcheck(es_ood->targets[0].n_excl == 2 && fabs(p_ood - p_expect3) < 1e-12,
                       "exclude: deduplicates identical excludes and ignores out-of-domain exclude in probability");
                target_snap_release(es_ood);
            }

            // 6. Wave 1 security & parser regression tests (B-H1, B-H2, B-H3, B-M1, B-M2, B-M6, B-L3)
            {
                // B-M1: overlapping --exclude must NOT falsely reject valid remaining addresses
                const char *ov_ok_txt =
                    "format = gramvanity-targets\nversion = 1\n[target]\n"
                    "prefix = A\nsuffix = [a-d]\nmatch = and\nexclude = A:[a-b],A:[a-c]\n";
                TargetSnapshot *ov_ok = NULL;
                tcheck(targets_parse_live_text(ov_ok_txt, strlen(ov_ok_txt), cdir, &ov_ok, rerr, sizeof rerr) == 0 &&
                       ov_ok != NULL,
                       "exclude: overlapping excludes leaving A...d are accepted (no false zero)");
                if (ov_ok) {
                    double p_ov = target_probability_ex(&ov_ok->targets[0], 0);
                    double p_want_ov = (1.0 / 4.0) * (1.0 / 64.0);
                    tcheck(fabs(p_ov - p_want_ov) < 1e-12,
                           "exclude: overlapping excludes compute exact remaining probability 1/256");
                    target_snap_release(ov_ok);
                }
                // Full coverage via overlapping excludes MUST still be rejected
                const char *ov_full_txt =
                    "format = gramvanity-targets\nversion = 1\n[target]\n"
                    "prefix = A\nsuffix = [a-d]\nmatch = and\nexclude = A:[a-c],A:[b-d]\n";
                TargetSnapshot *ov_full = NULL;
                tcheck(targets_parse_live_text(ov_full_txt, strlen(ov_full_txt), cdir, &ov_full, rerr, sizeof rerr) != 0 &&
                       ov_full == NULL,
                       "exclude: overlapping excludes covering entire target are rejected");

                // B-M2: mixed-slash UNC and embedded NUL byte in live targets
                const char *bad_unc1 =
                    "format = gramvanity-targets\nversion = 1\n[target]\nsuffix = gram\nout = /\\server\\share\n";
                const char *bad_unc2 =
                    "format = gramvanity-targets\nversion = 1\n[target]\nsuffix = gram\nout = \\/server/share\n";
                const char bad_nul[] = "format = gramvanity-targets\nversion = 1\n[target]\nsuffix = \0gram\n";
                TargetSnapshot *bu1 = NULL, *bu2 = NULL, *bnul = NULL;
                tcheck(targets_parse_live_text(bad_unc1, strlen(bad_unc1), cdir, &bu1, rerr, sizeof rerr) != 0 && !bu1,
                       "live_targets: rejects mixed-slash UNC /\\server\\share");
                tcheck(targets_parse_live_text(bad_unc2, strlen(bad_unc2), cdir, &bu2, rerr, sizeof rerr) != 0 && !bu2,
                       "live_targets: rejects mixed-slash UNC \\/server/share");
                tcheck(targets_parse_live_text(bad_nul, sizeof(bad_nul) - 1, cdir, &bnul, rerr, sizeof rerr) != 0 && !bnul,
                       "live_targets: rejects embedded NUL byte");

                // B-H1 & B-M2 & B-M6: checkpoint unsafe target name, \x00 escape, > INT_MAX hits, directory
                char badcp[4096], cpbody[2048];
                snprintf(badcp, sizeof badcp, "%s%cbad-sec.checkpoint", cdir, PATH_SEP);
                struct Checkpoint badin = {0};
                const char *bad_names[] = {"../escape", "a/b", "a\\b", "a+b", "\xD0\x9F\xD0\xB0\xD1\x88\xD0\xB0"};
                int all_names_rejected = 1;
                for (size_t ni = 0; ni < sizeof bad_names / sizeof bad_names[0]; ni++) {
                    size_t bl = (size_t)snprintf(cpbody, sizeof cpbody,
                        "format = gramvanity-checkpoint\nversion = 1\nmode = tg-wallet\nnext = 1\n"
                        "key = 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
                        "[target]\nname = \"%s\"\nsuffix = gram\n", bad_names[ni]);
                    test_write_cp(badcp, cpbody, bl);
                    if (checkpoint_load(badcp, &badin, rerr, sizeof rerr) == 0) {
                        all_names_rejected = 0;
                        checkpoint_free(&badin);
                    }
                }
                tcheck(all_names_rejected, "checkpoint: rejects path traversal, '+', and non-ASCII target names");

                // duplicate target names in one checkpoint rejected
                size_t bl_dup = (size_t)snprintf(cpbody, sizeof cpbody,
                    "format = gramvanity-checkpoint\nversion = 1\nmode = tg-wallet\nnext = 1\n"
                    "key = 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
                    "[target]\nname = dup1\nsuffix = gram\n"
                    "[target]\nname = dup1\nsuffix = Money\n");
                test_write_cp(badcp, cpbody, bl_dup);
                tcheck(checkpoint_load(badcp, &badin, rerr, sizeof rerr) == -1,
                       "checkpoint: rejects duplicate target names in a single checkpoint");

                // \x00 in quoted value rejected
                size_t bl_nul = (size_t)snprintf(cpbody, sizeof cpbody,
                    "format = gramvanity-checkpoint\nversion = 1\nmode = tg-wallet\nnext = 1\n"
                    "key = 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
                    "[target]\nname = ok1\nlabel = \"ab\\x00cd\"\nsuffix = gram\n");
                test_write_cp(badcp, cpbody, bl_nul);
                tcheck(checkpoint_load(badcp, &badin, rerr, sizeof rerr) == -1,
                       "checkpoint: rejects \\x00 escape in quoted value");

                // hits > INT_MAX rejected
                size_t bl_ovf = (size_t)snprintf(cpbody, sizeof cpbody,
                    "format = gramvanity-checkpoint\nversion = 1\nmode = tg-wallet\nnext = 1\n"
                    "key = 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
                    "[target]\nname = ok1\nhits = 2147483648\nsuffix = gram\n");
                test_write_cp(badcp, cpbody, bl_ovf);
                tcheck(checkpoint_load(badcp, &badin, rerr, sizeof rerr) == -1,
                       "checkpoint: rejects target hits > INT_MAX");

                // unique_hits > INT_MAX rejected
                size_t bl_uovf = (size_t)snprintf(cpbody, sizeof cpbody,
                    "format = gramvanity-checkpoint\nversion = 1\nmode = tg-wallet\nnext = 1\n"
                    "unique_hits = 2147483648\n"
                    "key = 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
                    "[target]\nname = ok1\nsuffix = gram\n");
                test_write_cp(badcp, cpbody, bl_uovf);
                tcheck(checkpoint_load(badcp, &badin, rerr, sizeof rerr) == -1,
                       "checkpoint: rejects unique_hits > INT_MAX");

                // directory rejected by read_regular_file / checkpoint_load
                tcheck(checkpoint_load(cdir, &badin, rerr, sizeof rerr) == -1,
                       "checkpoint: rejects directory as non-regular file");
                remove(badcp);

                // B-H2 & B-H3: fopen_new_secret and write_new_secret O_EXCL semantics
                char secf[4096];
                snprintf(secf, sizeof secf, "%s%csec-test.txt", cdir, PATH_SEP);
                remove(secf);
                FILE *sfp = fopen_new_secret(secf);
                int sf_ok = 0;
                if (sfp) {
                    fputs("secret-line\n", sfp);
                    sf_ok = (fclose(sfp) == 0);
                }
                uint8_t *rd_buf = NULL;
                size_t rd_len = 0;
                tcheck(sf_ok && read_regular_file(secf, 4096, &rd_buf, &rd_len) == 0 &&
                       rd_len >= 11 && memcmp(rd_buf, "secret-line", 11) == 0,
                       "platform: fopen_new_secret writes readable secret file");
                free(rd_buf);
                tcheck(write_new_secret(secf, (const uint8_t *)"x", 1) == -1,
                       "platform: write_new_secret refuses to overwrite existing file");
                remove(secf);

                // B-L3: gpulock_read_metadata cap == 0 and control_init mixed-slash UNC
                char mbuf[4] = "xyz";
                tcheck(gpulock_read_metadata(cfile, mbuf, 0) == 0,
                       "gpulock: read_metadata with cap == 0 returns 0 safely");
                tcheck(control_init("/\\server\\share\\ctrl.txt") == -1,
                       "control: mixed-slash UNC path rejected fail-closed");
            }
        }
        remove(cfile);
        remove(tfile);
        remove(ckfile);
        control_init(NULL);
        control_targets_init(NULL);
        selftest_rmdir_best_effort(cdir);
        selftest_rmdir_best_effort(p3_base);
    }
    printf("Phase 3 priority/hot-reload self-test %s: %d failure(s)\n", (fails - p3_before) ? "FAILED" : "passed", fails - p3_before);
    return fails ? 1 : 0;
}
