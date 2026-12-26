# План реализации: третий режим формы адреса `both` (`UQ/EQ` и `0Q/kQ`)

> Единый согласованный план, объединённый по результатам двух независимых планов и их обсуждения.  
> Статус: **реализовано** (прошло ревью и исправления).

## 1. Цель и ключевая идея

Добавить третий вариант выбора формы адреса в дополнение к `uq` (non-bounceable) и `eq` (bounceable):

- CLI: `--form both` (по умолчанию остаётся `uq`).
- Mainnet: одновременная проверка обеих форм `UQ` и `EQ`.
- Testnet (`tg-wallet`): одновременная проверка `0Q` и `kQ`.
- **GPU-ядра (`opencl/kernel.cl`, `ed25519_gpu.cl`, `embedded.h`) и верификатор (`verify-go/`) не меняются** — GPU вообще не знает о форме адреса, поэтому накладных расходов на GPU нет (**0%**).

### Математическая основа (Base64url + CRC16-CCITT)

Для одного 32-байтного `id` аккаунта и workchain `0x00`:

- Mainnet теги: `UQ = 0x51`, `EQ = 0x11` (отличаются на `0x40`).
- Testnet теги: `0Q = 0xD1`, `kQ = 0x91` (отличаются на `0x40`).
- Поскольку CRC16-CCITT (`0x1021`) линеен над GF(2), переключение бита `0x40` в байте `b[0]` даёт **фиксированную XOR-маску `0x5dc5`** на 16-битном CRC (`b[34..35]`) и в mainnet, и в testnet.
- В 48-символьном адресе Base64url (6 бит на символ):
  - `addr[0]`: различается между формами.
  - **`addr[1..44]`**: **полностью идентичны** для обеих форм.
  - `addr[45]`: старшие 2 бита совпадают (`id[31]`), младшие 4 бита XOR `0x05`.
  - `addr[46]`: XOR `0x37`.
  - `addr[47]`: XOR `0x05`.

Следствия (при `MAXPLEN = 10`):
1. **Префиксы (`addr[2..11]`) всегда совпадают** в обеих формах → для prefix-only целей режим `both` даёт **1×**, а не 2×.
2. **Суффиксы (`addr[38..47]`) всегда затрагивают CRC** (даже длина 1 затрагивает `addr[47]` с маской `0x05`) → для литеральных суффиксов события `{совпал UQ}` и `{совпал EQ}` **не пересекаются** (ровно **2×**). Для символьных классов (`[...]`, `--ignore-case`) возможно перекрытие, которое считается точно.

---

## 2. Изменения в C-движке (`opencl/src/`)

### 2.1. Опции, CLI и хелперы (`options.h`, `options.c`, `addresses.h`, `addresses.c`, `main.c`)

- **`opencl/src/options.h`**:
  - Заменить `int bounceable;` на 3-состоянийное поле `int form;` с константами:
    ```c
    enum { FORM_UQ = 0, FORM_EQ = 1, FORM_BOTH = 2 };
    ```
    Значение `0` соответствует `FORM_UQ` (по умолчанию при zero-init), невозможные состояния исключены.
- **`opencl/src/addresses.h` / `addresses.c`**:
  - `friendly(id, bounceable, out)` оставить без изменений (кодирует один конкретный адрес).
  - Обновить `form_name()`:
    - Mainnet: `"UQ"`, `"EQ"`, `"UQ/EQ"`
    - Testnet: `"0Q"`, `"kQ"`, `"0Q/kQ"`
  - Добавить хелперы:
    - `const char *form_id(void)` → `"uq" | "eq" | "both"` (для `status.json`, `run.lock`, `--pattern-info`).
    - `const char *form_id_from_flags(uint32_t flags)` → `"uq" | "eq" | "both"`.
    - `const char *form_name_from_flags(uint32_t flags)` → `"UQ" | "EQ" | "UQ/EQ" | "0Q" | "kQ" | "0Q/kQ"`.
