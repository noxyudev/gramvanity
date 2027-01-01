// EN: pattern.h - target blocks and their patterns: parsing, compilation, matching and probability.
// RU: pattern.h - блоки --target и их шаблоны: разбор, компиляция, сопоставление и вероятность.
#ifndef SV_PATTERN_H
#define SV_PATTERN_H

#include <stddef.h>
#include <stdint.h>

enum { MAXPLEN = 10 };
enum { MAX_TARGET_NAME = 64 };
// EN: UTF-8 bytes of the name as the user typed it
// RU: UTF-8-байты имени в том виде, как его ввёл пользователь
enum { MAX_TARGET_LABEL = 128 };

typedef struct {
    uint8_t set[MAXPLEN][256]; // EN: set[k][c]: byte c allowed at position k of the pattern
                               // RU: set[k][c]: байт c допустим в позиции k шаблона
    int len;
    // EN: 1 = match right after the 2-char form tag (UQ/EQ/0Q/kQ), 0 = match at the end
    // RU: 1 = совпадение сразу после 2-символьного тега формы (UQ/EQ/0Q/kQ), 0 = в конце
    int prefix;
    char str[128];
} Pattern;

typedef struct {
    Pattern pre;
    Pattern suf;
    char str[260]; // EN: canonical "pre:suf" form | RU: каноническая форма "pre:suf"
} ExcludePair;

typedef struct {
    char **v;
    int n, cap;
} StrList;

typedef struct {
    char name[MAX_TARGET_NAME];       // EN: resolved ASCII id used in file names (t1, t2, ...)
                                      // RU: итоговый ASCII-идентификатор для имён файлов (t1, t2, ...)
    char label[MAX_TARGET_LABEL];     // EN: name from --target (UTF-8), shown in reports
                                      // RU: имя из --target (UTF-8), показывается в отчётах
    char given_name[MAX_TARGET_NAME]; // EN: transliterated id from --target, empty when unnamed
                                      // RU: транслитерированный id из --target, пусто без имени
    int name_given;                   // EN: --target had a name (label/given_name are set)
                                      // RU: у --target было имя (label/given_name заданы)
    StrList prefix, suffix;           // EN: patterns given inside the target block
                                      // RU: шаблоны, заданные внутри блока цели
    StrList exclude;                  // EN: excluded "pre:suf" pairs inside the target block
                                      // RU: исключённые пары "pre:suf" внутри блока цели
    int has_prefix, has_suffix;       // EN: an own pattern list replaces the global default list
                                      // RU: свой список шаблонов заменяет глобальный список по умолчанию
    int has_exclude;                  // EN: own exclusion list replaces the global default list
                                      // RU: свой список исключений заменяет глобальный список по умолчанию
    int count_given;
    uint64_t count;                   // EN: 0 with count_given = 0 means unlimited
                                      // RU: 0 при count_given = 0 означает без ограничения
    int ignore_case_given, ignore_case;
    // EN: --match or: one group (prefix or suffix) suffices
    // RU: --match or: достаточно одной группы (префикса или окончания)
    int match_given, match_or;
    // EN: --all-patterns: --count applies to every pattern
    // RU: --all-patterns: --count применяется к каждому шаблону
    int all_patterns_given, all_patterns;
    // EN: saved hits per compiled pattern (grown in target_compile)
    // RU: сохранённые хиты по скомпилированным шаблонам (растут в target_compile)
    uint64_t *pre_hits, *suf_hits;
    int pre_hits_cap, suf_hits_cap;
    int out_given;
    char out_dir[4096];               // EN: effective hit directory | RU: действующий каталог хитов
    Pattern *pre, *suf;
    int n_pre, n_suf;
    ExcludePair *excl;                // EN: compiled excluded prefix:suffix pairs (AND targets)
                                      // RU: скомпилированные исключённые пары prefix:suffix (цели AND)
    int n_excl;
    int hits;                         // EN: hits saved for this target | RU: сохранённые хиты этой цели
} Target;

// EN: grows on demand: the number of targets is limited only by memory
// RU: растёт по необходимости: число целей ограничено только памятью
extern Target *targets;
extern int n_targets;
extern int n_targets_cap;
// EN: at least one --target was given | RU: был задан хотя бы один --target
extern int targets_declared;
// EN: target block that receives target options, -1 = globals
// RU: блок цели, принимающий опции целей, -1 = глобальные
extern int cur_target;

