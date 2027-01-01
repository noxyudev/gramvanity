// EN: pattern.c - target blocks and their patterns: parsing, compilation, matching and probability.
// EN: Also holds the UTF-8 codec, the CP1251 fallback and the Cyrillic transliteration used to turn
// EN: --target names into safe file-name ids.
// RU: pattern.c - блоки целей и их шаблоны: разбор, компиляция, сопоставление и вероятность.
// RU: Здесь же UTF-8-кодек, запасной разбор CP1251 и кириллическая транслитерация, превращающая
// RU: имена --target в безопасные идентификаторы для имён файлов.
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "pattern.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// EN: Target storage and the current --target block: targets grows on demand, the number of targets
// EN: is limited only by memory; cur_target is -1 while only global options are being parsed.
// RU: Хранилище целей и текущий блок --target: targets растёт по необходимости, число целей
// RU: ограничено только памятью; cur_target равен -1, пока разбираются только глобальные параметры.
Target *targets;
int n_targets;
int n_targets_cap;
int targets_declared; // EN: at least one --target was given | RU: был задан хотя бы один --target
int cur_target = -1;  // EN: target block that receives target options, -1 = globals
                      // RU: блок цели, принимающий параметры цели, -1 = глобальные

static Target *startup_targets_buf;
static int startup_targets_cap;
static TargetSnapshot *g_active_snap;

StrList g_prefix, g_suffix, g_exclude;

void strlist_add(StrList *l, const char *s, size_t len) {
    if ((size_t)l->n == (size_t)l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        char **v = realloc(l->v, (size_t)cap * sizeof *v);
        if (!v) die(tr("out of memory", "не хватает памяти"));
        l->v = v;
        l->cap = cap;
    }
    char *copy = malloc(len + 1);
    if (!copy) die(tr("out of memory", "не хватает памяти"));
    memcpy(copy, s, len);
    copy[len] = 0;
    l->v[l->n++] = copy;
}

void strlist_add_csv(StrList *l, const char *s) {
    const char *p = s;
    int added = 0;
    for (;;) {
        const char *comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        if (len) {
            strlist_add(l, p, len);
            added++;
        }
        if (!comma) break;
        p = comma + 1;
    }
    if (!added) die(tr("empty pattern list", "пустой список шаблонов"));
}

void target_add_patterns(Target *t, int prefix, const char *value) {
    if (prefix) {
        strlist_add_csv(&t->prefix, value);
        t->has_prefix = 1;
    } else {
        strlist_add_csv(&t->suffix, value);
        t->has_suffix = 1;
    }
}

void target_add_excludes(Target *t, const char *value) {
    strlist_add_csv(&t->exclude, value);
    t->has_exclude = 1;
}

Target *new_target(void) {
    // EN: Detach any published snapshot whenever a fresh target list starts (n_targets == 0)
    // EN: or targets currently aliases snapshot-owned memory (e.g. after hot-reload in selftest).
    // RU: Отцепляем опубликованный снимок при начале нового списка целей (n_targets == 0)
    // RU: или если targets указывает на память снимка (например, после hot-reload в selftest).
    if ((n_targets == 0 && g_active_snap) || targets != startup_targets_buf) {
        if (g_active_snap) {
            TargetSnapshot *old = g_active_snap;
            g_active_snap = NULL;
            target_snap_release(old);
        }
        targets = startup_targets_buf;
        n_targets_cap = startup_targets_cap;
    }
    if (n_targets == startup_targets_cap) {
        int cap = startup_targets_cap ? startup_targets_cap * 2 : 16;
        Target *p = realloc(startup_targets_buf, (size_t)cap * sizeof *p);
        if (!p) die(tr("out of memory", "не хватает памяти"));
        startup_targets_buf = p;
        startup_targets_cap = cap;
        targets = startup_targets_buf;
        n_targets_cap = startup_targets_cap;
    }
    Target *t = &startup_targets_buf[n_targets++];
    memset(t, 0, sizeof *t);
    return t;
}

