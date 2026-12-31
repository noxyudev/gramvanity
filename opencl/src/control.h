// EN: control.h - the local control file reader (docs/ui.md section 5).
// EN: Supports "stop", live "power <1..100>", live "priority <below|normal|above|high>",
// EN: and live "reload <seq>" (reading a pre-registered --targets-file validated under V1 policy).
// RU: control.h - читатель локального файла управления (docs/ui.md раздел 5).
// RU: Поддерживает "stop", живые "power <1..100>", "priority <below|normal|above|high>"
// RU: и "reload <seq>" (чтение заранее зарегистрированного --targets-file по политике V1).
#ifndef SV_CONTROL_H
#define SV_CONTROL_H

#include <stddef.h>
#include <stdint.h>

enum {
    CONTROL_READ_MAX           = 64,
    CONTROL_TARGETS_MAX_BYTES  = 1048576, // EN: 1 MiB cap for live --targets-file | RU: лимит 1 МиБ для --targets-file
    CONTROL_CMD_NONE           = 0,
    CONTROL_CMD_STOP           = 1,
    CONTROL_CMD_POWER          = 2,
    CONTROL_CMD_PRIORITY       = 3,
    CONTROL_CMD_RELOAD_TARGETS = 4
};

typedef struct {
    int      kind;       // EN: CONTROL_CMD_* | RU: CONTROL_CMD_*
    int      power;      // EN: 1..100 for CONTROL_CMD_POWER | RU: 1..100 для CONTROL_CMD_POWER
    int      priority;   // EN: PRIO_* for CONTROL_CMD_PRIORITY | RU: PRIO_* для CONTROL_CMD_PRIORITY
    uint64_t reload_seq; // EN: >0 for CONTROL_CMD_RELOAD_TARGETS | RU: >0 для CONTROL_CMD_RELOAD_TARGETS
} ControlCmd;

int control_init(const char *path);

// EN: Registers the pre-validated local ASCII path for live target hot-reload (--targets-file).
// EN: Applies the exact same V1 fail-closed path policy as control_init() so the control file
// EN: itself never supplies arbitrary filesystem paths.
// RU: Регистрирует проверенный локальный ASCII-путь для горячей перезагрузки целей (--targets-file).
// RU: Применяет ту же fail-closed политику путей V1, что и control_init(), поэтому сам файл
// RU: управления никогда не передаёт произвольные пути файловой системы.
int control_targets_init(const char *path);

// EN: Opens the pre-registered --targets-file using handle/fd-verified regular-file checks
// EN: (O_NOFOLLOW / FILE_FLAG_OPEN_REPARSE_POINT) and reads at most max_bytes into a
// EN: NUL-terminated heap buffer. Returns 0 on success (caller frees *out_buf), -1 on failure.
// RU: Открывает заранее зарегистрированный --targets-file с проверками обычного файла по
// RU: дескриптору/хэндлу и читает не более max_bytes в буфер в куче с NUL. 0 при успехе, -1 при ошибке.
int control_targets_read(char **out_buf, size_t *out_len, size_t max_bytes,
                         char *err, size_t err_cap);

int control_poll(void);
int control_poll_cmd(int *out_power);
int control_poll_ex(ControlCmd *out);

#endif