// EN: Raw global pattern lists. They are compiled per target after all options are parsed, so that
// EN: --ignore-case works regardless of its position.
// RU: Исходные глобальные списки шаблонов. Они компилируются для каждой цели после разбора всех опций,
// RU: чтобы --ignore-case работал независимо от своей позиции.
extern StrList g_prefix, g_suffix, g_exclude;

void strlist_add(StrList *l, const char *s, size_t len);
// EN: One --prefix/--suffix value may hold several comma-separated patterns.
// RU: Одно значение --prefix/--suffix может содержать несколько шаблонов через запятую.
void strlist_add_csv(StrList *l, const char *s);
void target_add_patterns(Target *t, int prefix, const char *value);
void target_add_excludes(Target *t, const char *value);
Target *new_target(void);
// EN: Normalizes the --target name to UTF-8 (Windows may hand it over in CP1251).
// RU: Приводит имя --target к UTF-8 (Windows может передать его в CP1251).
void target_label_normalize(const char *in, char *out, size_t cap);
// EN: Builds the ASCII id used in file names. Cyrillic is transliterated (Паша -> Pasha); other
// EN: punctuation becomes a single underscore. The original label stays untouched for reports.
// RU: Строит ASCII-идентификатор для имён файлов. Кириллица транслитерируется (Паша -> Pasha), прочая
// RU: пунктуация заменяется одним подчёркиванием. Исходная метка остаётся нетронутой для отчётов.
void target_slug(const char *label, char *out, size_t cap);
const char *target_display(const Target *t, char *buf, size_t cap);
// EN: Compiles the effective prefix and suffix lists of a target. Own lists replace the global defaults
// EN: per group: a target with only --suffix uses the global prefixes and its own suffixes.
// RU: Компилирует действующие списки префиксов и окончаний цели. Свои списки заменяют глобальные
// RU: значения по умолчанию по группам: цель только с --suffix берёт глобальные префиксы и свои окончания.
void target_compile(Target *t);
// EN: Returns 1 if name is non-empty, shorter than MAX_TARGET_NAME and contains only file-name-safe
// EN: URL-base64 characters (A-Z a-z 0-9 - _).
// RU: Возвращает 1, если имя непустое, короче MAX_TARGET_NAME и состоит только из безопасных для
// RU: имени файла символов URL-base64 (A-Z a-z 0-9 - _).
int target_name_ok(const char *name);
// EN: Resolves target ids after parsing: unnamed targets become t1, t2, ... and duplicate ids get a
// EN: numeric suffix (A, A2, A3). The label keeps the name exactly as the user typed it.
// RU: Определяет идентификаторы целей после разбора: безымянные становятся t1, t2, ..., а дубликаты
// RU: получают числовой суффикс (A, A2, A3). Метка сохраняет имя ровно как его ввёл пользователь.
void target_names_resolve(void);
// EN: Applies the global target defaults and compiles the patterns without touching the filesystem.
// RU: Применяет глобальные значения целей и компилирует шаблоны без обращения к файловой системе.
void targets_prepare(void);
// EN: Binds default hit directories after the job folder has been created.
// RU: Привязывает стандартные папки хитов после создания папки задания.
void targets_bind_out_dirs(void);
// EN: A prefix is possible only if its first position accepts A, B, C or D.
// RU: Префикс возможен, только если его первая позиция допускает A, B, C или D.
int pattern_possible(const Pattern *p);
void targets_validate(void);
int pattern_matches(const Pattern *p, const char addr[49]);
// EN: A normal target needs one matching prefix (if it has prefixes) AND one matching suffix (if it has
// EN: suffixes). --match or relaxes this: one of the two groups suffices.
// RU: Обычной цели нужен один подходящий префикс (если префиксы есть) И одно подходящее окончание
// RU: (если окончания есть). --match or смягчает это: достаточно одной из двух групп.
int target_matches(const Target *t, const char addr[49]);
// EN: Returns 1 if any target uses suffix patterns (or if the matcher has not been built yet).
// RU: Возвращает 1, если хотя бы одна цель содержит суффиксы (или матчер ещё не собран).
int targets_have_suffix(void);
// EN: Builds the all-targets matching tables from the compiled targets. Call after targets_prepare()
// EN: or targets_from_checkpoint(), and again whenever the target set changes.
// RU: Строит таблицы сопоставления по всем целям из скомпилированных целей. Вызывать после
// RU: targets_prepare() или targets_from_checkpoint() и при каждой смене набора целей.
void targets_match_build(void);
// EN: Matches the address against every target at once (exact bitset NFA over the anchored patterns):
// EN: sets matched[i] = 1 for every matching target and returns 1 if at least one target matched.
// EN: matched may be NULL when only the boolean result is needed. Requires targets_match_build().
// RU: Сопоставляет адрес со всеми целями сразу (точный битсет-NFA по заякоренным шаблонам): ставит
// RU: matched[i] = 1 для каждой совпавшей цели и возвращает 1, если совпала хотя бы одна цель.
// RU: matched может быть NULL, если нужен только логический результат. Требует targets_match_build().
int targets_match_all(const char addr[49], uint8_t *matched);
// EN: Probability that one address (or either UQ/EQ when both != 0) matches this target.
// RU: Вероятность того, что один адрес (или любой из UQ/EQ при both != 0) совпадёт с этой целью.
double target_probability_ex(const Target *t, int both);
// EN: Probability that one address matches this target under the active opt.form.
// RU: Вероятность того, что один адрес совпадёт с этой целью для текущего opt.form.
double target_probability(const Target *t);
// EN: Expected number of phrases until a hit on this target alone.
// RU: Ожидаемое число фраз до хита только по этой цели.
double target_expected(const Target *t);

