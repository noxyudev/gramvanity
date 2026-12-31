// EN: control.h - the stop-control file reader (docs/ui.md section 5, PR 1 item 5 / Stage 5).
// EN: The module is dormant in this stage: control_init()/control_poll() are exported and tested
// EN: by selftest block 13, but nothing calls them from production code yet - the search-loop
// EN: wiring and the --control flag are Stage 8 (docs/ui.md section 10.1).
// EN: Contract (docs/ui.md section 5): the UI writes "stop" (one word, case-insensitive, at most
// EN: 64 bytes, newline-terminated) atomically (temporary file plus replace); C checks the file
// EN: at the start of each search-loop iteration (~4 Hz), C never creates or deletes the file.
// EN: The owner-approved interpretation of the documented "stat" is a type/size check by the
// EN: OPEN descriptor/handle (fstat on POSIX, GetFileInformationByHandleEx/GetFileSizeEx on
// EN: Windows); a path-stat before open would reintegrate a TOCTOU window and is rejected.
// RU: control.h - читатель файла остановки (docs/ui.md раздел 5, пункт 5 PR 1 / Stage 5).
// RU: На этом этапе модуль спящий: control_init()/control_poll() экспортированы и покрыты
// RU: блоком 13 selftest, но из производственного кода пока не вызываются - врезка в поисковый
// RU: цикл и флаг --control относятся к Stage 8 (docs/ui.md раздел 10.1).
// RU: Контракт (docs/ui.md раздел 5): UI пишет "stop" (одно слово, без учёта регистра, не более
// RU: 64 байт, с переводом строки в конце) атомарно (временный файл плюс замена); C проверяет
// RU: файл в начале каждой итерации поискового цикла (~4 Гц), C никогда не создаёт и не удаляет
// RU: файл. Утверждённая владельцем интерпретация документированного "stat" - проверка типа/
// RU: размера ПО ОТКРЫТОМУ дескриптору/хэндлу (fstat на POSIX,
// RU: GetFileInformationByHandleEx/GetFileSizeEx на Windows); path-stat перед open вернул бы
// RU: окно TOCTOU и отвергнут.
#ifndef SV_CONTROL_H
#define SV_CONTROL_H

// EN: The stop protocol caps the control file at 64 bytes (docs/ui.md section 5): the poll reads
// EN: exactly one chunk of at most CONTROL_READ_MAX bytes. More data means the token cannot be
// EN: verified against the file end and is treated as incomplete.
// RU: Протокол остановки ограничивает файл 64 байтами (docs/ui.md раздел 5): poll читает ровно
// RU: один кусок не более CONTROL_READ_MAX байт. Больше данных значит, что токен нельзя
// RU: сверить с концом файла, и он считается неполным.
enum {
    CONTROL_READ_MAX  = 64,
    CONTROL_CMD_NONE  = 0,
    CONTROL_CMD_STOP  = 1,
    CONTROL_CMD_POWER = 2
};