- **`opencl/src/main.c`**:
  - Парсер `--form`: принимать `"uq"`, `"eq"`, `"both"`; ошибка `tr("form: uq | eq | both", "форма: uq | eq | both")`.
  - Ветка `--resume`: сравнивать полную форму из `in.flags` (биты `0` и `2`) с `opt.form` при `opt.set_form` и восстанавливать `opt.form` из `in.flags`.
  - `cmd_checkpoint_info()` (text и `--json`): использовать `form_name_from_flags(in.flags)` и `form_id_from_flags(in.flags)`.
  - `cmd_pattern_info()`: использовать `form_id()`.
  - `print_banner()`: уже вызывает `form_name()`, дополнительно менять не требуется.
- **`opencl/src/options.c`**:
  - Обновить EN/RU справку для `--form` (указать `uq | eq | both` и пояснить, что `both` ищет в обеих формах).
- **`opencl/src/selftest.c`**:
  - Обновить сохранения/присваивания `opt.bounceable` на `opt.form` (`FORM_EQ`, `FORM_UQ`).

### 2.2. Горячий путь и обработка хитов (`pattern.h`, `pattern.c`, `hits.c`, `stats.c`)

- **`opencl/src/pattern.h` / `pattern.c`**:
  - Сохранить сигнатуру `targets_match_all(const char addr[49], uint8_t *matched)` без изменений.
  - Добавить `int targets_have_suffix(void)`:
    ```c
    return m_npat ? (m_suf_maxlen > 0) : 1;
    ```
    (если матчер ещё не собран, возвращаем `1`, чтобы не пропустить проверку суффиксов в юнит-тестах).
  - Сохранить `target_matches(const Target *t, const char addr[49])` без изменений; при необходимости добавить небольшой хелпер `target_matches_for_form(t, uq, eq, both)`.
- **`opencl/src/hits.c`**:
  - **`finish()`**:
    - `--dump`: без изменений (всегда пишет `uq`).
    - `opt.form != FORM_BOTH`: текущий путь без изменений (1× `friendly`, 1× `targets_match_all`, нулевой оверхед).
    - `opt.form == FORM_BOTH`:
      - Построить `friendly(id, 0, uq)` и вызвать `any = targets_match_all(uq, matched)`.
      - Если `targets_have_suffix()` истинно — построить `friendly(id, 1, eq)` и вызвать `any |= targets_match_all(eq, matched)` (объединение битов в `matched[]`).
      - Если `any` — вызвать `handle_hit(...)`.
    - Семантика для `--match or` и `--match and`:
      - Для `--match or`: если префикс совпал с `uq`, либо суффикс совпал с `eq`, `matched[i]` станет `1` — корректно.
      - Для `--match and`: поскольку префикс `addr[2..11]` идентичен для `uq` и `eq`, `(P && S(uq)) || (P && S(eq))` строго эквивалентно `target_matches(t, uq) || target_matches(t, eq)` — ложных кросс-совпадений нет.
  - **`handle_hit()`**:
    - Передавать оба адреса или вычислять оба после повторной деривации (сейчас `hits.c` уже вычисляет и `uq`, и `eq`).
    - Подсчёт `active[i]` и проверка повторной деривации `ok` проверяют `uq || eq` при `FORM_BOTH`.
    - `match_uq` / `match_eq` вычислять как OR по всем `active[i]` целям (если цель A совпала только с `UQ`, а цель B — только с `EQ`, итоговая строка формы — `UQ+EQ`).
    - Отображаемый адрес `shown`: если совпал только `eq` (`match_eq && !match_uq`), показывать `eq`; иначе `uq`.
    - **Файл хита (`write_hit_files`)**: оба адреса (`UQ` и `EQ`, либо `0Q` и `kQ`) там уже выводятся. **Только при `opt.form == FORM_BOTH`** добавить одну строку:
      - `matched form: UQ` | `EQ` | `UQ+EQ` (в testnet: `0Q` | `kQ` | `0Q+kQ`).
      - Для существующих запусков `uq`/`eq` формат файла хита остаётся байт-в-байт неизменным.
    - Один кандидат = один хит: `hits_found`, `targets[i].hits`, `verified`, `recent_hits` не дублируются, даже если совпали обе формы.
    - **Верификатор `w5addr`**: уже возвращает и `uq`, и `eq` в JSON; изменений в `verify-go/` не требуется.
    - **`status.json` (`recent_hits`)**: `StatusHit` уже хранит и `uq[49]`, и `eq[49]`.