static int is_b64(int c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

// ---------------------------------------------------------------- target names and labels

// EN: Decodes one strict UTF-8 sequence. Returns 0 for invalid, overlong or surrogate input.
// RU: Декодирует одну строгую последовательность UTF-8. Возвращает 0 для недопустимого,
// RU: избыточно длинного или суррогатного ввода.
static int utf8_decode(const unsigned char *s, size_t n, size_t *used, uint32_t *cp) {
    if (!n) return 0;
    unsigned char c = s[0];
    if (c < 0x80) { *cp = c; *used = 1; return 1; }
    int len;
    uint32_t v;
    if ((c & 0xE0) == 0xC0) { len = 2; v = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { len = 3; v = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { len = 4; v = c & 0x07; }
    else return 0;
    if ((size_t)len > n) return 0;
    for (int k = 1; k < len; k++) {
        if ((s[k] & 0xC0) != 0x80) return 0;
        v = (v << 6) | (s[k] & 0x3F);
    }
    if ((len == 2 && v < 0x80) || (len == 3 && v < 0x800) || (len == 4 && v < 0x10000) ||
        v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF))
        return 0;
    *cp = v;
    *used = (size_t)len;
    return 1;
}

static int utf8_valid(const char *s) {
    size_t n = strlen(s), o = 0;
    while (o < n) {
        size_t used;
        uint32_t cp;
        if (!utf8_decode((const unsigned char *)s + o, n - o, &used, &cp)) return 0;
        o += used;
    }
    return 1;
}

static size_t utf8_encode(uint32_t cp, char out[4]) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

// EN: Windows hands Cyrillic command-line arguments to a plain main() in the active ANSI code page,
// EN: which is usually Windows-1251. A name that is not valid UTF-8 is therefore read as CP1251.
// RU: Windows передаёт кириллические аргументы командной строки в обычный main() в активной
// RU: ANSI-кодовой странице, обычно Windows-1251. Поэтому имя, не являющееся корректным UTF-8,
// RU: читается как CP1251.
static uint32_t cp1251_to_unicode(unsigned char c) {
    if (c < 0x80) return c;
    switch (c) {
        case 0xA5: return 0x0490; // Ґ
        case 0xA6: return 0x0406; // І
        case 0xA7: return 0x0407; // Ї
        case 0xA8: return 0x0401; // Ё
        case 0xAA: return 0x0404; // Є
        case 0xAF: return 0x040E; // Ў
        case 0xB4: return 0x0491; // ґ
        case 0xB6: return 0x0456; // і
        case 0xB7: return 0x0457; // ї
        case 0xB8: return 0x0451; // ё
        case 0xBA: return 0x0454; // є
        case 0xBF: return 0x045E; // ў
        default:
            if (c >= 0xC0) return 0x0410 + (c - 0xC0); // А..я
            return '_';                                // EN: punctuation outside the common range
                                                       // RU: пунктуация вне общего диапазона
    }
}

static int target_label_normalize_checked(const char *in, char *out, size_t cap) {
    if (!in || !out || cap == 0) return -1;
    size_t n = strlen(in);
    if (utf8_valid(in)) {
        if (n >= cap) return -1;
        memcpy(out, in, n + 1);
        return 0;
    }
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        char enc[4];
        size_t l = utf8_encode(cp1251_to_unicode((unsigned char)in[i]), enc);
        if (o + l >= cap) return -1;
        memcpy(out + o, enc, l);
        o += l;
    }
    out[o] = 0;
    return 0;
}

void target_label_normalize(const char *in, char *out, size_t cap) {
    if (target_label_normalize_checked(in, out, cap) != 0)
        die(tr("--target: name too long (max %d bytes in UTF-8)",
               "--target: слишком длинное имя (максимум %d байт в UTF-8)"), (int)cap - 1);
}

static const char *const translit_upper[32] = {
    "A", "B", "V", "G", "D", "E", "Zh", "Z", "I", "Y", "K", "L", "M", "N", "O", "P",
    "R", "S", "T", "U", "F", "Kh", "Ts", "Ch", "Sh", "Shch", "", "Y", "", "E", "Yu", "Ya",
};
static const char *const translit_lower[32] = {
    "a", "b", "v", "g", "d", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o", "p",
    "r", "s", "t", "u", "f", "kh", "ts", "ch", "sh", "shch", "", "y", "", "e", "yu", "ya",
};

static const char *translit_cp(uint32_t cp) {
    if (cp >= 0x0410 && cp <= 0x042F) return translit_upper[cp - 0x0410];
    if (cp >= 0x0430 && cp <= 0x044F) return translit_lower[cp - 0x0430];
    switch (cp) {
        case 0x0401: return "Yo"; // Ё
        case 0x0451: return "yo"; // ё
        case 0x0404: return "Ye"; // Є
        case 0x0454: return "ye"; // є
        case 0x0406: return "I";  // І
        case 0x0456: return "i";  // і
        case 0x0407: return "Yi"; // Ї
        case 0x0457: return "yi"; // ї
        case 0x0490: return "G";  // Ґ
        case 0x0491: return "g";  // ґ
        case 0x040E: return "U";  // Ў
        case 0x045E: return "u";  // ў
        default: return NULL;
    }
}

void target_slug(const char *label, char *out, size_t cap) {
    const unsigned char *s = (const unsigned char *)label;
    size_t n = strlen(label), i = 0, o = 0;
    int sep = 0;
    while (i < n) {
        size_t used = 1;
        uint32_t cp = 0xFFFD;
        if (!utf8_decode(s + i, n - i, &used, &cp)) used = 1;
        i += used;
        const char *lat = translit_cp(cp);
        if (lat) {
            for (const char *p = lat; *p && o + 1 < cap; p++) { out[o++] = *p; sep = 0; }
        } else if (cp < 0x80 && is_b64((int)cp)) {
            if (o + 1 < cap) { out[o++] = (char)cp; sep = 0; }
        } else if (o > 0 && !sep && o + 1 < cap) {
            out[o++] = '_';
            sep = 1;
        }
    }
    while (o > 0 && out[o - 1] == '_') o--;
    out[o] = 0;
    if (!o) die(tr("--target: name \"%s\" has no letters or digits usable in a file name",
                   "--target: в имени \"%s\" нет букв или цифр, пригодных для имени файла"), label);
}

static const char *display_name(const char *name, const char *label, char *buf, size_t cap) {
    if (label && label[0] && strcmp(label, name)) snprintf(buf, cap, "%s (%s)", name, label);
    else snprintf(buf, cap, "%s", name);
    return buf;
}

const char *target_display(const Target *t, char *buf, size_t cap) {
    return display_name(t->name, t->label, buf, cap);
}

static void allow(uint8_t *set, int c, int ignore_case) {
    if (!is_b64(c)) die(tr("pattern may contain only A-Z a-z 0-9 - _ and [...] classes",
                           "шаблон может содержать только A-Z a-z 0-9 - _ и классы [...]"));
    set[c] = 1;
    if (ignore_case && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) set[c ^ 0x20] = 1;
}

// EN: Parses one pattern into an array. prefix != 0 matches right after the two-character form tag
// EN: (UQ/EQ/0Q/kQ), otherwise at the end of the address.
// RU: Разбирает один шаблон в массив. prefix != 0 — совпадение сразу после двухсимвольного тега
// RU: формы (UQ/EQ/0Q/kQ), иначе — в конце адреса.
static void pattern_add(Pattern **arr, int *count, int *cap, const char *s, int prefix, int ignore_case) {
    if (*count == *cap) {
        int ncap = *cap ? *cap * 2 : 8;
        Pattern *p = realloc(*arr, (size_t)ncap * sizeof *p);
        if (!p) die(tr("out of memory", "не хватает памяти"));
        *arr = p;
        *cap = ncap;
    }
    Pattern *p = &(*arr)[(*count)++];
    memset(p, 0, sizeof *p);
    size_t i = 0, n = strlen(s);
    int len = 0;
    while (i < n) {
        if (len >= MAXPLEN)
            die(tr("pattern longer than %d characters is hopeless",
                   "шаблон длиннее %d символов безнадёжен"), MAXPLEN);
        uint8_t *set = p->set[len];
        if (s[i] == '[') {
            const char *close = strchr(s + i, ']');
            if (!close || close == s + i + 1) die(tr("unclosed [ in pattern", "незакрытая [ в шаблоне"));
            size_t j = i + 1, end = (size_t)(close - s);
            int added = 0;
            while (j < end) {
                if (j + 2 < end && s[j + 1] == '-') {
                    if ((unsigned char)s[j] > (unsigned char)s[j + 2]) die(tr("bad range in pattern", "неверный диапазон в шаблоне"));
                    for (int c = (unsigned char)s[j]; c <= (unsigned char)s[j + 2]; c++)
                        if (is_b64(c)) {
                            allow(set, c, ignore_case);
                            added = 1;
                        }
                    j += 3;
                } else {
                    allow(set, (unsigned char)s[j], ignore_case);
                    added = 1;
                    j++;
                }
            }
            if (!added)
                die(tr("character class in pattern matches no valid address characters",
                       "символьный класс в шаблоне не содержит допустимых символов адреса"));
            i = end + 1;
        } else {
            allow(set, (unsigned char)s[i], ignore_case);
            i++;
        }
        len++;
    }
    if (!len) die(tr("empty pattern", "пустой шаблон"));
    p->len = len;
    p->prefix = prefix != 0;
    snprintf(p->str, sizeof p->str, "%s", s);
}

// EN: Per-pattern saved-hit counters, one per compiled pattern. They are always maintained (also
// EN: without --all-patterns) and stored in the checkpoint, so a job can add --all-patterns on a later
// EN: --resume without losing the progress already made.
// RU: Счётчики сохранённых хитов по шаблонам, по одному на скомпилированный шаблон. Они ведутся
// RU: всегда (и без --all-patterns) и хранятся в checkpoint, поэтому задание может добавить
// RU: --all-patterns при более позднем --resume, не теряя уже сделанного прогресса.
static void pattern_hits_reset(uint64_t **arr, int *cap, int n) {
    if (n > *cap) {
        uint64_t *p = realloc(*arr, (size_t)n * sizeof *p);
        if (!p) die(tr("out of memory", "не хватает памяти"));
        *arr = p;
        *cap = n;
    }
    memset(*arr, 0, (size_t)n * sizeof **arr);
}

static int split_exclude_pair(const char *s, char *pre, size_t pre_cap, char *suf, size_t suf_cap) {
    if (!s || !s[0]) return -1;
    const char *colon = strchr(s, ':');
    if (!colon || colon == s || !colon[1] || strchr(colon + 1, ':') != NULL) return -1;
    size_t plen = (size_t)(colon - s);
    size_t slen = strlen(colon + 1);
    if (plen >= pre_cap || slen >= suf_cap) return -1;
    memcpy(pre, s, plen);
    pre[plen] = 0;
    memcpy(suf, colon + 1, slen + 1);
    return 0;
}

static int pattern_parse_one_checked(Pattern *p, const char *s, int prefix, int ignore_case,
                                     char *err, size_t err_cap);

static void exclude_add(ExcludePair **arr, int *count, int *cap, const char *pair, int ignore_case) {
    char ps[128], ss[128];
    if (split_exclude_pair(pair, ps, sizeof ps, ss, sizeof ss) != 0)
        die(tr("--exclude \"%s\": expected PREFIX:SUFFIX with non-empty patterns",
               "--exclude \"%s\": ожидается формат ПРЕФИКС:СУФФИКС с непустыми шаблонами"), pair);
    ExcludePair tmp;
    memset(&tmp, 0, sizeof tmp);
    char err[256] = "";
    if (pattern_parse_one_checked(&tmp.pre, ps, 1, ignore_case, err, sizeof err) != 0 ||
        pattern_parse_one_checked(&tmp.suf, ss, 0, ignore_case, err, sizeof err) != 0)
        die(tr("--exclude \"%s\": %s", "--exclude \"%s\": %s"), pair, err[0] ? err : "invalid pattern");
    snprintf(tmp.str, sizeof tmp.str, "%s:%s", ps, ss);
    for (int k = 0; k < *count; k++) {
        if ((*arr)[k].pre.len == tmp.pre.len && (*arr)[k].suf.len == tmp.suf.len &&
            memcmp((*arr)[k].pre.set, tmp.pre.set, (size_t)tmp.pre.len * 256) == 0 &&
            memcmp((*arr)[k].suf.set, tmp.suf.set, (size_t)tmp.suf.len * 256) == 0)
            return;
    }
    if (*count == *cap) {
        int ncap = *cap ? *cap * 2 : 8;
        ExcludePair *np = realloc(*arr, (size_t)ncap * sizeof *np);
        if (!np) die(tr("out of memory", "не хватает памяти"));
        *arr = np;
        *cap = ncap;
    }
    (*arr)[(*count)++] = tmp;
}

static int exclude_add_checked(ExcludePair **arr, int *count, int *cap, const char *pair,
                               int ignore_case, char *err, size_t err_cap) {
    char ps[128], ss[128];
    if (split_exclude_pair(pair, ps, sizeof ps, ss, sizeof ss) != 0) {
        if (err && err_cap) snprintf(err, err_cap, "invalid exclude pair (expected PREFIX:SUFFIX)");
        return -1;
    }
    ExcludePair tmp;
    memset(&tmp, 0, sizeof tmp);
    if (pattern_parse_one_checked(&tmp.pre, ps, 1, ignore_case, err, err_cap) != 0 ||
        pattern_parse_one_checked(&tmp.suf, ss, 0, ignore_case, err, err_cap) != 0)
        return -1;
    snprintf(tmp.str, sizeof tmp.str, "%s:%s", ps, ss);
    for (int k = 0; k < *count; k++) {
        if ((*arr)[k].pre.len == tmp.pre.len && (*arr)[k].suf.len == tmp.suf.len &&
            memcmp((*arr)[k].pre.set, tmp.pre.set, (size_t)tmp.pre.len * 256) == 0 &&
            memcmp((*arr)[k].suf.set, tmp.suf.set, (size_t)tmp.suf.len * 256) == 0)
            return 0;
    }
    if (*count == *cap) {
        int ncap = *cap ? *cap * 2 : 8;
        ExcludePair *np = realloc(*arr, (size_t)ncap * sizeof *np);
        if (!np) {
            if (err && err_cap) snprintf(err, err_cap, "out of memory");
            return -1;
        }
        *arr = np;
        *cap = ncap;
    }
    (*arr)[(*count)++] = tmp;
    return 0;
}

void target_compile(Target *t) {
    const StrList *pre = t->has_prefix ? &t->prefix : &g_prefix;
    const StrList *suf = t->has_suffix ? &t->suffix : &g_suffix;
    const StrList *ex  = t->has_exclude ? &t->exclude : &g_exclude;
    int cap_pre = 0, cap_suf = 0, cap_ex = 0;
    for (int k = 0; k < pre->n; k++)
        pattern_add(&t->pre, &t->n_pre, &cap_pre, pre->v[k], 1, t->ignore_case);
    for (int k = 0; k < suf->n; k++)
        pattern_add(&t->suf, &t->n_suf, &cap_suf, suf->v[k], 0, t->ignore_case);
    for (int k = 0; k < ex->n; k++)
        exclude_add(&t->excl, &t->n_excl, &cap_ex, ex->v[k], t->ignore_case);
    if (!t->n_pre && !t->n_suf)
        die(tr("target \"%s\": no --prefix or --suffix",
               "цель \"%s\": нет --prefix или --suffix"), t->name);
    pattern_hits_reset(&t->pre_hits, &t->pre_hits_cap, t->n_pre);
    pattern_hits_reset(&t->suf_hits, &t->suf_hits_cap, t->n_suf);
}

// EN: Target names end up in hit file names, so only file-name-safe characters are allowed. The name
// EN: must also not contain '+' (the separator between targets in a multi-target hit file).
// RU: Имена целей попадают в имена hit-файлов, поэтому разрешены только безопасные для имени файла
// RU: символы. Имя также не должно содержать '+' (разделитель целей в мультицелевом hit-файле).
int target_name_ok(const char *name) {
    if (!name) return 0;
    size_t n = strlen(name);
    if (n == 0 || n >= MAX_TARGET_NAME) return 0;
    for (size_t i = 0; i < n; i++)
        if (!is_b64((unsigned char)name[i])) return 0;
    return 1;
}

void target_names_resolve(void) {
    int unnamed = 0;
    for (int i = 0; i < n_targets; i++) {
        Target *t = &targets[i];
        char base[MAX_TARGET_NAME];
        if (t->name_given && t->given_name[0]) {
            if (!target_name_ok(t->given_name))
                die(tr("--target: name \"%s\" transliterates to \"%s\", which is not a safe file name",
                       "--target: имя \"%s\" транслитерируется в \"%s\", что небезопасно для имени файла"),
                    t->label, t->given_name);
            snprintf(base, sizeof base, "%s", t->given_name);
        } else {
            snprintf(base, sizeof base, "t%d", ++unnamed);
        }
        snprintf(t->name, sizeof t->name, "%s", base);
        for (int suffix = 2;; suffix++) {
            int clash = 0;
            for (int k = 0; k < i; k++)
                if (!strcmp(targets[k].name, t->name)) { clash = 1; break; }
            if (!clash) break;
            snprintf(t->name, sizeof t->name, "%.40s%d", base, suffix);
        }
        if (!t->label[0]) snprintf(t->label, sizeof t->label, "%s", t->name);
    }
}

void targets_prepare(void) {
    target_names_resolve();
    for (int i = 0; i < n_targets; i++) {
        Target *t = &targets[i];
        if (!t->count_given) { // EN: every target stops after its first hit unless --count says otherwise
                               // RU: каждая цель останавливается после первого хита, если --count не задаёт иное
            t->count_given = 1;
            t->count = opt.count;
        }
        if (!t->ignore_case_given) t->ignore_case = opt.ignore_case;
        if (!t->match_given) t->match_or = opt.match_or;
        if (!t->all_patterns_given) t->all_patterns = opt.all_patterns;
        target_compile(t);
    }
}

void targets_bind_out_dirs(void) {
    for (int i = 0; i < n_targets; i++)
        if (!targets[i].out_given) snprintf(targets[i].out_dir, sizeof targets[i].out_dir, "%s", job_dir);
}

// EN: the first character after the form tag is the top two bits of the account id;
// EN: also reject any compiled pattern containing a slot with zero allowed bytes.
// RU: первый символ после тега формы — старшие два бита id аккаунта;
// RU: также отклоняем любой скомпилированный шаблон с пустой маской в любой позиции.
int pattern_possible(const Pattern *p) {
    if (!p || p->len <= 0) return 0;
    for (int pos = 0; pos < p->len; pos++) {
        int any = 0;
        for (int c = 0; c < 256; c++)
            if (p->set[pos][c]) { any = 1; break; }
        if (!any) return 0;
    }
    if (!p->prefix) return 1;
    static const char first[] = "ABCD";
    for (int k = 0; k < 4; k++)
        if (p->set[0][(unsigned char)first[k]]) return 1;
    return 0;
}

static int target_has_unexcluded_match(const Target *t);

void targets_validate(void) {
    for (int i = 0; i < n_targets; i++) {
        const Target *t = &targets[i];
        if (!target_name_ok(t->name))
            die(tr("target \"%s\": unsafe target name (only A-Z a-z 0-9 - _ allowed)",
                   "цель \"%s\": небезопасное имя цели (разрешены только A-Z a-z 0-9 - _)"),
                t->name);
        for (int k = 0; k < i; k++)
            if (!strcmp(targets[k].name, t->name))
                die(tr("duplicate target name \"%s\"", "дублирующееся имя цели \"%s\""), t->name);
        for (int k = 0; k < t->n_pre; k++)
            if (!pattern_possible(&t->pre[k]))
                die(tr("target \"%s\": prefix \"%s\" can never match: the first character after the form tag is always A, B, C or D (the top two bits of the account id); use \"[A-D]%s\" instead or remove the prefix",
                       "цель \"%s\": префикс \"%s\" не может совпасть: первый символ после тега формы — всегда A, B, C или D (старшие два бита id аккаунта); используйте \"[A-D]%s\" или уберите префикс"),
                    t->name, t->pre[k].str, t->pre[k].str);
        if (t->n_excl > 0 && (t->match_or || t->all_patterns || !t->n_pre || !t->n_suf))
            die(tr("target \"%s\": --exclude requires both --prefix and --suffix with --match and (without --all-patterns)",
                   "цель \"%s\": --exclude требует одновременно --prefix и --suffix в режиме --match and (без --all-patterns)"),
                t->name);
        if (t->n_excl > 0 && !target_has_unexcluded_match(t))
            die(tr("target \"%s\": exclusions leave no matching addresses",
                   "цель \"%s\": исключения не оставляют ни одного подходящего адреса"),
                t->name);
    }
}

int pattern_matches(const Pattern *p, const char addr[49]) {
    int off = p->prefix ? 2 : 48 - p->len; // EN: skip the UQ/EQ/0Q/kQ form tag for prefixes
                                           // RU: для префиксов пропускаем тег формы UQ/EQ/0Q/kQ
    for (int k = 0; k < p->len; k++)
        if (!p->set[k][(unsigned char)addr[off + k]]) return 0;
    return 1;
}

static int group_matches(const Pattern *p, int n, const char addr[49]) {
    for (int k = 0; k < n; k++)
        if (pattern_matches(&p[k], addr)) return 1;
    return 0;
}

static int target_excluded(const Target *t, const char addr[49]) {
    for (int k = 0; k < t->n_excl; k++)
        if (pattern_matches(&t->excl[k].pre, addr) && pattern_matches(&t->excl[k].suf, addr))
            return 1;
    return 0;
}

int target_matches(const Target *t, const char addr[49]) {
    if (t->match_or) {
        int any_pre = t->n_pre != 0 && group_matches(t->pre, t->n_pre, addr);
        int any_suf = t->n_suf != 0 && group_matches(t->suf, t->n_suf, addr);
        return any_pre || any_suf;
    }
    int pre = t->n_pre == 0 || group_matches(t->pre, t->n_pre, addr);
    int suf = t->n_suf == 0 || group_matches(t->suf, t->n_suf, addr);
    if (!(pre && suf)) return 0;
    if (t->n_excl && target_excluded(t, addr)) return 0;
    return 1;
}

// ---------------------------------------------------------------- all-targets matcher

// EN: finish() checks every candidate against every target. With hundreds of targets the per-target
// EN: scan dominates the CPU post-phase (one target test costs a few first-character lookups and the
// EN: target loop itself), so all patterns are folded into two exact bitset NFAs. All suffix patterns
// EN: are anchored to the last address character (depth d counts from the end), all prefix patterns
// EN: to the character right after the form tag (depth d counts forward). At depth d one AND with the
// EN: table row for the actual character advances every pattern at once; a pattern of length d+1 that
// EN: is still alive has matched completely. The result is identical to scanning every pattern,
// EN: because every AND applies the very set[k][c] byte the per-pattern scan would read.
// RU: finish() проверяет каждого кандидата по всем целям. При сотнях целей перебор целей доминирует
// RU: в CPU-пост-фазе (проверка одной цели — несколько чтений первых символов и сам цикл по целям),
// RU: поэтому все шаблоны свёрнуты в два точных битсет-NFA. Все шаблоны окончаний заякорены к
// RU: последнему символу адреса (глубина d считается от конца), все шаблоны префиксов — к символу
// RU: сразу после тега формы (глубина d считается вперёд). На глубине d один AND со строкой таблицы
// RU: для фактического символа продвигает все шаблоны сразу; шаблон длины d+1, оставшийся живым,
// RU: совпал полностью. Результат идентичен перебору каждого шаблона, потому что каждый AND применяет
// RU: тот самый байт set[k][c], который прочитал бы перебор по шаблонам.

#define MATCH_CHARS 65 // EN: 64 address-alphabet chars, index 64 = everything else | RU: 64 символа алфавита адреса, индекс 64 — всё прочее
#define MATCH_IDS 96   // EN: per-address match list cap before the fallback scan | RU: предел списка совпадений до отката к перебору

// EN: Address characters are base64url; every other byte can never occur in an address but maps to
// EN: the catch-all index so the tables stay exact for any input byte.
// RU: Символы адреса — base64url; любой другой байт в адресе не встречается, но отображается в
// RU: общий индекс, чтобы таблицы оставались точными для любого входного байта.
static uint8_t m_char_idx[256];
static int m_check;                     // EN: GRAMVANITY_MATCHER_CHECK=1: cross-check every result | RU: сверять каждый результат

static void match_char_idx_init(void) {
    static int idx_done;
    if (idx_done) return;
    memset(m_char_idx, 64, sizeof m_char_idx);
    int n = 0;
    for (int c = 'A'; c <= 'Z'; c++) m_char_idx[c] = (uint8_t)n++;
    for (int c = 'a'; c <= 'z'; c++) m_char_idx[c] = (uint8_t)n++;
    for (int c = '0'; c <= '9'; c++) m_char_idx[c] = (uint8_t)n++;
    m_char_idx['-'] = (uint8_t)n++;
    m_char_idx['_'] = (uint8_t)n++;
    m_check = getenv("GRAMVANITY_MATCHER_CHECK") != NULL;
    idx_done = 1;
}

static void strlist_free(StrList *l) {
    if (!l) return;
    for (int i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}

static void target_free_contents(Target *t) {
    if (!t) return;
    strlist_free(&t->prefix);
    strlist_free(&t->suffix);
    strlist_free(&t->exclude);
    free(t->pre);
    free(t->suf);
    free(t->excl);
    free(t->pre_hits);
    free(t->suf_hits);
    t->pre = t->suf = NULL;
    t->excl = NULL;
    t->pre_hits = t->suf_hits = NULL;
    t->n_pre = t->n_suf = t->n_excl = t->pre_hits_cap = t->suf_hits_cap = 0;
}

static void target_snap_free(TargetSnapshot *snap) {
    if (!snap) return;
    if (snap->targets) {
        for (int i = 0; i < snap->n_targets; i++)
            target_free_contents(&snap->targets[i]);
        free(snap->targets);
    }
    free(snap->m_suf_tab);
    free(snap->m_pre_tab);
    free(snap->m_suf_len);
    free(snap->m_pre_len);
    free(snap->m_suf_all);
    free(snap->m_pre_all);
    free(snap->m_pat_target);
    free(snap->m_pat_suf);
    free(snap->cached_prob);
    free(snap->cached_exp);
    free(snap);
}

TargetSnapshot *target_snap_acquire_locked(void) {
    if (!g_active_snap) return NULL;
    __atomic_add_fetch(&g_active_snap->refcount, 1u, __ATOMIC_RELAXED);
    return g_active_snap;
}

TargetSnapshot *target_snap_peek_locked(void) {
    return g_active_snap;
}

void target_snap_release(TargetSnapshot *snap) {
    if (!snap) return;
    if (__atomic_sub_fetch(&snap->refcount, 1u, __ATOMIC_ACQ_REL) == 0u)
        target_snap_free(snap);
}

static int target_snap_build_tables(TargetSnapshot *snap, char *err, size_t err_cap) {
    match_char_idx_init();
    uint32_t n_pre = 0, n_suf = 0;
    snap->m_pre_maxlen = 0;
    snap->m_suf_maxlen = 0;
    for (int i = 0; i < snap->n_targets; i++) {
        const Target *t = &snap->targets[i];
        for (int k = 0; k < t->n_pre; k++) {
            n_pre++;
            if ((uint32_t)t->pre[k].len > snap->m_pre_maxlen)
                snap->m_pre_maxlen = (uint32_t)t->pre[k].len;
        }
        for (int k = 0; k < t->n_suf; k++) {
            n_suf++;
            if ((uint32_t)t->suf[k].len > snap->m_suf_maxlen)
                snap->m_suf_maxlen = (uint32_t)t->suf[k].len;
        }
    }
    if (snap->n_targets > 0) {
        snap->cached_prob = calloc((size_t)snap->n_targets, sizeof *snap->cached_prob);
        snap->cached_exp  = calloc((size_t)snap->n_targets, sizeof *snap->cached_exp);
        if (!snap->cached_prob || !snap->cached_exp) {
            if (err && err_cap) snprintf(err, err_cap, "out of memory");
            return -1;
        }
        for (int i = 0; i < snap->n_targets; i++) {
            snap->cached_prob[i] = target_probability(&snap->targets[i]);
            snap->cached_exp[i]  = target_expected(&snap->targets[i]);
        }
    }
    snap->m_npat = n_pre + n_suf;
    if (!snap->m_npat) {
        snap->m_words = 0;
        return 0;
    }
    snap->m_words = (snap->m_npat + 63u) / 64u;
    snap->m_pat_target = malloc((size_t)snap->m_npat * sizeof *snap->m_pat_target);
    snap->m_pat_suf    = malloc((size_t)snap->m_npat);
    snap->m_suf_len    = calloc((size_t)(MAXPLEN + 1) * snap->m_words, 8);
    snap->m_pre_len    = calloc((size_t)(MAXPLEN + 1) * snap->m_words, 8);
    snap->m_suf_all    = calloc((size_t)snap->m_words, 8);
    snap->m_pre_all    = calloc((size_t)snap->m_words, 8);
    snap->m_suf_tab    = calloc((size_t)(snap->m_suf_maxlen ? snap->m_suf_maxlen : 1u) * MATCH_CHARS * snap->m_words, 8);
    snap->m_pre_tab    = calloc((size_t)(snap->m_pre_maxlen ? snap->m_pre_maxlen : 1u) * MATCH_CHARS * snap->m_words, 8);
    if (!snap->m_pat_target || !snap->m_pat_suf || !snap->m_suf_len || !snap->m_pre_len ||
        !snap->m_suf_all || !snap->m_pre_all || !snap->m_suf_tab || !snap->m_pre_tab) {
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return -1;
    }
    for (uint32_t g = 0; g < n_pre; g++) snap->m_pre_all[g >> 6] |= 1ull << (g & 63);
    for (uint32_t g = n_pre; g < snap->m_npat; g++) snap->m_suf_all[g >> 6] |= 1ull << (g & 63);
    uint32_t g = 0;
    for (int pass = 0; pass < 2; pass++) {
        int is_suf = pass;
        for (int i = 0; i < snap->n_targets; i++) {
            const Target *t = &snap->targets[i];
            int n = is_suf ? t->n_suf : t->n_pre;
            const Pattern *pats = is_suf ? t->suf : t->pre;
            for (int k = 0; k < n; k++, g++) {
                const Pattern *p = &pats[k];
                snap->m_pat_target[g] = (uint32_t)i;
                snap->m_pat_suf[g] = (uint8_t)is_suf;
                uint64_t *lenm = is_suf ? snap->m_suf_len : snap->m_pre_len;
                lenm[(size_t)p->len * snap->m_words + (g >> 6)] |= 1ull << (g & 63);
                for (int j = 0; j < p->len; j++) {
                    int si = is_suf ? p->len - 1 - j : j;
                    uint64_t *tab = is_suf ? snap->m_suf_tab : snap->m_pre_tab;
                    uint64_t *base = tab + (size_t)j * MATCH_CHARS * snap->m_words;
                    for (int c = 0; c < 256; c++) {
                        if (!p->set[si][c]) continue;
                        uint64_t *cell = base + (size_t)m_char_idx[c] * snap->m_words + (g >> 6);
                        *cell |= 1ull << (g & 63);
                    }
                }
            }
        }
    }
    return 0;
}

static int target_clone_into(Target *dst, const Target *src) {
    *dst = *src;
    memset(&dst->prefix, 0, sizeof dst->prefix);
    memset(&dst->suffix, 0, sizeof dst->suffix);
    memset(&dst->exclude, 0, sizeof dst->exclude);
    dst->pre = dst->suf = NULL;
    dst->excl = NULL;
    dst->pre_hits = dst->suf_hits = NULL;
    dst->pre_hits_cap = dst->suf_hits_cap = 0;
    if (src->n_pre > 0) {
        dst->pre = malloc((size_t)src->n_pre * sizeof *dst->pre);
        dst->pre_hits = calloc((size_t)src->n_pre, sizeof *dst->pre_hits);
        if (!dst->pre || !dst->pre_hits) return -1;
        memcpy(dst->pre, src->pre, (size_t)src->n_pre * sizeof *dst->pre);
        if (src->pre_hits)
            memcpy(dst->pre_hits, src->pre_hits, (size_t)src->n_pre * sizeof *dst->pre_hits);
        dst->pre_hits_cap = src->n_pre;
    }
    if (src->n_suf > 0) {
        dst->suf = malloc((size_t)src->n_suf * sizeof *dst->suf);
        dst->suf_hits = calloc((size_t)src->n_suf, sizeof *dst->suf_hits);
        if (!dst->suf || !dst->suf_hits) return -1;
        memcpy(dst->suf, src->suf, (size_t)src->n_suf * sizeof *dst->suf);
        if (src->suf_hits)
            memcpy(dst->suf_hits, src->suf_hits, (size_t)src->n_suf * sizeof *dst->suf_hits);
        dst->suf_hits_cap = src->n_suf;
    }
    if (src->n_excl > 0) {
        dst->excl = malloc((size_t)src->n_excl * sizeof *dst->excl);
        if (!dst->excl) return -1;
        memcpy(dst->excl, src->excl, (size_t)src->n_excl * sizeof *dst->excl);
    }
    return 0;
}

// EN: Advances all patterns of one group through the address and collects fully matched pattern ids.
// EN: from_end: depth d reads addr[47-d] (suffix group), otherwise addr[2+d] (prefix group).
// RU: Продвигает все шаблоны одной группы по адресу и собирает id полностью совпавших шаблонов.
// RU: from_end: глубина d читает addr[47-d] (группа окончаний), иначе addr[2+d] (группа префиксов).
static int match_side(const uint64_t *tab, const uint64_t *lenm, const uint64_t *allm,
                      uint32_t m_words, uint32_t maxlen, const char *addr, int from_end,
                      uint32_t *ids, int cap, int *n_ids, int *overflow) {
    if (!maxlen || !m_words) return 0;
    uint64_t stack_alive[256];
    uint64_t *alive = m_words <= 256 ? stack_alive : malloc((size_t)m_words * 8);
    if (!alive) die(tr("out of memory", "не хватает памяти"));
    memcpy(alive, allm, (size_t)m_words * 8);
    int any = 0;
    for (uint32_t d = 0; d < maxlen; d++) {
        uint8_t ci = m_char_idx[(unsigned char)addr[from_end ? 47 - d : 2 + d]];
        const uint64_t *row = tab + ((size_t)d * MATCH_CHARS + ci) * m_words;
        int nz = 0;
        for (uint32_t w = 0; w < m_words; w++) {
            alive[w] &= row[w];
            nz |= alive[w] != 0;
        }
        if (!nz) break;
        const uint64_t *lm = lenm + (size_t)(d + 1) * m_words;
        for (uint32_t w = 0; w < m_words; w++) {
            uint64_t f = alive[w] & lm[w];
            while (f) {
                int b = __builtin_ctzll(f);
                f &= f - 1;
                any = 1;
                if (*n_ids < cap) ids[(*n_ids)++] = (uint32_t)(w * 64 + b);
                else *overflow = 1;
            }
        }
    }
    if (alive != stack_alive) free(alive);
    return any;
}

void targets_match_build(void) {
    TargetSnapshot *snap = calloc(1, sizeof *snap);
    if (!snap) die(tr("out of memory", "не хватает памяти"));
    snap->refcount = 1;
    snap->gen = g_active_snap ? g_active_snap->gen : 0;
    snap->n_targets = n_targets;
    if (n_targets > 0) {
        snap->targets = calloc((size_t)n_targets, sizeof *snap->targets);
        if (!snap->targets) die(tr("out of memory", "не хватает памяти"));
        for (int i = 0; i < n_targets; i++) {
            if (target_clone_into(&snap->targets[i], &targets[i]) != 0)
                die(tr("out of memory", "не хватает памяти"));
        }
    }
    char err[128] = "";
    if (target_snap_build_tables(snap, err, sizeof err) != 0) {
        target_snap_free(snap);
        die(tr("out of memory", "не хватает памяти"));
    }
    TargetSnapshot *old = g_active_snap;
    g_active_snap = snap;
    target_snap_release(old);
}

int targets_snap_have_suffix(const TargetSnapshot *snap) {
    if (!snap) return 1;
    return snap->m_npat ? (snap->m_suf_maxlen > 0) : 1;
}

int targets_have_suffix(void) {
    return targets_snap_have_suffix(g_active_snap);
}

int targets_snap_match_all(const TargetSnapshot *snap, const char addr[49], uint8_t *matched) {
    if (!snap) {
        int any = 0;
        for (int i = 0; i < n_targets; i++)
            if (target_matches(&targets[i], addr)) {
                if (matched) matched[i] = 1;
                any = 1;
            }
        return any;
    }
    if (!snap->m_npat) {
        int any = 0;
        for (int i = 0; i < snap->n_targets; i++)
            if (target_matches(&snap->targets[i], addr)) {
                if (matched) matched[i] = 1;
                any = 1;
            }
        return any;
    }
    uint32_t ids[MATCH_IDS];
    int n_ids = 0, overflow = 0;
    int full = match_side(snap->m_suf_tab, snap->m_suf_len, snap->m_suf_all,
                          snap->m_words, snap->m_suf_maxlen, addr, 1, ids, MATCH_IDS, &n_ids, &overflow);
    full |= match_side(snap->m_pre_tab, snap->m_pre_len, snap->m_pre_all,
                       snap->m_words, snap->m_pre_maxlen, addr, 0, ids, MATCH_IDS, &n_ids, &overflow);
    if (overflow) {
        int any = 0;
        for (int i = 0; i < snap->n_targets; i++)
            if (target_matches(&snap->targets[i], addr)) {
                if (matched) matched[i] = 1;
                any = 1;
            }
        return any;
    }
    if (!full) return 0;
    uint32_t ut[MATCH_IDS];
    uint8_t uf[MATCH_IDS];
    int nu = 0;
    for (int j = 0; j < n_ids; j++) {
        uint32_t tg = snap->m_pat_target[ids[j]];
        int u = -1;
        for (int q = 0; q < nu; q++)
            if (ut[q] == tg) { u = q; break; }
        if (u < 0) {
            u = nu++;
            ut[u] = tg;
            uf[u] = 0;
        }
        uf[u] |= snap->m_pat_suf[ids[j]] ? 2 : 1;
    }
    int any = 0;
    for (int q = 0; q < nu; q++) {
        const Target *t = &snap->targets[ut[q]];
        int pre_hit = uf[q] & 1, suf_hit = uf[q] & 2;
        int m;
        if (t->match_or)
            m = (t->n_pre != 0 && pre_hit) || (t->n_suf != 0 && suf_hit);
        else
            m = (t->n_pre == 0 || pre_hit) && (t->n_suf == 0 || suf_hit);
        if (!m) continue;
        if (!t->match_or && t->n_excl && target_excluded(t, addr)) continue;
        if (matched) matched[ut[q]] = 1;
        any = 1;
    }
    if (m_check) {
        uint8_t *ref = malloc((size_t)(snap->n_targets ? snap->n_targets : 1));
        if (!ref) die(tr("out of memory", "не хватает памяти"));
        memset(ref, 0, (size_t)snap->n_targets);
        int any2 = 0;
        for (int i = 0; i < snap->n_targets; i++)
            if (target_matches(&snap->targets[i], addr)) {
                ref[i] = 1;
                any2 = 1;
            }
        if (any2 != any || (matched && memcmp(ref, matched, (size_t)snap->n_targets)))
            die(tr("internal error: fast target matcher diverged from the scan (address %.48s)",
                   "внутренняя ошибка: быстрый матчер целей разошёлся с перебором (адрес %.48s)"), addr);
        free(ref);
    }
    return any;
}

int targets_match_all(const char addr[49], uint8_t *matched) {
    return targets_snap_match_all(g_active_snap, addr, matched);
}

// EN: Expected number of phrases until a hit on one pattern alone.
// RU: Ожидаемое число фраз до хита по одному шаблону.
static double expected_pattern(const Pattern *p) {
    double e = 1;
    for (int k = 0; k < p->len; k++) {
        int c = 0;
        if (p->prefix && k == 0) {
            for (int b = 'A'; b <= 'D'; b++) c += p->set[k][b];
            if (!c) return INFINITY;
            e *= 4.0 / c;
        } else {
            for (int b = 0; b < 256; b++) c += p->set[k][b];
            if (!c) return INFINITY;
            e *= 64.0 / c;
        }
    }
    return e;
}

// EN: Exact probability that a random suffix matches pattern p in both UQ and EQ simultaneously.
// EN: Flipping the tag byte by 0x40 (UQ<->EQ, 0Q<->kQ) XORs the 16-bit CRC16-CCITT by the constant
// EN: 0x5dc5, which shifts the last three base64url chars (indices 45, 46, 47) by 6-bit masks 0x05,
// EN: 0x37 and 0x05 while leaving indices 1..44 identical.
// RU: Точная вероятность одновременного совпадения случайного суффикса с шаблоном p в обеих формах
// RU: UQ и EQ. Переключение тега на 0x40 (UQ<->EQ, 0Q<->kQ) даёт постоянный XOR 0x5dc5 на CRC16-CCITT,
// RU: что сдвигает последние три символа base64url (индексы 45, 46, 47) на 6-битные маски 0x05, 0x37
// RU: и 0x05, не затрагивая индексы 1..44.
static double pattern_overlap_both(const Pattern *p) {
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    double ov = 1.0;
    for (int k = 0; k < p->len; k++) {
        int pos = 48 - p->len + k;
        int mask = pos == 45 ? 0x05 : pos == 46 ? 0x37 : pos == 47 ? 0x05 : 0;
        int c_both = 0;
        for (int i = 0; i < 64; i++) {
            unsigned char c1 = (unsigned char)B64[i];
            unsigned char c2 = (unsigned char)B64[i ^ mask];
            if (p->set[k][c1] && p->set[k][c2]) c_both++;
        }
        if (!c_both) return 0.0;
        ov *= (double)c_both / 64.0;
    }
    return ov;
}

// EN: Intersects two anchored patterns of the same side (both prefix or both suffix).
// EN: Returns 1 if the intersection is non-empty and possible, 0 otherwise.
// RU: Пересекает два заякоренных шаблона одной стороны (оба префиксы или оба суффиксы).
// RU: Возвращает 1, если пересечение непусто и достижимо, иначе 0.
static int pattern_intersect(const Pattern *a, const Pattern *b, Pattern *out) {
    if (!a || !b || !out || a->prefix != b->prefix) return 0;
    int len = a->len > b->len ? a->len : b->len;
    if (len <= 0 || len > MAXPLEN) return 0;
    memset(out, 0, sizeof *out);
    out->len = len;
    out->prefix = a->prefix;
    for (int k = 0; k < len; k++) {
        int ia = a->prefix ? k : (a->len - len + k);
        int ib = b->prefix ? k : (b->len - len + k);
        int has_a = (ia >= 0 && ia < a->len);
        int has_b = (ib >= 0 && ib < b->len);
        int any = 0;
        for (int c = 0; c < 256; c++) {
            uint8_t allow_c = 0;
            if (has_a && has_b) allow_c = (uint8_t)(a->set[ia][c] & b->set[ib][c]);
            else if (has_a) allow_c = a->set[ia][c];
            else if (has_b) allow_c = b->set[ib][c];
            else if (is_b64(c)) allow_c = 1;
            out->set[k][c] = allow_c;
            if (allow_c) any = 1;
        }
        if (!any) return 0;
    }
    return pattern_possible(out);
}

static double suffix_prob_both(const Pattern *p, int both) {
    double p1 = 1.0 / expected_pattern(p);
    if (both) p1 = 2.0 * p1 - pattern_overlap_both(p);
    return p1;
}

// EN: Builds the diff_pos-th disjoint slice of (base \ sub), where sub is already a subset of
// EN: base padded to sub->len on the free side. Returns 1 if the slice is non-empty and possible.
// RU: Строит diff_pos-й непересекающийся кусок разности (base \ sub), где sub уже является
// RU: подмножеством base, дополненного до sub->len. Возвращает 1, если кусок непуст и достижим.
static int pattern_diff_slice(const Pattern *base, const Pattern *sub, int diff_pos, Pattern *out) {
    int len = sub->len;
    if (len <= 0 || len > MAXPLEN || diff_pos < 0 || diff_pos >= len) return 0;
    memset(out, 0, sizeof *out);
    out->len = len;
    out->prefix = base->prefix;
    for (int k = 0; k < len; k++) {
        int ib = base->prefix ? k : (base->len - len + k);
        int has_b = (ib >= 0 && ib < base->len);
        int any = 0;
        for (int c = 0; c < 256; c++) {
            uint8_t b_allow = has_b ? base->set[ib][c] : (uint8_t)(is_b64(c) ? 1 : 0);
            uint8_t v = 0;
            if (k < diff_pos) v = sub->set[k][c];
            else if (k == diff_pos) v = (uint8_t)(b_allow && !sub->set[k][c]);
            else v = b_allow;
            out->set[k][c] = v;
            if (v) any = 1;
        }
        if (!any) return 0;
    }
    return pattern_possible(out);
}

typedef struct {
    Pattern p;
    Pattern s;
    int idx;
} BoxWorkItem;

// EN: Exact iterative disjoint box subtraction for (p x s) \ union(excl[0..n_excl-1]).
// EN: Overlapping exclusions never double-subtract. When stop_on_first != 0, returns 1.0 as soon
// EN: as any non-empty unexcluded box is proven (used by validation). Bounded to 4096 splits so
// EN: adversarial inputs stay fast and fail-open on satisfiability.
// RU: Точное итеративное вычитание непересекающихся прямоугольников для (p x s) \ union(excl).
// RU: Пересекающиеся исключения никогда не вычитаются дважды. При stop_on_first != 0 возвращает
// RU: 1.0 при первом доказанном непустом остатке. Ограничено 4096 разбиениями для скорости.
static double box_subtract_prob(const Pattern *p0, const Pattern *s0,
                                const ExcludePair *excl, int n_excl,
                                int both, int stop_on_first) {
    enum { BOX_MAX_SPLITS = 4096, BOX_MAX_STACK = 4096 };
    size_t cap = 64, sp = 0;
    BoxWorkItem *stk = malloc(cap * sizeof *stk);
    if (!stk) return (1.0 / expected_pattern(p0)) * suffix_prob_both(s0, both);
    stk[sp].p = *p0;
    stk[sp].s = *s0;
    stk[sp].idx = 0;
    sp++;
    double total = 0.0;
    int splits = 0;
    while (sp > 0) {
        BoxWorkItem cur = stk[--sp];
        Pattern ep, es;
        int hit_k = -1;
        for (int k = cur.idx; k < n_excl; k++) {
            if (pattern_intersect(&cur.p, &excl[k].pre, &ep) &&
                pattern_intersect(&cur.s, &excl[k].suf, &es)) {
                hit_k = k;
                break;
            }
        }
        if (hit_k < 0) {
            double vol = (1.0 / expected_pattern(&cur.p)) * suffix_prob_both(&cur.s, both);
            if (stop_on_first && vol > 0.0) { free(stk); return 1.0; }
            total += vol;
            continue;
        }
        if (splits >= BOX_MAX_SPLITS) {
            double vol = (1.0 / expected_pattern(&cur.p)) * suffix_prob_both(&cur.s, both);
            if (stop_on_first) { free(stk); return 1.0; }
            total += vol;
            continue;
        }
        splits++;
        // EN: (P x S) \ (ep x es) = ((P \ ep) x S) U (ep x (S \ es)), strictly disjoint.
        // RU: (P x S) \ (ep x es) = ((P \ ep) x S) U (ep x (S \ es)), строго не пересекаются.
        for (int pos = 0; pos < ep.len; pos++) {
            Pattern slice;
            if (!pattern_diff_slice(&cur.p, &ep, pos, &slice)) continue;
            if (sp == cap) {
                if (cap >= BOX_MAX_STACK) {
                    if (stop_on_first) { free(stk); return 1.0; }
                    total += (1.0 / expected_pattern(&slice)) * suffix_prob_both(&cur.s, both);
                    continue;
                }
                size_t ncap = cap * 2;
                if (ncap > BOX_MAX_STACK) ncap = BOX_MAX_STACK;
                BoxWorkItem *nstk = realloc(stk, ncap * sizeof *nstk);
                if (!nstk) { free(stk); return stop_on_first ? 1.0 : total; }
                stk = nstk;
                cap = ncap;
            }
            stk[sp].p = slice;
            stk[sp].s = cur.s;
            stk[sp].idx = hit_k + 1;
            sp++;
        }
        for (int pos = 0; pos < es.len; pos++) {
            Pattern slice;
            if (!pattern_diff_slice(&cur.s, &es, pos, &slice)) continue;
            if (sp == cap) {
                if (cap >= BOX_MAX_STACK) {
                    if (stop_on_first) { free(stk); return 1.0; }
                    total += (1.0 / expected_pattern(&ep)) * suffix_prob_both(&slice, both);
                    continue;
                }
                size_t ncap = cap * 2;
                if (ncap > BOX_MAX_STACK) ncap = BOX_MAX_STACK;
                BoxWorkItem *nstk = realloc(stk, ncap * sizeof *nstk);
                if (!nstk) { free(stk); return stop_on_first ? 1.0 : total; }
                stk = nstk;
                cap = ncap;
            }
            stk[sp].p = ep;
            stk[sp].s = slice;
            stk[sp].idx = hit_k + 1;
            sp++;
        }
    }
    free(stk);
    return total;
}

static int target_has_unexcluded_match(const Target *t) {
    if (!t || !t->n_pre || !t->n_suf) return 0;
    if (t->n_excl <= 0) return 1;
    for (int i = 0; i < t->n_pre; i++) {
        for (int j = 0; j < t->n_suf; j++) {
            if (box_subtract_prob(&t->pre[i], &t->suf[j], t->excl, t->n_excl, 0, 1) > 0.0)
                return 1;
        }
    }
    return 0;
}

double target_probability_ex(const Target *t, int both) {
    double p_pre = 0, p_suf = 0;
    for (int k = 0; k < t->n_pre; k++) p_pre += 1 / expected_pattern(&t->pre[k]);
    for (int k = 0; k < t->n_suf; k++) p_suf += suffix_prob_both(&t->suf[k], both);
    if (p_pre > 1.0) p_pre = 1.0;
    if (p_suf > 1.0) p_suf = 1.0;
    if (t->match_or) { // EN: one of the two groups suffices | RU: достаточно одной из двух групп
        if (t->n_pre && t->n_suf) return p_pre + p_suf - p_pre * p_suf;
        return p_pre + p_suf;
    }
    if (t->n_pre) {
        if (t->n_suf) {
            double p = p_pre * p_suf;
            if (t->n_excl > 0) {
                double rem = 0.0;
                for (int i = 0; i < t->n_pre; i++)
                    for (int j = 0; j < t->n_suf; j++)
                        rem += box_subtract_prob(&t->pre[i], &t->suf[j], t->excl, t->n_excl, both, 0);
                if (rem > p) rem = p;
                if (rem < 0.0) rem = 0.0;
                return rem;
            }
            return p;
        }
        return p_pre;
    }
    if (t->n_suf) return p_suf;
    return 0;
}

double target_probability(const Target *t) {
    return target_probability_ex(t, opt.form == FORM_BOTH);
}

double target_expected(const Target *t) {
    double p = target_probability(t);
    return p > 0 ? 1 / p : INFINITY;
}

// ---------------------------------------------------------------- live target hot-reload (non-fatal)

static int allow_checked(uint8_t *set, int c, int ignore_case, char *err, size_t err_cap) {
    if (!is_b64(c)) {
        if (err && err_cap) snprintf(err, err_cap, "pattern may contain only A-Z a-z 0-9 - _ and [...] classes");
        return -1;
    }
    set[c] = 1;
    if (ignore_case && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) set[c ^ 0x20] = 1;
    return 0;
}

static int pattern_parse_one_checked(Pattern *p, const char *s, int prefix, int ignore_case,
                                     char *err, size_t err_cap) {
    if (!s || !s[0]) {
        if (err && err_cap) snprintf(err, err_cap, "empty pattern");
        return -1;
    }
    memset(p, 0, sizeof *p);
    size_t i = 0, n = strlen(s);
    int len = 0;
    while (i < n) {
        if (len >= MAXPLEN) {
            if (err && err_cap) snprintf(err, err_cap, "pattern longer than %d characters", MAXPLEN);
            return -1;
        }
        uint8_t *set = p->set[len];
        if (s[i] == '[') {
            const char *close = strchr(s + i, ']');
            if (!close || close == s + i + 1) {
                if (err && err_cap) snprintf(err, err_cap, "unclosed [ in pattern");
                return -1;
            }
            size_t j = i + 1, end = (size_t)(close - s);
            int added = 0;
            while (j < end) {
                if (j + 2 < end && s[j + 1] == '-') {
                    if ((unsigned char)s[j] > (unsigned char)s[j + 2]) {
                        if (err && err_cap) snprintf(err, err_cap, "bad range in pattern");
                        return -1;
                    }
                    for (int c = (unsigned char)s[j]; c <= (unsigned char)s[j + 2]; c++) {
                        if (is_b64(c)) {
                            if (allow_checked(set, c, ignore_case, err, err_cap) != 0) return -1;
                            added = 1;
                        }
                    }
                    j += 3;
                } else {
                    if (allow_checked(set, (unsigned char)s[j], ignore_case, err, err_cap) != 0) return -1;
                    added = 1;
                    j++;
                }
            }
            if (!added) {
                if (err && err_cap) snprintf(err, err_cap, "character class matches no valid address characters");
                return -1;
            }
            i = end + 1;
        } else {
            if (allow_checked(set, (unsigned char)s[i], ignore_case, err, err_cap) != 0) return -1;
            i++;
        }
        len++;
    }
    if (!len) {
        if (err && err_cap) snprintf(err, err_cap, "empty pattern");
        return -1;
    }
    p->len = len;
    p->prefix = prefix != 0;
    snprintf(p->str, sizeof p->str, "%s", s);
    return 0;
}

static int pattern_add_checked(Pattern **arr, int *count, int *cap, const char *s, int prefix,
                               int ignore_case, char *err, size_t err_cap) {
    if (!s || !s[0]) {
        if (err && err_cap) snprintf(err, err_cap, "empty pattern");
        return -1;
    }
    if (*count == *cap) {
        int ncap = *cap ? *cap * 2 : 8;
        Pattern *p = realloc(*arr, (size_t)ncap * sizeof *p);
        if (!p) {
            if (err && err_cap) snprintf(err, err_cap, "out of memory");
            return -1;
        }
        *arr = p;
        *cap = ncap;
    }
    if (pattern_parse_one_checked(&(*arr)[*count], s, prefix, ignore_case, err, err_cap) != 0)
        return -1;
    (*count)++;
    return 0;
}

static int target_slug_checked(const char *label, char *out, size_t cap) {
    const unsigned char *s = (const unsigned char *)label;
    size_t n = strlen(label), i = 0, o = 0;
    int sep = 0;
    while (i < n) {
        size_t used = 1;
        uint32_t cp = 0xFFFD;
        if (!utf8_decode(s + i, n - i, &used, &cp)) used = 1;
        i += used;
        const char *lat = translit_cp(cp);
        if (lat) {
            for (const char *p = lat; *p && o + 1 < cap; p++) { out[o++] = *p; sep = 0; }
        } else if (cp < 0x80 && is_b64((int)cp)) {
            if (o + 1 < cap) { out[o++] = (char)cp; sep = 0; }
        } else if (o > 0 && !sep && o + 1 < cap) {
            out[o++] = '_';
            sep = 1;
        }
    }
    while (o > 0 && out[o - 1] == '_') o--;
    out[o] = 0;
    return o > 0 ? 0 : -1;
}

static int strlist_add_checked(StrList *l, const char *s, size_t len) {
    if ((size_t)l->n == (size_t)l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        char **v = realloc(l->v, (size_t)cap * sizeof *v);
        if (!v) return -1;
        l->v = v;
        l->cap = cap;
    }
    char *copy = malloc(len + 1);
    if (!copy) return -1;
    memcpy(copy, s, len);
    copy[len] = 0;
    l->v[l->n++] = copy;
    return 0;
}

static int strlist_add_csv_checked(StrList *l, const char *s) {
    const char *p = s;
    int added = 0;
    for (;;) {
        const char *comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        if (len) {
            if (strlist_add_checked(l, p, len) != 0) return -1;
            added++;
        }
        if (!comma) break;
        p = comma + 1;
    }
    return added > 0 ? 0 : -1;
}

enum { LIVE_TARGETS_MAX = 1024 };

static int live_path_ascii(const char *s) {
    if (!s || !s[0]) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (*p < 0x20 || *p >= 0x7F) return 0;
    return 1;
}

static int live_out_path_safe(const char *s) {
    if (!live_path_ascii(s)) return 0;
    // EN: Defense in depth: reject UNC/network paths (including mixed slashes), pseudo-fs
    // EN: prefixes, remote drives, and ".." traversal.
    // RU: Дополнительная защита: отклоняем UNC/сетевые пути (включая смешанные слэши),
    // RU: псевдо-ФС, сетевые диски и переходы "..".
    if ((s[0] == '\\' || s[0] == '/') && (s[1] == '\\' || s[1] == '/')) return 0;
    if (!platform_path_is_local(s)) return 0;
    if (!strncmp(s, "/dev/", 5) || !strcmp(s, "/dev") ||
        !strncmp(s, "/proc/", 6) || !strcmp(s, "/proc") ||
        !strncmp(s, "/sys/", 5) || !strcmp(s, "/sys"))
        return 0;
    const char *p = s;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' &&
            (p == s || p[-1] == '/' || p[-1] == '\\') &&
            (p[2] == 0 || p[2] == '/' || p[2] == '\\'))
            return 0;
        p++;
    }
    return 1;
}