// EN: Configures the polling path. Every call first RESETS the previous configuration (the saved
// EN: path is cleared, the module is uninitialized), then validates the argument:
// EN:   NULL/empty          -> 0  (module stays uninitialized, no path);
// EN:   Windows: UNC, device namespace (\\.\\, \\\\?\\) prefixes and any path that does not
// EN:           normalize (GetFullPathNameA) to a local drive-letter path on a local drive
// EN:           (GetDriveTypeA: FIXED/REMOVABLE/CDROM/RAMDISK) -> -1 (fail-closed, V1 policy);
// EN:           GetDriveTypeA is called only here, never in control_poll();
// EN:   non-ASCII or >= 4096 bytes -> -1 (docs/ui.md section 7.1 / V1 policy, on both platforms);
// EN:   otherwise the resolved path is saved and 1 is returned.
// EN: After ANY return other than 1 a subsequent control_poll() returns 0 and never uses the
// EN: previous path. GetFullPathNameA is a pure string resolution (no I/O); it is NOT a proof
// EN: that intermediate path components are reparse-free (documented residual risk).
// EN: 1 = initialized, 0 = uninitialized (reset or empty argument), -1 = fail-closed rejection.
// RU: Настраивает путь опроса. Каждый вызов СНАЧАЛА СБРАСЫВАЕТ прежнюю конфигурацию (сохранённый
// RU: путь очищается, модуль неинициализирован), затем проверяет аргумент:
// RU:   NULL/пусто          -> 0  (модуль остаётся неинициализированным, пути нет);
// RU:   Windows: префиксы UNC и device-namespace (\\.\\, \\\\?\\) и любой путь, который не
// RU:           нормализуется (GetFullPathNameA) в локальный drive-letter путь на локальном
// RU:           диске (GetDriveTypeA: FIXED/REMOVABLE/CDROM/RAMDISK) -> -1 (fail-closed,
// RU:           политика V1); GetDriveTypeA вызывается только здесь, никогда в control_poll();
// RU:   не-ASCII или >= 4096 байт -> -1 (docs/ui.md раздел 7.1 / политика V1, на обеих
// RU:           платформах);
// RU:   иначе резолвнутый путь сохраняется и возвращается 1.
// RU: После ЛЮБОГО возврата, кроме 1, последующий control_poll() возвращает 0 и прежний путь
// RU: не использует. GetFullPathNameA - чистое строковое разрешение (без I/O); он НЕ доказывает
// RU: отсутствие промежуточных reparse-компонентов (документированный остаточный риск).
// RU: 1 = инициализирован, 0 = неинициализирован (сброс или пустой аргумент), -1 = отказ
// RU: fail-closed.
int control_init(const char *path);

// EN: One polling step (docs/ui.md section 5, step 2): opens the saved path, checks the type and
// EN: size BY THE OPEN descriptor/handle, performs exactly one read of at most CONTROL_READ_MAX
// EN: bytes and parses the first whitespace-delimited token. Returns 1 only for a complete
// EN: "stop" token (case-insensitive) that either ends at a separator inside the read data or at
// EN: the end of the file (bytes read == file size); 0 in every other case: module not
// EN: initialized, absent file, any open/type/read anomaly (silent, no blocking), an unknown
// EN: token, or a token cut by the 64-byte read while the file is longer (partial -> ignore and
// EN: re-read on the next iteration, docs/ui.md section 5). Never creates, deletes or writes
// EN: anything; never blocks; prints nothing.
// RU: Один шаг опроса (docs/ui.md раздел 5, шаг 2): открывает сохранённый путь, проверяет тип и
// RU: размер ПО ОТКРЫТОМУ дескриптору/хэндлу, делает ровно одно чтение не более CONTROL_READ_MAX
// RU: байт и разбирает первый токен до разделителя из пробельных символов. Возвращает 1 только
// RU: для полного токена "stop" (без учёта регистра), который либо заканчивается разделителем
// RU: внутри прочитанных данных, либо концом файла (прочитано == размер файла); во всех остальных
// RU: случаях 0: модуль неинициализирован, файл отсутствует, любая аномалия open/типа/чтения
// RU: (молча, без блокировки), неизвестный токен или токен, обрезанный чтением 64 байт при более
// RU: длинном файле (неполный -> игнор и перечитывание на следующей итерации, docs/ui.md
// RU: раздел 5). Никогда не создаёт, не удаляет и не пишет; не блокируется; ничего не печатает.
int control_poll(void);

// EN: Extended poll supporting both "stop" and live "power <1..100>" commands over the same
// EN: bounded handle-verified single-read channel. Returns CONTROL_CMD_STOP (1),
// EN: CONTROL_CMD_POWER (2, writing 1..100 to *out_power when non-NULL), or CONTROL_CMD_NONE (0).
// RU: Расширенный опрос, поддерживающий команды "stop" и живую "power <1..100>" по тому же
// RU: ограниченному каналу одного чтения по открытому дескриптору. Возвращает CONTROL_CMD_STOP (1),
// RU: CONTROL_CMD_POWER (2, записывая 1..100 в *out_power) или CONTROL_CMD_NONE (0).
int control_poll_cmd(int *out_power);

#endif