- **`opencl/src/stats.c`**:
  - Вызывать `target_fills_pattern_locked()` по отдельности для `uq` и `eq` (битовая маска в `hits.c` не даёт вывести `UQ+EQ`, когда одна форма попала в уже заполненный вариант `--all-patterns`) и добавить `target_count_pattern_hits_locked_both()`, проверяющий каждый шаблон как:
    ```c
    pattern_matches(&p[k], uq) || (both && pattern_matches(&p[k], eq))
    ```
  - Гарантии:
    - Префиксный шаблон, совпавший и с `uq`, и с `eq`, засчитывается **один раз**.
    - Один суффиксный шаблон (например, `[A-Z]` или `--ignore-case`), совпавший с обеими формами, засчитывается **один раз**.
    - Два разных суффиксных шаблона, один из которых совпал с `uq`, а другой с `eq` на одном кандидате, засчитываются **оба по одному разу**.

### 2.3. Вероятность, ожидаемое число попыток и ETA (`opencl/src/pattern.c`)

- Выделить `double target_probability_ex(const Target *t, int both)`, а `target_probability(const Target *t)` вызывать с `opt.form == FORM_BOTH` (удобно тестировать в `--selftest-det` без мутации глобального `opt`).
- Для **префиксов**: `p_pre` без изменений (1×).
- Для **суффиксов** при `both == 1`: считать точное перекрытие `p_overlap` для каждого шаблона `p`:
  - `p_single = 1.0 / expected_pattern(p)`.
  - Начинать с `p_overlap = 1.0`.
  - Для каждой позиции `k` шаблона (`pos = 48 - p->len + k`):
    - Определить 6-битную маску CRC-разности:
      - `pos == 45`: `0x05` (младшие 4 бита)
      - `pos == 46`: `0x37`
      - `pos == 47`: `0x05`
      - `pos < 45`: `0x00`
    - Посчитать число допустимых символов `c_both` по **6-битной таблице индексов Base64url** (`ch_eq = B64[idx(ch) ^ mask]`, **не** сырой XOR по ASCII!).
    - Если `c_both == 0` → `p_overlap = 0.0`.
    - Иначе `p_overlap *= (double)c_both / 64.0`.
  - `p_pat_both = 2.0 * p_single - p_overlap`.
  - Суммировать по `t->suf[]` и ограничивать сверху `1.0` (защита от переполнения при нескольких пересекающихся шаблонах вроде `--suffix A,F`).
- Примеры:
  - `--prefix ATON --form both` → ровно 1×.
  - `--suffix HELLO --form both` → `p_overlap = 0`, ровно 2×.
  - `--suffix '[A-Za-z0-9_-]' --form both` → `p_overlap = 1.0`, ровно 1× (не 2×).
  - `--prefix A --suffix HELLO --form both` (`AND`) → ровно 2×.
  - `--prefix A --suffix HELLO --form both --match or` (`OR`) → `p_pre + p_suf_both - p_pre * p_suf_both`.

---

## 3. Формат checkpoint и совместимость (`checkpoint.h`, `checkpoint.c`)

Решение: **оставить `CHECKPOINT_VERSION = 1`** (обратная совместимость без миграции).

- **`cp->flags`**:
  - `bit 0` (`1`): `bounceable` (`EQ`/`kQ`)
  - `bit 1` (`2`): `testnet`
  - `bit 2` (`4`): **`both`** (`UQ/EQ` или `0Q/kQ`; при установленном `bit 2` бит `0` равен `0`)