static void trim_ws(char **ps, char **pe) {
    char *s = *ps, *e = *pe;
    while (s < e && (*s == ' ' || *s == '\t' || *s == '\r')) s++;
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    *ps = s;
    *pe = e;
}

int targets_parse_live_text(const char *text, size_t len, const char *default_out_dir,
                            TargetSnapshot **out_snap, char *err, size_t err_cap) {
    if (out_snap) *out_snap = NULL;
    if (err && err_cap) err[0] = 0;
    if (!text || len == 0 || !out_snap) {
        if (err && err_cap) snprintf(err, err_cap, "empty targets file");
        return -1;
    }
    if (memchr(text, 0, len) != NULL) {
        if (err && err_cap) snprintf(err, err_cap, "targets file contains NUL byte");
        return -1;
    }
    TargetSnapshot *snap = calloc(1, sizeof *snap);
    if (!snap) {
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return -1;
    }
    snap->refcount = 1;
    int cap = 0;
    int saw_format = 0, saw_version = 0;
    int in_target = 0;
    size_t pos = 0;
    int lineno = 0;
    // EN: skip optional UTF-8 BOM | RU: пропускаем необязательный UTF-8 BOM
    if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
        pos = 3;

    while (pos < len) {
        lineno++;
        size_t lstart = pos;
        while (pos < len && text[pos] != '\n') pos++;
        size_t llen = pos - lstart;
        if (pos < len && text[pos] == '\n') pos++;
        if (llen >= 4096) {
            if (err && err_cap) snprintf(err, err_cap, "line %d too long", lineno);
            target_snap_free(snap);
            return -1;
        }
        char line[4096];
        memcpy(line, text + lstart, llen);
        line[llen] = 0;
        char *s = line, *e = line + llen;
        trim_ws(&s, &e);
        *e = 0;
        if (s == e || *s == '#') continue;

        if (!strcmp(s, "[target]")) {
            if (snap->n_targets >= LIVE_TARGETS_MAX) {
                if (err && err_cap) snprintf(err, err_cap, "too many targets (max %d)", LIVE_TARGETS_MAX);
                target_snap_free(snap);
                return -1;
            }
            if (snap->n_targets == cap) {
                int ncap = cap ? cap * 2 : 8;
                Target *nt = realloc(snap->targets, (size_t)ncap * sizeof *nt);
                if (!nt) {
                    if (err && err_cap) snprintf(err, err_cap, "out of memory");
                    target_snap_free(snap);
                    return -1;
                }
                snap->targets = nt;
                cap = ncap;
            }
            Target *t = &snap->targets[snap->n_targets++];
            memset(t, 0, sizeof *t);
            t->count_given = 1;
            t->count = 1;
            in_target = 1;
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) {
            if (err && err_cap) snprintf(err, err_cap, "line %d: expected key = value", lineno);
            target_snap_free(snap);
            return -1;
        }
        char *ks = s, *ke = eq;
        char *vs = eq + 1, *ve = e;
        trim_ws(&ks, &ke);
        trim_ws(&vs, &ve);
        *ke = 0;
        *ve = 0;

        if (!in_target) {
            if (!strcmp(ks, "format")) {
                if (strcmp(vs, "gramvanity-targets") != 0) {
                    if (err && err_cap) snprintf(err, err_cap, "unsupported targets format: %s", vs);
                    target_snap_free(snap);
                    return -1;
                }
                saw_format = 1;
            } else if (!strcmp(ks, "version")) {
                if (strcmp(vs, "1") != 0) {
                    if (err && err_cap) snprintf(err, err_cap, "unsupported targets version: %s", vs);
                    target_snap_free(snap);
                    return -1;
                }
                saw_version = 1;
            } else {
                if (err && err_cap) snprintf(err, err_cap, "line %d: unknown header key '%s'", lineno, ks);
                target_snap_free(snap);
                return -1;
            }
            continue;
        }

        Target *t = &snap->targets[snap->n_targets - 1];
        if (!strcmp(ks, "label")) {
            if (vs[0]) {
                if (target_label_normalize_checked(vs, t->label, sizeof t->label) != 0 ||
                    target_slug_checked(t->label, t->given_name, sizeof t->given_name) != 0 ||
                    !target_name_ok(t->given_name)) {
                    if (err && err_cap) snprintf(err, err_cap, "line %d: invalid or oversized target label", lineno);
                    target_snap_free(snap);
                    return -1;
                }
                t->name_given = 1;
            }
        } else if (!strcmp(ks, "prefix")) {
            if (vs[0]) {
                if (strlist_add_csv_checked(&t->prefix, vs) != 0) {
                    if (err && err_cap) snprintf(err, err_cap, "line %d: invalid prefix list", lineno);
                    target_snap_free(snap);
                    return -1;
                }
                t->has_prefix = 1;
            }
        } else if (!strcmp(ks, "suffix")) {
            if (vs[0]) {
                if (strlist_add_csv_checked(&t->suffix, vs) != 0) {
                    if (err && err_cap) snprintf(err, err_cap, "line %d: invalid suffix list", lineno);
                    target_snap_free(snap);
                    return -1;
                }
                t->has_suffix = 1;
            }
        } else if (!strcmp(ks, "exclude")) {
            if (vs[0]) {
                if (strlist_add_csv_checked(&t->exclude, vs) != 0) {
                    if (err && err_cap) snprintf(err, err_cap, "line %d: invalid exclude list", lineno);
                    target_snap_free(snap);
                    return -1;
                }
                t->has_exclude = 1;
            }
        } else if (!strcmp(ks, "ignore_case")) {
            if (!strcmp(vs, "1") || !strcmp(vs, "true")) { t->ignore_case = 1; t->ignore_case_given = 1; }
            else if (!strcmp(vs, "0") || !strcmp(vs, "false")) { t->ignore_case = 0; t->ignore_case_given = 1; }
            else {
                if (err && err_cap) snprintf(err, err_cap, "line %d: invalid ignore_case", lineno);
                target_snap_free(snap);
                return -1;
            }
        } else if (!strcmp(ks, "match")) {
            if (!strcmp(vs, "or")) { t->match_or = 1; t->match_given = 1; }
            else if (!strcmp(vs, "and")) { t->match_or = 0; t->match_given = 1; }
            else {
                if (err && err_cap) snprintf(err, err_cap, "line %d: invalid match '%s'", lineno, vs);
                target_snap_free(snap);
                return -1;
            }
        } else if (!strcmp(ks, "all_patterns")) {
            if (!strcmp(vs, "1") || !strcmp(vs, "true")) { t->all_patterns = 1; t->all_patterns_given = 1; }
            else if (!strcmp(vs, "0") || !strcmp(vs, "false")) { t->all_patterns = 0; t->all_patterns_given = 1; }
            else {
                if (err && err_cap) snprintf(err, err_cap, "line %d: invalid all_patterns", lineno);
                target_snap_free(snap);
                return -1;
            }
        } else if (!strcmp(ks, "count")) {
            uint64_t cv = 0;
            if (parse_u64(vs, &cv) != 0) {
                if (err && err_cap) snprintf(err, err_cap, "line %d: invalid count", lineno);
                target_snap_free(snap);
                return -1;
            }
            if (cv == 0) {
                t->count_given = 0;
                t->count = 0;
            } else {
                t->count_given = 1;
                t->count = cv;
            }
        } else if (!strcmp(ks, "out")) {
            if (vs[0]) {
                if (!live_out_path_safe(vs) || strlen(vs) >= sizeof t->out_dir) {
                    if (err && err_cap) snprintf(err, err_cap, "line %d: invalid out path", lineno);
                    target_snap_free(snap);
                    return -1;
                }
                snprintf(t->out_dir, sizeof t->out_dir, "%s", vs);
                t->out_given = 1;
            }
        } else {
            if (err && err_cap) snprintf(err, err_cap, "line %d: unknown target key '%s'", lineno, ks);
            target_snap_free(snap);
            return -1;
        }
    }

    if (!saw_format || !saw_version) {
        if (err && err_cap) snprintf(err, err_cap, "missing format/version header");
        target_snap_free(snap);
        return -1;
    }
    if (snap->n_targets <= 0) {
        if (err && err_cap) snprintf(err, err_cap, "at least one [target] block is required");
        target_snap_free(snap);
        return -1;
    }

    // EN: Resolve unique target ids, compile patterns non-fatally, validate prefixes, bind out_dir.
    // RU: Разрешаем уникальные id целей, компилируем шаблоны нефатально, проверяем префиксы, задаём out_dir.
    int unnamed = 0;
    for (int i = 0; i < snap->n_targets; i++) {
        Target *t = &snap->targets[i];
        char base[MAX_TARGET_NAME];
        if (t->name_given && t->given_name[0]) snprintf(base, sizeof base, "%s", t->given_name);
        else snprintf(base, sizeof base, "t%d", ++unnamed);
        snprintf(t->name, sizeof t->name, "%s", base);
        for (int suffix = 2;; suffix++) {
            int clash = 0;
            for (int k = 0; k < i; k++)
                if (!strcmp(snap->targets[k].name, t->name)) { clash = 1; break; }
            if (!clash) break;
            snprintf(t->name, sizeof t->name, "%.40s%d", base, suffix);
        }
        if (!t->label[0]) snprintf(t->label, sizeof t->label, "%s", t->name);
        if (!t->out_given && default_out_dir && default_out_dir[0])
            snprintf(t->out_dir, sizeof t->out_dir, "%s", default_out_dir);

        int cap_pre = 0, cap_suf = 0, cap_ex = 0;
        for (int k = 0; k < t->prefix.n; k++) {
            if (pattern_add_checked(&t->pre, &t->n_pre, &cap_pre, t->prefix.v[k], 1, t->ignore_case, err, err_cap) != 0) {
                target_snap_free(snap);
                return -1;
            }
        }
        for (int k = 0; k < t->suffix.n; k++) {
            if (pattern_add_checked(&t->suf, &t->n_suf, &cap_suf, t->suffix.v[k], 0, t->ignore_case, err, err_cap) != 0) {
                target_snap_free(snap);
                return -1;
            }
        }
        for (int k = 0; k < t->exclude.n; k++) {
            if (exclude_add_checked(&t->excl, &t->n_excl, &cap_ex, t->exclude.v[k], t->ignore_case, err, err_cap) != 0) {
                target_snap_free(snap);
                return -1;
            }
        }
        if (!t->n_pre && !t->n_suf) {
            if (err && err_cap) snprintf(err, err_cap, "target \"%s\" has no prefix or suffix", t->name);
            target_snap_free(snap);
            return -1;
        }
        if (t->n_excl > 0 && (t->match_or || t->all_patterns || !t->n_pre || !t->n_suf)) {
            if (err && err_cap) snprintf(err, err_cap, "target \"%s\": exclude requires both prefix and suffix with match = and (without all_patterns)", t->name);
            target_snap_free(snap);
            return -1;
        }
        for (int k = 0; k < t->n_pre; k++) {
            if (!pattern_possible(&t->pre[k])) {
                if (err && err_cap) snprintf(err, err_cap, "target \"%s\": prefix \"%s\" can never match (first char must allow A-D)",
                                             t->name, t->pre[k].str);
                target_snap_free(snap);
                return -1;
            }
        }
        if (t->n_excl > 0 && !target_has_unexcluded_match(t)) {
            if (err && err_cap) snprintf(err, err_cap, "target \"%s\": exclusions leave no matching addresses", t->name);
            target_snap_free(snap);
            return -1;
        }
        if (t->n_pre > 0) {
            t->pre_hits = calloc((size_t)t->n_pre, sizeof *t->pre_hits);
            if (!t->pre_hits) {
                if (err && err_cap) snprintf(err, err_cap, "out of memory");
                target_snap_free(snap);
                return -1;
            }
            t->pre_hits_cap = t->n_pre;
        }
        if (t->n_suf > 0) {
            t->suf_hits = calloc((size_t)t->n_suf, sizeof *t->suf_hits);
            if (!t->suf_hits) {
                if (err && err_cap) snprintf(err, err_cap, "out of memory");
                target_snap_free(snap);
                return -1;
            }
            t->suf_hits_cap = t->n_suf;
        }
    }

    if (target_snap_build_tables(snap, err, err_cap) != 0) {
        target_snap_free(snap);
        return -1;
    }
    *out_snap = snap;
    return 0;
}