// EN: Immutable reference-counted target + matcher snapshot for lock-free per-candidate scanning
// EN: and zero-downtime live target hot-reload (Variant B).
// RU: Неизменяемый снимок целей и матчера со счётчиком ссылок для lock-free проверки кандидатов
// RU: и горячей перезагрузки целей без остановки GPU (Вариант B).
typedef struct TargetSnapshot {
    uint32_t refcount;
    uint64_t gen;
    Target  *targets;
    int      n_targets;
    uint32_t m_words;
    uint32_t m_npat;
    uint32_t m_suf_maxlen;
    uint32_t m_pre_maxlen;
    uint64_t *m_suf_tab;
    uint64_t *m_pre_tab;
    uint64_t *m_suf_len;
    uint64_t *m_pre_len;
    uint64_t *m_suf_all;
    uint64_t *m_pre_all;
    uint32_t *m_pat_target;
    uint8_t  *m_pat_suf;
    double   *cached_prob;
    double   *cached_exp;
} TargetSnapshot;

// EN: Snapshot lifecycle helpers (caller holds stat_lock for *_locked variants; release is lock-free).
// RU: Управление жизненным циклом снимка (для *_locked вызывающий держит stat_lock; release без блокировки).
TargetSnapshot *target_snap_acquire_locked(void);
TargetSnapshot *target_snap_peek_locked(void);
void            target_snap_release(TargetSnapshot *snap);
TargetSnapshot *target_snap_swap_locked(TargetSnapshot *next, uint64_t seq);

// EN: Snapshot-scoped fast matching (lock-free, reads only immutable fields of snap).
// RU: Быстрое сопоставление по снимку (lock-free, читает только неизменяемые поля snap).
int targets_snap_have_suffix(const TargetSnapshot *snap);
int targets_snap_match_all(const TargetSnapshot *snap, const char addr[49], uint8_t *matched);

// EN: Non-fatal parser and compiler for the live --targets-file ("gramvanity-targets" v1 text format).
// EN: Never calls die(); returns 0 on success with a freshly built TargetSnapshot (*out_snap, refcount=1),
// EN: or -1 on error (filling err when non-NULL).
// RU: Нефатальный парсер и компилятор для живого --targets-file (текстовый формат "gramvanity-targets" v1).
// RU: Никогда не вызывает die(); возвращает 0 при успехе и готовый TargetSnapshot (*out_snap, refcount=1),
// RU: либо -1 при ошибке (заполняя err).
int targets_parse_live_text(const char *text, size_t len, const char *default_out_dir,
                            TargetSnapshot **out_snap, char *err, size_t err_cap);

// EN: Propagates a hit counted on an older snapshot to the currently active snapshot if a hot-reload
// EN: occurred while the hit was being verified/saved. Caller MUST hold stat_lock.
// RU: Переносит хит, засчитанный на старом снимке, в текущий активный снимок, если во время проверки
// RU: и сохранения хита произошла горячая перезагрузка. Вызывающий ОБЯЗАН держать stat_lock.
void targets_propagate_hit_locked(const TargetSnapshot *hit_snap, int hit_idx, int both,
                                  uint8_t active_mask,
                                  const char uq[49], const char eq[49], const char shown[49]);

#endif