- **Сериализация (`checkpoint_serialize`)**:
  - Если `cp->flags & 4`: писать `form = both  # uq | eq | both`.
  - Иначе: писать `bounceable = yes | no  # yes | no` (байт-в-байт как раньше).
- **Парсинг (`apply_key`)**:
  - Добавить `SEEN_FORM` в `seen_mask`.
  - Поддержать `form = uq | eq | both` (дубликаты запрещены; запрещён в секции `[target]`).
  - Если отсутствуют оба ключа (`bounceable` и `form`), сохраняется обратная совместимость с v1 — по умолчанию используется `uq` (`flags = 0`).
  - Отклонять файл, если указаны **одновременно** и `bounceable`, и `form`.
- **`--checkpoint-fix`**:
  - Ручная правка `form = both` (или замена `bounceable = no` на `form = both`) успешно проверяется и переподписывается.
  - Если вручную написать `form = uq` или `form = eq`, файл корректно загрузится с тем же `cp->flags` и нормализуется обратно к `bounceable = no|yes` при перезаписи.
- **`--checkpoint-merge`**:
  - Уже сравнивает `cps[i].flags != cps[0].flags`, поэтому:
    - `form = uq` и `bounceable = no` сливаются нормально.
    - `both` (`flags & 4`) автоматически **нельзя** слить с `uq` или `eq`.

---

## 4. `run.lock`, `status.json`, `--pattern-info`

Все три формата v1 уже используют строковое поле `"form"`. Замена тернарного выражения на `form_id()` автоматически включает `"both"` без смены версий схем:

- `opencl/src/runlock.c:132-133` → `"form":"both"`
- `opencl/src/status.c:262` → `"form":"both"`
- `opencl/src/main.c:432-433` (`--pattern-info`) → `"form":"both"` (+ точные `probability`, `expected`, `combined_expected`)

---

## 5. UI (`ui/internal/` и `ui/web/`)

### Go backend
Добавить общий хелпер `IsValidForm(f string) bool` (`"uq" | "eq" | "both"`) и использовать его в 5 точках проверки:
1. `ui/internal/search/args.go:198` (`BuildSearchArgs`)
2. `ui/internal/search/args.go:310` (`BuildPatternInfoArgs`)
3. `ui/internal/search/args.go:428` (`BuildBenchArgs`)
4. `ui/internal/config/settings.go:200` (`Settings.Validate` — `DefaultForm`)
5. `ui/internal/config/settings.go:238` (`Settings.Validate` — `BenchProfile.Form`)

Поведение `ProfileKey` в бенчмарках: оставить `Form` частью ключа без скрытого алиасинга (`uq`-профиль даёт честный fallback `"rough"` для `both`, пользователь может прогнать отдельный бенчмарк для `both`).

`ui/internal/search/status.go`, `ui/internal/httpapi/diag_api.go` и `ui/internal/qr/qr.go` не требуют структурных изменений.

### Web frontend
Соблюсти инварианты `ui/AGENTS.md` (zero layout shift, единый стиль segmented controls, EN/RU паритет, без `innerHTML`):
- **`ui/web/index.html`**:
  - В переключателях `fForm` (поиск) и `sForm` (настройки) добавить третью кнопку `data-val="both"` с подписью **`UQ/EQ`** (компактная, не зависит от языка, 0 px сдвига при смене EN/RU) и соответствующий `<option value="both">`.
  - Модальное окно QR (`qrFormSeg`) оставить `UQ | EQ` (QR кодирует один конкретный адрес).
- **`ui/web/app.js`**:
  - Добавить хелпер `formatFormLabel(form, net)` → `"UQ" | "EQ" | "UQ/EQ"` (и `"0Q/kQ"` на будущее при появлении testnet в UI).
  - Использовать его вместо `(form || "uq").toUpperCase()` в `updateRailSummary`, `refreshAllTargetPreviews`, `data-prefix-form-tag`, `fillAddressPreview`, `ckptMetaRow`, `renderJobDetail`, `renderProfilesTable` и заголовке address pill.
  - `jobCompatKey` уже включает `form.toLowerCase()` — слияние несовместимых задач блокируется автоматически.