static int targets_same_spec(const Target *a, const Target *b) {
    if (a->ignore_case != b->ignore_case || a->match_or != b->match_or ||
        a->all_patterns != b->all_patterns || a->n_pre != b->n_pre || a->n_suf != b->n_suf ||
        a->n_excl != b->n_excl)
        return 0;
    for (int k = 0; k < a->n_pre; k++)
        if (strcmp(a->pre[k].str, b->pre[k].str) != 0) return 0;
    for (int k = 0; k < a->n_suf; k++)
        if (strcmp(a->suf[k].str, b->suf[k].str) != 0) return 0;
    for (int k = 0; k < a->n_excl; k++)
        if (strcmp(a->excl[k].str, b->excl[k].str) != 0) return 0;
    return 1;
}

TargetSnapshot *target_snap_swap_locked(TargetSnapshot *next, uint64_t seq) {
    TargetSnapshot *old = g_active_snap;
    if (next) {
        next->gen = seq;
        if (old && old->n_targets > 0 && next->n_targets > 0) {
            // EN: Preserve hit counters for unchanged targets without allocating under stat_lock.
            // RU: Сохраняем счётчики хитов для неизменившихся целей без выделений под stat_lock.
            uint8_t used_old[LIVE_TARGETS_MAX];
            uint8_t used_new[LIVE_TARGETS_MAX];
            int no = old->n_targets < LIVE_TARGETS_MAX ? old->n_targets : LIVE_TARGETS_MAX;
            int nn = next->n_targets < LIVE_TARGETS_MAX ? next->n_targets : LIVE_TARGETS_MAX;
            memset(used_old, 0, (size_t)no);
            memset(used_new, 0, (size_t)nn);
            for (int pass = 0; pass < 2; pass++) {
                for (int ni = 0; ni < nn; ni++) {
                    if (used_new[ni]) continue;
                    Target *nt = &next->targets[ni];
                    for (int oi = 0; oi < no; oi++) {
                        if (used_old[oi]) continue;
                        const Target *ot = &old->targets[oi];
                        if (!targets_same_spec(ot, nt)) continue;
                        if (pass == 0 && strcmp(ot->label, nt->label) != 0 && strcmp(ot->name, nt->name) != 0)
                            continue;
                        used_old[oi] = 1;
                        used_new[ni] = 1;
                        nt->hits = ot->hits;
                        for (int k = 0; k < nt->n_pre && k < ot->n_pre; k++)
                            nt->pre_hits[k] = ot->pre_hits[k];
                        for (int k = 0; k < nt->n_suf && k < ot->n_suf; k++)
                            nt->suf_hits[k] = ot->suf_hits[k];
                        break;
                    }
                }
            }
        }
        g_active_snap = next;
        targets = next->targets;
        n_targets = next->n_targets;
        n_targets_cap = next->n_targets;
    }
    return old;
}

void targets_propagate_hit_locked(const TargetSnapshot *hit_snap, int hit_idx, int both,
                                  uint8_t active_mask,
                                  const char uq[49], const char eq[49], const char shown[49]) {
    if (!g_active_snap || g_active_snap == hit_snap || !hit_snap ||
        hit_idx < 0 || hit_idx >= hit_snap->n_targets)
        return;
    const Target *src = &hit_snap->targets[hit_idx];
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < g_active_snap->n_targets; i++) {
            Target *dst = &g_active_snap->targets[i];
            if (!targets_same_spec(src, dst)) continue;
            if (pass == 0 && strcmp(src->label, dst->label) != 0 && strcmp(src->name, dst->name) != 0)
                continue;
            dst->hits++;
            for (int k = 0; k < dst->n_pre; k++) {
                int m = both ? (((active_mask & 1) && pattern_matches(&dst->pre[k], uq)) ||
                                ((active_mask & 2) && pattern_matches(&dst->pre[k], eq)))
                             : pattern_matches(&dst->pre[k], shown);
                if (m) dst->pre_hits[k]++;
            }
            for (int k = 0; k < dst->n_suf; k++) {
                int m = both ? (((active_mask & 1) && pattern_matches(&dst->suf[k], uq)) ||
                                ((active_mask & 2) && pattern_matches(&dst->suf[k], eq)))
                             : pattern_matches(&dst->suf[k], shown);
                if (m) dst->suf_hits[k]++;
            }
            return;
        }
    }
}