- **`ui/web/i18n/en.json` и `ui/web/i18n/ru.json`**:
  - Обновить подсказки `info_mode_body`, `info_form_body`, `info_target_prefixes_body` (объяснить `UQ/EQ` и что для чистого префикса выгоды нет, а для суффикса шанс удваивается).

---

## 6. Документация и локализация (`en` / `ru`)

Обновить обе языковые версии вместе и проверить `python3 tools/check_i18n.py`:
- `opencl/README.md` / `opencl/README.ru.md` (корневые `README.md` / `README.ru.md` не перечисляют `--form`)
- `docs/architecture.md` / `docs/architecture.ru.md` (`cp->flags` bit2 и опциональный `form = both`)
- `docs/ui.md` / `docs/ui.ru.md` (если перечислены значения `form`)

---

## 7. План проверки и тестов

1. **`opencl/src/selftest.c` (`--selftest-det`, без GPU)**:
   - `form_name()` / `form_id()` для всех 6 комбинаций `(mainnet/testnet) × (uq/eq/both)`.
   - Проверка XOR-константы `0x5dc5` на реальных парах `friendly(id, 0, uq)` и `friendly(id, 1, eq)` (mainnet и testnet).
   - Сопоставление: `uq`-only, `eq`-only, обе формы, prefix-only, `--match and`, `--match or`.
   - `--all-patterns`: префикс не считается дважды; один перекрывающийся суффикс не считается дважды; два разных суффикса (один в `uq`, другой в `eq`) засчитываются оба.
   - Вероятности через `target_probability_ex()`: prefix-only = 1×; литеральный суффикс = 2×; `[A-Za-z0-9_-]` = 1.0; `AND`/`OR` комбинации.
   - Checkpoint: старый v1 `bounceable = yes|no`; новый `form = both` round-trip; `--resume` конфликт с `--form uq`/`eq`; `--checkpoint-fix` и нормализация `form = uq` → `bounceable = no`; `--checkpoint-merge` (два `both` OK, `both` + `uq`/`eq` ошибка); отказ при одновременных `bounceable` и `form`; отказ при `form` внутри `[target]`.
2. **Go-тесты UI**:
   - `ui/internal/search/args_test.go`, `ui/internal/config/config_test.go`, `ui/web/i18n_test.go`.
   - `go vet ./ui/...` и `go test -count=1 ./ui/...`.
   - `go build -o ui/gramvanity-ui.exe ./ui/cmd/gramvanity-ui`.
3. **Проверка документации**:
   - `python3 tools/check_i18n.py`.
4. **GPU-интеграция (`opencl/tests/test_det.sh`, при наличии GPU)**:
   - Ограниченный `--tries` запуск с `--mode tg-wallet --form both --suffix ...`, проверка `--pattern-info`, `status.json`, `run.lock`, `--checkpoint-info` (`--json` и text), `--resume` с и без конфликтующего `--form`.

---

## 8. Осознанно принятые компромиссы

1. **`form = both` вместо `bounceable = both`** (v1 сохранён): чище семантически и не меняет существующие `uq`/`eq` checkpoint-файлы; цена — ~6 строк кода для проверки взаимоисключаемости `bounceable` и `form`.
2. **Точное перекрытие на шаблон, без полного inclusion-exclusion между разными `--suffix` шаблонами**: соответствует текущей модели `target_probability()`, плюс clamp `<= 1.0`.
3. **Подпись `UQ/EQ` в segmented control UI**: компактнее, чем `"Both"`/`"Оба"`, и не сдвигает вёрстку при переключении языка.
4. **Без алиасинга `ProfileKey` в бенчмарке**: проще и честнее (fallback `"rough"`).
