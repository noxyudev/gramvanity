# Единый инженерный план развития `gramvanity`: автономный выбор бэкенда, Multi-GPU + CPU и автоустановка зависимостей

> Согласованный инженерный план для разработчиков и AI-агентов (результат независимого анализа кодовой базы и архитектурного согласования).
> Базируется на фактическом состоянии репозитория (`opencl/src/`, `verify-go/`, `ui/`, `tools/`, `.github/workflows/`, `docs/architecture.md`, `docs/ui.md`, `AGENTS.md`, `opencl/AGENTS.md`, `ui/AGENTS.md`).

---

## 1. Охватываемые задачи и оптимальный порядок внедрения

План объединяет три направления развития проекта:
- **Пункт (2):** добавление нескольких GPU, в том числе поиск на процессоре (CPU);
- **Пункт (3):** автоустановка всех зависимостей;
- **Пункт (4):** автономный выбор наиболее подходящего бэкенда под систему.

**Оптимальный порядок реализации (минимум багов, переписываний и регрессий):**

```mermaid
flowchart TD
    S0["Этап 0: Фундамент и снятие скрытых блокеров<br/>PR 0.1 w5addr без MSYS2/fork · PR 0.2 ocl_loader (без -lOpenCL) · PR 0.3 фикс гонки F2"]
    S1["Этап 1 (Пункт 4): BAL, CPU SIMD, CUDA, изолированный probe и автовыбор на 1 устройстве<br/>PR 1.1 ComputeBackend + OpenCL · PR 1.2 Native CPU SIMD · PR 1.3 CUDA Driver API · PR 1.4 Probe + Dedup + Auto"]
    S2["Этап 2 (Пункт 2): Multi-GPU + CPU<br/>PR 2.1 --devices + multi-gpulock · PR 2.2 RangeScheduler + HostPool + teardown · PR 2.3 status/runlock + UI"]
    S3["Этап 3 (Пункт 3): Диагностика и автоустановка зависимостей<br/>PR 3.1 hwprobe + doctor · PR 3.2 install-deps + install-user · PR 3.3 setup-dev (мульти-дистро + SHA-256 + UI)"]
    S4["Этап 4 (опционально): Vulkan Compute<br/>PR 4.1 vk_dyn + backend_vulkan + SPIR-V · PR 4.2 OpenCL vs Vulkan выбор через UI BenchProfiles"]

    S0 --> S1
    S1 --> S2
    S2 --> S3
    S3 --> S4
```

### Почему именно такой порядок
1. **Сначала Этап 0 (скрытые блокеры, найденные в текущем коде):**
   - **Блокер A (`opencl/src/hits.c:156-204`):** на Windows `run_verifier()` запускает `verify-go/w5addr.exe` через `find_bash()` (MSYS2 `bash.exe`). На чистой Windows без MSYS2 все хиты помечаются `UNVERIFIED`. На Linux используется `popen()` (`/bin/sh` + `fork()`), что после появления CUDA (`cuInit`) приводит к UB/дедлокам.
   - **Блокер B (`opencl/Makefile`):** жёсткая линковка `-lOpenCL` убивает процесс до входа в `main()` при отсутствии `OpenCL.dll`/`libOpenCL.so.1` — не работают даже `--selftest-det`, `--pattern-info`, `--reveal` и CPU-поиск.
   - **Блокер C (`docs/architecture.md`, правило 10 — гонка F2):** незащищённая запись `det.next`/`det.s1_next` относительно `win_ctrl_handler` в многопоточном Multi-Device станет гарантированной порчей чекпоинта.
2. **Затем Пункт (4) на одном устройстве — до Пункта (2):**
   - Сейчас OpenCL завязан на глобальный синглтон `extern GpuState gpu;` (`opencl/src/gpu.h`) и глобальные `chunk_iters`/`iter_cost`/`last_iter_time`. Делать Multi-GPU поверх OpenCL, а потом переписывать его под `CUDA` и `CPU` — двойная работа и риск регрессий.
   - Поддержка процессора из пункта (2) архитектурно является **нативным C/SIMD бэкендом** внутри слоя абстракции (`ComputeBackend`), а не OpenCL CPU ICD (которого нет на ~95% пользовательских машин и который в разы медленнее нативного SIMD).
   - Закрытие абстракции, `CUDA`, `CPU`, дедупликации `PhysicalDevice` и кросс-бэкенд `gpulock` на **одном** устройстве позволяет полностью верифицировать их в простом однопоточном цикле, а к старту Multi-Device сразу иметь гетерогенные устройства (`CUDA`/`OpenCL`/`CPU`) для жёстких A/B тестов.
3. **Затем Пункт (2) Multi-GPU + CPU:** строится сразу поверх чистого `ComputeBackend` без повторной переделки `gpulock`, `DeviceInfo`, `BenchProfile` и UI.
4. **Затем Пункт (3) Автоустановка зависимостей:** после Этапов 0–2 матрица зависимостей становится минимальной (для запуска, `w5addr` и CPU — 0 зависимостей; для NVIDIA — только штатный драйвер; для AMD/Intel на Linux — только user-space ICD), а `--probe-backend` и `hwprobe` дают точную машинную диагностику.
5. **Этап 4 (Vulkan Compute — опциональное расширение):** вынесен за скобки основного релиза, чтобы ~1000+ строк Vulkan-обвязки и третье семейство ядер (GLSL/SPIR-V) не тормозили доставку Multi-GPU, CPU, CUDA и автоустановки, но все слоты (`BACKEND_VULKAN`, `uuid`/`pci`, `BenchProfile.Backend`) закладываются уже в Этапе 1.

---

## 2. Неприкосновенные инварианты архитектуры (обязательно для всех агентов)

Любой PR обязан соблюдать контракты `AGENTS.md`, `opencl/AGENTS.md`, `ui/AGENTS.md`, `docs/architecture.md`, `docs/ui.md`:

### 2.1. Ацикличный граф зависимостей C-модулей (`opencl/src/`)
Циклы запрещены. Устраняется существующая утечка (`gpulock.c` больше не включает `gpu.h` ради `<CL/cl.h>`):

```text
Слой 0 (листья):      sv.h, lockdbg.h, i18n, json, platform
Слой 1 (загрузчики):  ocl_loader, cuda_loader, hwprobe          (-> Слой 0)
                      [Этап 4: vk_loader]
Слой 2 (бэкенды):     backend.h (vtable), backend_opencl,
                      backend_cpu, backend_cuda                 (-> Слой 0-1, crypto)
                      [Этап 4: backend_vulkan]
Слой 3 (реестр/лок):  device (isolated probe + dedup + select),
                      gpulock (OS locks, keys, JSON list)       (-> Слой 0-2, sha256.h)
                      [НИКАКИХ контекстов GPU и файлов в data/!]
Слой 4 (состояние):   options, pattern, detsearch, stats,
                      worker_pool, scheduler                    (-> Слой 0, detsearch, stats)
Слой 5 (персистенц.): checkpoint, status, runlock, control, hits(-> Слой 0-4, addresses)
Слой 6 (конвейеры):   search, selftest                          (-> Слой 0-5)
Слой 7 (точка входа): main                                      (-> Слой 0-6)
```

### 2.2. Иерархия внутрипроцессных блокировок (`opencl/src/lockdbg.h`)
Расширяется ровно **одним** мьютексом `sched_lock` (`GV_LOCK_SCHED = 5`):

```text
finish_lock     -> checkpoint_lock -> stat_lock
hit_lock        -> stat_lock
sched_lock      -> stat_lock
status_lock     (автономный лист; никогда не пересекается с другими на обычных путях;
                 на fatal-hook допустим захват под любым локом, т.к. сам ничего не берёт)
```

- `stat_lock` — строго самый внутренний лист: только чтение/запись скаляров и `memcpy` структур без указателей (никакого I/O, `fprintf`, `malloc`/`realloc`, `checkpoint_save()`).
- `det.next` и `det.s1_next` всегда читаются и пишутся под `stat_lock` (полностью закрывает гонку **F2**).
- `sched_lock` никогда не держится во время GPU/CPU вычислений, I/O, `checkpoint_save()` или `handle_hit()`.
- `finish_lock` никогда не берёт `sched_lock` (на штатном выходе воркеры остановлены и сджойнены **до** входа в `finish_lock`).
- Все внешние OS-локи (`data/locks/gpu-<32hex>.lock`) вне `GV_LOCK_DEBUG`, берутся до создания `job_dir`, никогда не наследуются дочерними процессами (`HANDLE_FLAG_INHERIT=0` / `O_CLOEXEC`), файлы никогда не удаляются.

### 2.3. Инварианты форматов, владения и безопасности
- **Владение `config/`:** `config/` принадлежит **только Go UI** (`docs/ui.md` 1.1). C-бинарник остаётся stateless по отношению к `config/` — не создаёт никакого `backend-cache.json` на диске; `--list-devices` и `--probe-env` обязаны работать в read-only директории без создания каких-либо файлов.
- **11-шаговая граница старта (`docs/ui.md` 1.3):** ошибки CLI, `--list-devices`, `--probe-backend`, `--probe-env` и отказ `gpulock_acquire*()` завершаются до создания `job_dir`, `run.lock`, `status.json`, чекпоинта и GPU-контекстов.
- **Форматы:** `gramvanity-checkpoint` **v1** не меняется (100% совместимость single ↔ multi); `status.json` v1, `run.lock` v1, `--list-devices --json` v1 расширяются **только аддитивно**.
- **Безопасность:** фразы и `searchKey` никогда не попадают в логи, `status.json`, `run.lock`, `--probe-*`, `DoctorReport`. Стартовый `self_test()` обязателен на **каждом** активном устройстве. Все пути C на Windows — строго ASCII (`gpulock_path_ascii`).
- **Локализация и UI:** EN/RU паритет через `tr()` (`tools/check_tr.py`) и пары `.md`/`.ru.md` (`tools/check_i18n.py`); `w5addr` остаётся на английском; правки `ui/web/` соблюдают `ui/AGENTS.md` (strict CSP, без `innerHTML`, OLED-палитра, zero layout shift, `impeccable detect` = `[]`, `TestI18nKeyAndPlaceholderParity`).

---

## 3. Детальный план по этапам и PR

---

### ЭТАП 0. Фундамент и снятие скрытых блокеров

#### PR 0.1 — Прямой запуск `w5addr` без MSYS2 `bash.exe`, `fork()` и `verify-*.tmp`
- **Проблема в текущем коде:**
  - `opencl/src/hits.c:156-204` (`run_verifier`) на Windows вызывает `find_bash()` (MSYS2 `bash.exe`), из-за чего на чистой Windows без MSYS2 верификация не работает.
  - На Linux используется `popen()`, порождающий `/bin/sh` через `fork()` (опасно после `cuInit(0)` в CUDA!).
  - Создание `<root>/results/verify-<pid>.tmp` порождает пустую папку `results/` даже когда UI кладёт задания в `data/jobs/`.
- **Изменения (`opencl/src/hits.c`, `platform.c/h`):**
  - Вынести переносимый хелпер запуска дочернего процесса с stdin/stdout pipe (пригодится также для `--probe-backend` в PR 1.4!):
    - **Windows:** `CreateProcessA(exe_path, cmdline, ...)` напрямую (без `bash.exe` и `cmd.exe`), с `STARTUPINFOEXA` + `EXTENDED_STARTUPINFO_PRESENT` + `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`, где `bInheritHandles = TRUE`, а в список наследования переданы ровно 3 уникальных хэндла (`in_rd`, `out_wr`, `nul_h`) с `HANDLE_FLAG_INHERIT` (двойная гарантия, что ни один GPU-lock хэндл не утечёт). Удалить `find_bash()` и `is_wsl_bash()`.
    - **Linux:** `posix_spawn()` с `posix_spawn_file_actions_t` (безопасно при активном CUDA-контексте; `O_CLOEXEC` на всех лишних fd), без `/bin/sh` и `fork()`.
  - Протокол обмена с `w5addr`: записать одну JSON-строку (~300 байт < `PIPE_BUF`) в `stdin` → закрыть `stdin` (EOF) → **в цикле до EOF** (с лимитом буфера 4 КБ, а не одним вызовом `ReadFile`/`read`!) прочитать JSON-ответ из `stdout` pipe → дождаться завершения процесса. Удалить создание `results/verify-<pid>.tmp`.
  - Синхронно обновить описание побочного файла `verify-*.tmp` в `docs/ui.md` / `docs/ui.ru.md` (раздел 2).
- **Приёмка:**
  - `gramvanity.exe` верифицирует хиты через `w5addr.exe` в чистом PowerShell/`cmd.exe` с очищенным `PATH` (без `C:\msys64\usr\bin` и `bash.exe`).
  - `test_det.sh` (T2/T2c/T14 — ненаследование GPU-lock) проходит на 100%.

#### PR 0.2 — Динамическая загрузка OpenCL (`ocl_loader.c/h`) и удаление `-lOpenCL`
- **Проблема:** `opencl/Makefile` статически импортирует `OpenCL.dll`/`libOpenCL.so.1`; без ICD бинарник не стартует даже в CPU-only режимах (`--selftest-det`, `--pattern-info`, `--reveal`).
- **Изменения:**
  - В `platform.h`/`platform.c`: добавить тонкий кросс-платформенный `dynlib_open`/`dynlib_sym`/`dynlib_close` (`LoadLibraryA`/`GetProcAddress` на Windows; `dlopen`/`dlsym`/`dlclose` на Linux).
  - Новые файлы `opencl/src/ocl_loader.h`, `opencl/src/ocl_loader.c`:
    - Структура `ClApi g_cl` с указателями ровно на ~20 используемых функций OpenCL 1.2 (`clGetPlatformIDs`, `clGetDeviceIDs`, `clGetDeviceInfo`, `clCreateContext`, `clReleaseContext`, `clCreateCommandQueue`, `clReleaseCommandQueue`, `clCreateProgramWithSource`, `clBuildProgram`, `clGetProgramBuildInfo`, `clReleaseProgram`, `clCreateKernel`, `clReleaseKernel`, `clGetKernelWorkGroupInfo`, `clCreateBuffer`, `clReleaseMemObject`, `clEnqueueWriteBuffer`, `clEnqueueReadBuffer`, `clEnqueueReadBufferRect`, `clSetKernelArg`, `clEnqueueNDRangeKernel`, `clFlush`, `clWaitForEvents`, `clGetEventProfilingInfo`, `clReleaseEvent`). Не переопределять глобальные имена `cl*`, чтобы не конфликтовать с `<CL/cl.h>`.
    - Порядок поиска: Windows — `OpenCL.dll`; Linux — `libOpenCL.so.1`, затем `libOpenCL.so`.
    - Обязательная проверка, что **все** требуемые символы не `NULL` (защита от старых/сломанных `OpenCL.dll` < 1.2 без `clEnqueueReadBufferRect`); при неполном наборе — `dynlib_close()` и ясная причина ошибки.
  - `opencl/Makefile`: убрать `-lOpenCL` из `LIBS` (на Linux добавить `-ldl`).
  - `gpulock.c`: убрать `#include "gpu.h"`, использовать `ocl_loader.h`; если `!ocl_load(...)`, `gpu_enumerate()` чисто возвращает `0`.
- **Приёмка:**
  - `ldd opencl/gramvanity` (Linux) / `objdump -p opencl/gramvanity.exe` (Windows) — нет зависимости от `libOpenCL.so.1` / `OpenCL.dll`.
  - В окружении без OpenCL ICD работают `--selftest-det`, `--pattern-info`, `--reveal`, `--list-devices --json` (возвращает `{"v":1,"devices":[]}`).
  - На машине с GPU: `test_det.sh` проходит на 100%.

#### PR 0.3 — Закрытие гонки F2 (`det.next` / `det.s1_next` под `stat_lock`)
- **Проблема:** `docs/architecture.md` правило 10 фиксирует гонку чтения `det.next`/`det.s1_next` в `checkpoint.c:capture_view()` из `win_ctrl_handler` при записи без лока в главном потоке.
- **Изменения:**
  - Все чтения и записи `det.next`, `det.s1_next` (`det_commit`, `det_commit_s1`, `ton_step`, `hits.c:write_stop_file`) обернуть в короткую секцию `stat_lock`.
  - В `det_commit` / `det_commit_s1`: обновить курсор и скопировать `det.last_save` под `stat_lock`, **освободить `stat_lock`**, и только после этого проверять интервал и вызывать `checkpoint_save()`.
  - Обновить правило 10 в `docs/architecture.md` и `docs/architecture.ru.md`.
- **Приёмка:** `make -C opencl DEBUG_LOCKS=1`, `--selftest-det`, `test_det.sh`, `check_i18n.py`.

---

### ЭТАП 1 (Пункт 4). Слой абстракции бэкендов (BAL), нативный CPU, CUDA, изолированный probe и автономный выбор (на 1 устройстве)

#### PR 1.1 — Интерфейс `ComputeBackend` (`backend.h`) + рефакторинг OpenCL без глобального `gpu`
- **Контракт (`opencl/src/backend.h`):**
  ```c
  typedef enum {
      BACKEND_NONE   = 0,
      BACKEND_CUDA   = 1,
      BACKEND_OPENCL = 2,
      BACKEND_CPU    = 3,
      BACKEND_VULKAN = 4  // зарезервировано для Этапа 4
  } BackendKind;

  typedef enum {
      DEV_TYPE_DGPU = 0,
      DEV_TYPE_IGPU = 1,
      DEV_TYPE_CPU  = 2
  } DeviceKind;

  typedef enum {
      SALT_KIND_MNEMONIC    = 0,
      SALT_KIND_TON_VERSION = 1,
      SALT_KIND_TON_DEFAULT = 2
  } SaltKind;

  typedef struct {
      BackendKind backend;
      DeviceKind  kind;
      uint32_t    vendor_id;         // 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel, 0 CPU
      uint64_t    global_mem;
      uint32_t    compute_units;     // SM / CU / логические ядра
      int         has_uuid;
      uint8_t     uuid[16];
      int         has_pci;
      uint32_t    pci_domain, pci_bus, pci_device, pci_function;
      int         backend_ordinal;
      char        name[256];
      char        runtime_ver[128];  // "CUDA 12.6", "OpenCL 3.0", "CPU AVX2 (16 threads)"
      char        driver_ver[128];
      void       *native_handle;
      int         flags;             // bit0: integrated/unified_mem, bit1: low_cu_warn
  } BackendDeviceDesc;

  typedef struct ComputeContext ComputeContext;
  typedef struct ComputeJob     ComputeJob;

  typedef struct {
      BackendKind kind;
      const char *name; // "cuda", "opencl", "cpu", "vulkan"
      int  (*probe)(char *diag, size_t diag_cap);
      int  (*enumerate)(BackendDeviceDesc *out, int max);
      ComputeContext *(*ctx_create)(const BackendDeviceDesc *dev, int compute_threads,
                                    char *err, size_t err_cap);
      void (*ctx_destroy)(ComputeContext *ctx);
      int  (*job_submit)(ComputeContext *ctx, ComputeJob **out_job,
                         const uint64_t *keys, uint32_t n, SaltKind salt,
                         uint32_t iters, int slip10, uint32_t out_words,
                         uint64_t *host_out, uint8_t *host_pub);
      int  (*job_wait)(ComputeContext *ctx, ComputeJob *job, double *iter_time_out);
      void (*job_release)(ComputeContext *ctx, ComputeJob *job);
      int  (*selftest_edpub)(ComputeContext *ctx, const uint64_t seed_words[4], uint8_t pub_out[32]);
      void (*tune_chunk)(ComputeContext *ctx, uint32_t iters, uint32_t n, double loop_time);
      void (*get_tuning)(const ComputeContext *ctx, uint32_t *chunk_iters, double *iter_cost, double *last_iter_time);
      void (*set_chunk_iters)(ComputeContext *ctx, uint32_t chunk_iters); // для self_test() (chunk=700)
      void (*batch_bounds)(const ComputeContext *ctx, int mode, uint32_t *init_n, uint32_t *max_n);
  } ComputeBackend;
  ```
- **Рефакторинг:**
  - `opencl/src/backend_opencl.c`: перенести код из `gpu.c`, переместив `GpuState`, `chunk_iters`, `iter_cost`, `last_iter_time` внутрь `OclContext` (ноль глобальных переменных на устройство!). Реализовать `ctx_destroy()` с полным освобождением `cl_mem`/`cl_kernel`/`cl_program`/`cl_command_queue`/`cl_context`.
  - Заменить сырой `cl_mem salt` на `SaltKind` в `search.c`, `selftest.c`, `main.c` — полностью убрать `<CL/cl.h>` из верхних слоёв.
  - `selftest.c:self_test(ComputeContext *ctx)` работает через `ComputeBackend` vtable — тем самым автоматически верифицирует каждый будущий бэкенд (CPU, CUDA, Vulkan) против всех криптографических векторов (PBKDF2 >128B, chunk=700, SLIP-10, RFC 8032 Ed25519, TON stage 1 & stage 2).
  - `status.c` и `hits.c` получают описание устройства через `status_set_device_info(...)` вместо глобального `gpu`.
- **Приёмка:** `--selftest-det`, полный `test_det.sh`, A/B бенчмарк OpenCL (отклонение ≤ 1%).

#### PR 1.2 — Нативный CPU-бэкенд (`backend_cpu.c` + SIMD SHA-512)
- **Архитектура:**
  - Новые файлы: `opencl/src/backend_cpu.c`, `opencl/src/sha512_simd.h`, `opencl/src/sha512_simd.c`.
  - Вход `job_submit` принимает ровно те же `keys[n * 16]` (128-байтные блоки из `key_block()`) и `SaltKind`, что и GPU-ядра.
  - **Оптимизация PBKDF2-HMAC-SHA512:**
    - Предвычисление `ist[8]` / `ost[8]` (экономит 2 сжатия SHA-512 на каждую итерацию — ~2× ускорение относительно скалярного `crypto_sha512_hmac_init`).
    - Multi-buffer SIMD SHA-512 с **runtime-диспетчеризацией**:
      - `x86_64` AVX-512F (8 кандидатов параллельно, 1-инструкционный поворот `vprorq`);
      - `x86_64` AVX2 (4 кандидата параллельно);
      - `arm64` NEON (2 кандидата параллельно);
      - Скалярный C fallback с предвычисленными `ist/ost`.
    - **Защита от `SIGILL` на старых CPU и VM:**
      - Никаких глобальных `-mavx2` / `-mavx512f` в `opencl/Makefile`! Использовать точечные `__attribute__((target("avx2")))` и `__attribute__((target("avx512f")))` (совместимо с однокомандным `Makefile`).
      - В runtime-детекте x86_64 обязательно проверять **и** `CPUID(1).ECX[27]` (`OSXSAVE`), **и** `XGETBV(0)`: для AVX2 — `(xcr0 & 0x6) == 0x6`, для AVX-512F — `(xcr0 & 0xE6) == 0xE6` (в дополнение к битам `CPUID(7,0).EBX`).
  - **Отзывчивость на CPU:**
    - `batch_bounds()` возвращает для CPU `init_n = 256..512`, `max_n = 8192` (вместо GPU `16384..1048576`), подстраивая батч под ~0.4–1.0 с, чтобы `Ctrl+C`, `--control`, `--power` и `status.json` не «подвисали».
    - Проверка флага отмены между чанками итераций (критично для `ton-24` с 100 000 итераций).
- **Приёмка:**
  - Новый блок в `--selftest-det`: побитовая сверка всех доступных на машине SIMD-путей (AVX-512/AVX2/NEON/scalar) против эталонного Monocypher (`cpu_pbkdf2`) на ключах длиной 40..200 байт и всех 3 солях.
  - В CI (Linux + Windows без GPU): `./opencl/gramvanity --backend cpu --mode tg-wallet --tries 2048 --suffix '[0-9A-Za-z_-]' --count 1 --verify` → верифицированный хит, совпадающий с `--derive`/`--reveal`.

#### PR 1.3 — CUDA Driver API бэкенд (`cuda_loader.c`, `backend_cuda.c`, `cuda/*.cu`, `embedded_cuda.h`)
- **Нулевые внешние зависимости:**
  - `opencl/src/cuda_loader.h/.c`: динамическая загрузка `nvcuda.dll` (Windows) / `libcuda.so.1` (Linux) и ~20 функций Driver API (с аккуратным фоллбэком `_v2` → базовое имя для `cuMemAlloc`, `cuDeviceTotalMem`, `cuDeviceGetUuid` и проверкой `cuDriverGetVersion`).
  - Ядра `opencl/cuda/kernel.cu` и `opencl/cuda/ed25519_gpu.cu` компилируются в универсальный PTX (`nvcc -ptx -arch=compute_52` с PTX ISA 7.x для совместимости со старыми и новыми драйверами NVIDIA от Maxwell до RTX 50xx; локальная сборка с CUDA Toolkit 13.0 временно целится в `compute_75` / PTX 9.0, поэтому требует драйвер CUDA ≥ 13.0 — при необходимости перегенерируется с CUDA 11.x/12.x) и встраиваются в закоммиченный `opencl/embedded_cuda.h` (обновляется целью `make -C opencl embed-cuda`). **Обычная сборка `make -C opencl` НЕ требует `nvcc`/CUDA SDK!**
  - Оптимизации ядер: `__funnelshift_r` для 64-битных ротаций, `__launch_bounds__` для контроля регистрового давления SHA-512, `__constant__` память под соли и `mkey`.
  - **Многопоточность и TDR:** каждый `CudaContext` хранит свой `CUcontext` и вызывает `cuCtxSetCurrent(ctx->cu_ctx)` в `job_submit`/`job_wait`/`ctx_destroy` (готово к Multi-GPU); PBKDF2 режется на чанки `chunk_iters` (~0.25 с) с профилированием `cuEventElapsedTime`.
- **Приёмка:** на NVIDIA GPU — `self_test()` pass, полный `test_det.sh` под `--backend cuda`, A/B замер `--bench 60` против OpenCL; на машинах без NVIDIA — `cuda_loader` чисто возвращает `0`.

#### PR 1.4 — Изолированный `--probe-backend`, дедупликация устройств, единый `gpulock` и `--backend auto`
- **1. Изолированный от крашей драйверов `--probe-backend <name> --json`:**
  - **Проблема:** битые OpenCL ICD часто падают с `0xC0000005`/`SIGSEGV` или виснут прямо в `clGetPlatformIDs()`.
  - **Решение:**
    - Новый служебный режим `gramvanity --probe-backend <cuda|opencl|cpu> --json` (строго in-process, проверяет **ровно один** бэкенд, никогда не порождает дочерних процессов, не берёт `gpulock`, не создаёт файлы).
    - На Windows в ветке `--probe-backend` первой строкой вызывается `SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX)` + `SetUnhandledExceptionFilter` с немедленным `_exit(127)` — чтобы упавший OpenCL ICD не вешал модальное окно Windows Error Reporting!
    - `device_enumerate_all()` запускает дочерние `--probe-backend cuda --json` и `--probe-backend opencl --json` **параллельно** (через общий spawn-хелпер из PR 0.1 с таймаутом 5 с), а `cpu` опрашивает локально за < 1 мс. Суммарный оверхед: ~40–80 мс (Windows) / ~15–30 мс (Linux).
    - Если дочерний процесс упал или повис → родитель фиксирует `probes.<name> = {available: false, crashed: true, error: "..."}` и спокойно продолжает с оставшимися бэкендами.
    - При реальном запуске родитель делает `dlopen`/`LoadLibrary` **только** для бэкенда, прошедшего дочерний probe. При явном `--backend opencl` на сломанном ICD пользователь получает чёткую ошибку `gpu_error: OpenCL ICD crashed during probe` вместо молчаливого вылета.
- **2. Дедупликация физических устройств (`opencl/src/device.h`, `device.c`) и единый `gpulock`:**
  - Единый физический `device_key` (строго **без имени бэкенда**, совместим с `docs/ui.md` 1.2):
    1. `uuid:<32 lower-hex>` (`cuDeviceGetUuid` / `CL_DEVICE_UUID_KHR`);
    2. `pci:<domain4>:<bus2>:<dev2>.<fn1>` (`CU_DEVICE_ATTRIBUTE_PCI_*` / `CL_DEVICE_PCI_BUS_INFO_KHR` + vendor-расширения `cl_nv_device_attribute_query` для NVIDIA и `cl_amd_device_attribute_query` / `CL_DEVICE_TOPOLOGY_AMD` для AMD);
    3. `cpu:host` (для нативного CPU);
    4. `fallback:<vendor_id>:<global_mem>:<index>:<name>`.
  - Устройства с совпадающим `uuid` или `pci` объединяются в один `PhysicalDevice` с массивом `backends[4]`.
  - **Сортировка:** `dGPU (по убыванию score: CUDA/OpenCL, CU, global_mem, pci/uuid) -> iGPU -> CPU`. Индекс `0` всегда указывает на самую быструю карту (или CPU, если GPU нет). OpenCL CPU ICD отфильтровывается, чтобы не дублировать нативный `cpu`.
  - Классификация iGPU vs dGPU: `CL_DEVICE_HOST_UNIFIED_MEMORY` + `vendor_id` + `CU <= 2` (предупреждение `low_cu_igpu` для карт вроде `gfx1036`).
- **3. Политика автономного выбора (`--backend auto|cuda|opencl|cpu`, по умолчанию `auto`):**
  - Статический приоритет для каждого `PhysicalDevice` (stateless, 0 мс, без файлов в `config/`):
    - NVIDIA: `cuda` > `opencl`;
    - AMD / Intel: `opencl` (на Этапе 4: сравнение с `vulkan`);
    - Host CPU: `cpu`.
  - **Безопасный runtime-фоллбэк в `--backend auto`:** если на шаге 10 (`ctx_create` / сборка ядра / `self_test()`) приоритетный бэкенд (например `cuda`) упал, а у той же физической карты есть альтернативный (`opencl`): уничтожается контекст, логируется предупреждение (EN/RU), выполняется попытка на `opencl` с **полным** `self_test()`, при сохранении того же `gpulock`.
  - **Жёсткие запреты:**
    - При явном `--backend <name>` — никакого фоллбэка (fail-closed).
    - При занятом `gpulock` (busy) — никакого фоллбэка (fail-closed, exit 1 без создания артефактов).
    - При провале `self_test()` на всех бэкендах устройства — никакого обхода проверки и никаких тихих прыжков на другое устройство.
- **4. Аддитивное расширение контрактов v1 + Go UI:**
  - `--list-devices --json` (`v: 1`): сохраняет все старые поля, добавляет `type`, `backend`, `backends[]`, `vendor_id`, `global_mem`, `recommended_score`, `warning`, и верхнеуровневый объект `probes`.
  - `status.json` (`v: 1`) и `run.lock` (`v: 1`): добавляют `"backend"` и `"runtime"`.
  - Go UI (`ui/internal/config/settings.go`, `search/args.go`, `search/status.go`, `ui/web/`):
    - Добавить `Backend string` в `BenchProfile` и `ProfileKey()` (старые профили с пустым `Backend` трактуются как `"opencl"`), чтобы замеры CUDA и OpenCL на одной карте не смешивались!
    - Добавить `SearchSpec.Backend`, селектор бэкенда (`Auto`/`CUDA`/`OpenCL`/`CPU`) с `(i)` подсказкой и бейджи бэкенда на карточках устройств.
- **Приёмка:**
  - Unit-тесты дедупликации (UUID, PCI, vendor-расширения, сортировка) и имитации краша `--probe-backend` в `--selftest-det`.
  - Кросс-бэкенд тест в `test_det.sh`: процесс 1 на `--backend cuda --device 0`, процесс 2 на `--backend opencl --device 0` → процесс 2 получает `busy` и выходит с кодом 1 без создания `job_dir`.
  - `go test -race -count=1 ./ui/...`, `TestI18nKeyAndPlaceholderParity`, `impeccable detect` = `[]`.

---

### ЭТАП 2 (Пункт 2). Multi-GPU + CPU (гетерогенный параллельный поиск)

#### PR 2.1 — CLI `--devices`, подготовительные фиксы после PR 1.4 и атомарный мульти-лок
- **Подготовительные фиксы (выявлены независимым архитектурным аудитом после PR 1.4):**
  - Заменить устаревшие проверки `'no OpenCL GPU found'` в `tools/install-user.ps1`, `tools/install-user.sh`, `tools/setup-dev-linux.sh`, `tools/bench-baseline.sh` на парсинг `--list-devices --json` (сейчас `main.c` печатает `"no compute device found"` и всегда показывает `Host CPU`, из-за чего скрипты ложно рапортуют `GPU: ready`); обновить regex `OpenCL device\(s\)` в `ui/web/app.js` и имя проверки `opencl_devices` в `ui/internal/diag/doctor.go`.
  - Выводить `driver_ver` в `device_list_json()` (`opencl/src/device.c`), чтобы смена драйвера инвалидировала `BenchProfile.Driver`.
  - Пробрасывать остановку через `control`-файл (`g_ctrl_stop`) в `backend_cpu.c` наряду с `g_stop` (критично для длинных `ton-24` CPU-батчей).
  - Не хардкодить `d->pci_function = 0;` в `backend_cuda.c` там, где функция может отличаться от 0.
  - В `--backend auto` при отсутствии явного `--device`/`--devices` поддержать кросс-устройственный fallback на следующую карту / CPU (с явным логом причины и опцией `--no-cpu-fallback`), а также ранжировать `low_cu_igpu` ниже сильного AVX2/AVX-512F CPU.
- **CLI (`opencl/src/options.h`, `main.c`):**
  - `--device N` сохранён без изменений для обратной совместимости.
  - Новая опция `--devices SPEC` (взаимоисключающая с `--device` → `usage_error`):
    - `--devices 0,1` — явный список индексов;
    - `--devices 0,cpu` — GPU 0 + нативный CPU;
    - `--devices all-dgpu` — все дискретные GPU (без слабых iGPU типа `gfx1036` и без CPU);
    - `--devices all-gpu` — все GPU (dGPU + iGPU);
    - `--devices all` — все GPU + CPU.
  - Новая опция `--cpu-threads N` (по умолчанию `0` = авторасчёт бюджета).
  - Дубликаты индексов или одинаковые `device_key` отклоняются в `validate_args()`/`device_select()` до захвата локов.
- **Атомарный `gpulock_acquire_many()` (`opencl/src/gpulock.h/.c`):**
  - Сортирует выбранные устройства лексикографически по `device_key` (исключает deadlock между конкурирующими процессами `[0,1]` vs `[1,0]`).
  - Захватывает локи по очереди; при любой ошибке немедленно вызывает `gpulock_release()` для всех уже взятых и возвращает `-1` → exit 1 **до** создания `job_dir`/`run.lock`/`status.json`.
- **Приёмка:** unit-тесты отката мульти-лока в `--selftest-det`; двухпроцессный тест в `test_det.sh` (`cpu` занят → `--devices 0,cpu` падает с кодом 1 и оставляет GPU 0 свободным).

#### PR 2.2 — `RangeScheduler`, постоянный `HostPool`, многопоточный движок и безопасный teardown
- **1. Потокобезопасный планировщик (`opencl/src/scheduler.h/.c`, мьютекс `GV_LOCK_SCHED`):**
  - Кольцевой буфер активных/завершённых спанов `InFlightSpan { uint64_t base; uint32_t count; int completed; }` отсортирован по `base`.
  - При завершении спана воркер отмечает `completed = 1` под `sched_lock`; пока голова кольца `completed == 1`, сдвигается водяной знак (`det.next` / `det.s1_next` обновляется под `sched_lock -> stat_lock`).
  - **Гетерогенная балансировка:** каждый воркер адаптирует `batch_n` под **равную длительность батча ~0.5–1.5 с** (dGPU `16k..1M`, iGPU `2k..64k`, CPU `256..8k`). Дополнительно действует `max_lag` / лимит буфера `cap = 256` (backpressure через condvar), чтобы зависшее устройство не вызвало OOM.
  - **Полная совместимость `checkpoint` v1:** `det.next` и `det.s1_next` всегда монотонные и без дыр; чекпоинт, начатый на 3 GPU + CPU, свободно возобновляется на 1 GPU и обратно.
  - **`ton-24` в Multi-Device:**
    - Каждый `s1_span` прикрепляет свой локальный массив выживших `TonCand*`; слияние в глобальный FIFO `survivors[]` и сдвиг `det.s1_next` происходят **строго при сдвиге головы `s1_spans`** (сохраняется точный порядок индексов для `backfill` на `--resume`!).
    - Пачки Stage 2 (100 000 итераций) выдаются преимущественно GPU-воркерам (если есть хотя бы один GPU, CPU не берёт тяжёлые Stage-2 пачки); завершение Stage-2 спана сдвигает `det.next` строго по порядку.
- **2. Постоянный пул CPU-потоков `HostPool` (`opencl/src/worker_pool.h/.c`) и бюджет ядер:**
  - Заменяет пересоздание OS-потоков на каждый батч в `platform.c:parallel()`.
  - При совместной работе `N_gpu` видеокарт + CPU (`total = opt.threads`):
    - GPU-фидерам (`bip_prep`/`bip_post`/`ton_prep`/`ton_post`) резервируется `feeder_threads = clamp(N_gpu * 2, 2, max(2, total / 2))` потоков обычного приоритета (чтобы GPU не голодали!).
    - `backend_cpu` получает `opt.cpu_threads > 0 ? opt.cpu_threads : max(1, total - feeder_threads)` потоков с **пониженным приоритетом ОС** (`THREAD_PRIORITY_BELOW_NORMAL` / `nice`).
- **3. Потокобезопасность `opt.dump` и единый teardown-барьер (КРИТИЧНО!):**
  - В `hits.c`: перенести запись `fprintf(dump_fp, ...)` из-под `stat_lock` под `hit_lock` (обновляя счётчик `dumped` внутри `hit_lock -> stat_lock`) — закрывает нарушение правила 2 `docs/architecture.md` и защищает `dump_fp` при параллельных воркерах.
  - **Единый барьер `workers_stop_and_join()`:** в текущем `main.c:1330,1345` `--dump` и `--bench` делают `fclose(dump_fp); exit(0);` напрямую. В Multi-Device **все** пути выхода (`--dump`, `--bench`, `--stop-after`, `--tries`, `all_targets_done`, `g_stop`, `--control`) обязаны сначала выполнить `workers_stop_and_join()` (выставить `stop_alloc = 1`, дождаться завершения активного короткого батча каждого воркера <= 1.5 с, слить хвосты `ton-24`, джойнить все потоки) и **только потом** закрывать `dump_fp`, освобождать контексты и вызывать `save_all_and_report_status()` / `exit(0)`.
  - Изолированный `--power` по каждому воркеру (свой `power_pause` срезами по 100 мс с проверкой флага остановки; при `power < 100` без double-buffering).
  - Стартовый `self_test()` выполняется на **каждом** выбранном устройстве до входа в цикл поиска; падение на любом устройстве — fail-closed (`failed/gpu_error`, exit 1).
  - *(Опциональное улучшение производительности)*: долгоживущий дочерний процесс `w5addr` (JSON-строки по stdin/stdout вместо спавна Go-процесса на каждый хит) для снижения времени удержания `hit_lock` при коротких шаблонах на нескольких GPU.
- **Приёмка:**
  - `make -C opencl DEBUG_LOCKS=1` + `--selftest-det`: стресс-тесты `RangeScheduler` (out-of-order completion с разбросом скоростей 1:50, `ton-24` FIFO merge, `backfill`, `max_lag`, проверка отсутствия нарушений `GV_LOCK_DEBUG`), плюс headless multi-worker тест (2 CPU `WorkerCtx` против одного `RangeScheduler` — работает в CI без GPU!).
  - Золотой интеграционный тест в `test_det.sh`: `--devices 0,cpu` (и 2+ GPU при наличии) в `bip39-12`, `tg-wallet`, `ton-24` + `--stop-after` + `--resume` на одном `--device 0` → побитовое совпадение всех хитов и итогового `next` с однопоточным эталоном на том же ключе!
  - Multi-device тест `--dump` + `--verify` на 1-символьном суффиксе (высокая частота хитов).

#### PR 2.3 — Аддитивная телеметрия Multi-Device (`status.json`, `run.lock`) и Go/Web UI
- **C → Go контракты (`v: 1`, строго аддитивно):**
  - `status.json`: сохраняет `device`, `gpu`, `opencl`, `backend`, суммарные `rate`/`phrases`; добавляет массив `"devices": [{index, device_key, type, backend, name, runtime, power, rate, phrases, batch_n, state}]` (собирается в `snap_fill()` под `stat_lock` из фиксированного массива `MAX_WORKERS = 32`, без указателей и аллокаций).
  - `run.lock`: сохраняет старые поля + добавляет `"devices": [...]`.
  - `stop-*.txt`: выводит список всех устройств, бэкендов и вклад каждого.
- **Go UI (`ui/internal/` + `ui/web/`):**
  - `SearchSpec`: добавить `Devices []int`, `CPUThreads int` (при 1 устройстве эмитить `--device N`, при >1 — `--devices ...`).
  - `httpapi/server.go`: расчёт суммарного `estimate` в `handlePatternInfo` по сумме `BenchProfile` выбранных устройств (с честным понижением `quality` до `partial`/`rough`, если для части устройств нет замера).
  - `config/settings.go`: `DefaultDevices []string` (хранить стабильные `device_key`, а не хрупкие числовые индексы `[]int`, которые сдвигаются при обновлении драйвера/переподключении GPU!), `DefaultBackend string`, `DefaultCPUThreads int` с миграцией старого `DefaultDevice`.
  - `httpapi/server.go`: расчёт суммарного `estimate` + TTL-кеш probe-запросов (чтобы частые обновления списка устройств в UI не будили спящую dGPU в `D3cold` на гибридных ноутбуках Optimus/PRIME).
  - `ui/web/` (строго по `ui/AGENTS.md`): добавить `#sBackend` на вкладке Settings (отложено из PR 1.4), мульти-селектор GPU + CPU на «Новом поиске» с предупреждением для слабых iGPU и `(i)` подсказкой про CPU; суммарная + покарточная скорость в «Мониторе» с фиксированной геометрией (zero layout shift, `tabular-nums`, `\u202F`).
- **Приёмка:** `go vet ./ui/...`, `go test -race -count=1 ./ui/...`, `TestI18nKeyAndPlaceholderParity`, `impeccable detect --json ui/web/index.html` → `[]`.

---

### ЭТАП 3 (Пункт 3). Аппаратная диагностика и безопасная автоустановка зависимостей

#### PR 3.1 — Детектор PCI-железа и окружения (`hwprobe.c` + `--probe-env --json` + `diag/doctor.go`)
- **Проблема:** если OpenCL/CUDA не стоят, `--list-devices` видит 0 GPU, и инсталлер/UI не знают, какая карта установлена (NVIDIA/AMD/Intel или её нет).
- **Реализация (`opencl/src/hwprobe.h/.c`):**
  - CPU-only режим `gramvanity --probe-env --json` (без `gpulock`, без создания `data/`):
    - **Прямой детект PCI GPU через ОС (работает БЕЗ OpenCL/CUDA драйверов):**
      - Linux: `/sys/bus/pci/devices/*/class` (`0x0300xx`/`0x0302xx`) + `vendor` (`0x10de`/`0x1002`/`0x8086`) + `device` + права на `/dev/dri/renderD*` (`EACCES` → рекомендация групп `render,video`).
      - Windows: `SetupDiGetClassDevsA(GUID_DEVCLASS_DISPLAY)` / `EnumDisplayDevicesA` (PCI `VEN_XXXX&DEV_YYYY`, имя адаптера).
    - **Детект CPU SIMD:** AVX-512F / AVX2 / NEON + число ядер.
    - **Детект рантаймов:** агрегированный результат изолированных `--probe-backend` (`cuda`, `opencl`, `cpu`) + проверка `/etc/OpenCL/vendors/*.icd` (Linux) / `HKLM\SOFTWARE\Khronos\OpenCL\Vendors` (Windows) + проверка исполняемости `verify-go/w5addr`.
    - **Структурированный `missing_deps[]`:** коды проблем, severity, маппинг user-space пакетов (`apt`/`dnf`/`pacman`/`zypper`) или официальные URL драйверов (без секретов).
  - Интеграция в `ui/internal/diag/doctor.go` (`RunDoctor` вызывает `--probe-env --json`).
- **Приёмка:** unit-тесты в `--selftest-det` и `go test ./ui/internal/diag/...`; проверка, что `--probe-env --json` не создаёт `data/` и не берёт локи.

#### PR 3.2 — Безопасная автоустановка runtime-зависимостей (`tools/install-deps.{sh,ps1}` + `install-user.{sh,ps1}`)
- **Жёсткие принципы безопасности:**
  - По умолчанию сохраняется no-admin / no-sudo модель без молчаливых изменений системы.
  - Флаги: `--auto-deps` / `-AutoDeps` (автоустановка **только user-space пакетов**), интерактивный режим (спрашивает `[Y/n]` и показывает точную команду), `--no-deps` / `-NoDeps`, `--dry-run` / `-DryRun`.
  - **Запрещено** автоматически устанавливать kernel-драйверы GPU и перезагружать систему без явного выбора пользователя.
- **Linux (`tools/install-deps.sh`, вызывается из `tools/install-user.sh`):**
  - Поддержка `apt-get` (Debian/Ubuntu), `dnf` (Fedora/RHEL), `pacman` (Arch), `zypper` (openSUSE).
  - По выводу `gramvanity --probe-env --json` ставит **только недостающие user-space пакеты**:
    - ICD loader: `ocl-icd-libopencl1` / `ocl-icd` / `libOpenCL1`;
    - Intel GPU: `intel-opencl-icd` / `intel-compute-runtime`;
    - AMD GPU: `mesa-opencl-icd` (+ подсказка Rusticl) / ROCm user-space при наличии;
    - NVIDIA GPU без `libcuda.so.1`: не запускает слепой `apt install nvidia-driver-*` — выводит точную команду для дистрибутива с предупреждением о перезагрузке; при уже стоящем `/dev/nvidia0` без OpenCL может предложить user-space `nvidia-opencl-icd`;
    - Ошибка доступа `/dev/dri/renderD*` → точная команда `sudo usermod -aG render,video "$USER"`.
  - Пост-проверка: `--selftest-det` + `--list-devices --json` + короткий smoke-тест автовыбранного бэкенда; при отсутствии GPU инсталлятор успешно завершается с понятным сообщением о готовности CPU-режима.
- **Windows (`tools/install-deps.ps1`, вызывается из `tools/install-user.ps1`):**
  - Запускает `gramvanity.exe --probe-env --json` (+ проверка `Win32_VideoController`).
  - Заранее проверять и отклонять не-ASCII `-InstallDir` в `tools/install-user.ps1` (до распаковки, чтобы не падать позже на fail-closed ASCII-проверке C).
  - На системах со штатным драйвером NVIDIA/AMD/Intel дополнительные зависимости не нужны (работает сразу благодаря PR 0.1 + 0.2 + 1.3!).
  - Если стоит Microsoft Basic Display Adapter или сломанный драйвер — выводит точную модель GPU, версию/дату драйвера и официальную ссылку на драйвер вендора (с предложением открыть страницу, без скрытой установки и без UAC) + напоминает о рабочем CPU-режиме.
- **CI / Release (`.github/workflows/release.yml`, `ci.yml`):**
  - Включить `install-deps.{sh,ps1}` в релизные архивы.
  - Добавить сборку `linux-arm64` в `release.yml` (NEON SIMD-движок в `sha512_simd.c` уже готов).
  - После пересборки `embedded_cuda.h` под CUDA 11.x/12.x добавить CI-проверку `CUDA_PTX_MIN_DRIVER <= 12080` (защита от случайной регрессии к CUDA 13.0-only PTX).
  - Добавить smoke-проверку распакованного релизного архива в чистом окружении без OpenCL ICD (`--selftest-det`, `--probe-env --json`, `--backend cpu` + верификация `w5addr`).

#### PR 3.3 — Улучшение dev-установщиков и UI «Проверка системы»
- **`tools/setup-dev-linux.sh`:**
  - Расширить с `apt`-only на `apt`, `dnf`, `pacman`, `zypper`.
  - **Закрыть текущий пробел:** добавить сборку `ui/gramvanity-ui` и прогон `go vet ./ui/... && go test -race -count=1 ./ui/...`.
  - **Закрыть дыру безопасности:** добавить обязательную проверку **SHA-256** скачиваемого portable Go (через официальный JSON `go.dev/dl/?mode=json` или закреплённый хэш) в `setup-dev-linux.sh` и `setup-dev.ps1`.
  - Опциональный флаг `--with-cuda-sdk` (только для правки `cuda/*.cu` и `make embed-cuda`).
- **`tools/setup-dev.ps1` / `setup-dev-msys2.sh`:**
  - Проверка SHA-256 для portable Go; безопасная первичная синхронизация БД `pacman -Sy` на свежей MSYS2; прогон CPU smoke-теста в `--check`.
- **UI «Устройства / Проверка системы» (`ui/web/`, `ui/internal/httpapi/diag_api.go`):**
  - Отображение таблицы PCI GPU, статусов бэкендов (`CUDA` / `OpenCL` / `CPU`), статуса `w5addr` и карточки рекомендаций с копируемой командой/ссылкой.
  - **Инвариант безопасности:** веб-UI никогда не вызывает `sudo` и не повышает привилегии из браузера.

---

### ЭТАП 4 (ИСКЛЮЧЁН / DROPPED по итогам независимого аудита). Vulkan Compute бэкенд

> **Статус: DROPPED.** По итогам независимого архитектурного аудита Этап 4 (PR 4.1 и PR 4.2 — Vulkan Compute бэкенд) **исключён** из плана развития.
>
> **Обоснование:**
> - На Windows OpenCL работает на 100% актуальных видеокарт AMD (Adrenalin) и Intel (Arc/Iris/UHD), а на NVIDIA приоритетный путь — нативный CUDA Driver API + fallback OpenCL.
> - На Linux нативный CUDA + OpenCL ICD (`intel-opencl-icd`, `mesa-opencl-icd`/ROCm) + нативный CPU SIMD (AVX2 / AVX-512F / NEON) полностью покрывают целевое оборудование.
> - Поддержка 4-го вычислительного бэкенда с `shaderInt64` GLSL/SPIR-V, динамической загрузкой `vulkan-1.dll`/`libvulkan.so.1` и пересборкой `embedded_vk.h` добавляет >1500 строк нетривиального кода и высокую стоимость сопровождения криптографических ядер без доказанного выигрыша над OpenCL/CUDA.
> - `BACKEND_VULKAN` удалён из `opencl/src/backend.h` и `opencl/src/device.c`.

---

## 4. Сводная матрица рисков и защитных мер

| # | Риск / ловушка | Где возникает | Защитная мера |
|---|---|---|---|
| 1 | `w5addr.exe` не запускается без MSYS2 на чистой Windows | `hits.c:find_bash()` | Прямой `CreateProcessA` + `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` (PR 0.1) |
| 2 | UB / дедлок от `fork()` после `cuInit(0)` на Linux | `hits.c:popen()` + CUDA | Переход на `posix_spawn()` на Linux (PR 0.1) |
| 3 | Бинарник не запускается вообще без `OpenCL.dll`/`libOpenCL.so.1` | `opencl/Makefile` `-lOpenCL` | Динамический `ocl_loader` с проверкой всех символов OpenCL 1.2 (PR 0.2) |
| 4 | Битый OpenCL ICD падает с `0xC0000005`/`SIGSEGV` или вешает WER | `clGetPlatformIDs()` | Изолированный дочерний `--probe-backend` с таймаутом 5 с + `SetErrorMode` + `SetUnhandledExceptionFilter` на Windows (PR 1.4) |
| 5 | Гонка F2 на `det.next`/`det.s1_next` и дедлоки в Multi-Device | `checkpoint.c` + `win_ctrl_handler` + воркеры | Все курсоры под `stat_lock`, иерархия `sched_lock -> stat_lock`, проверка `make DEBUG_LOCKS=1` (PR 0.3, 2.2) |
| 6 | Два процесса берут одну GPU через CUDA и OpenCL | `gpulock` / `device_key` | Физический `device_key` (`uuid:`/`pci:` без имени бэкенда) + `cl_nv/amd_device_attribute_query` (PR 1.4) |
| 7 | Deadlock при захвате `[0,1]` и `[1,0]` двумя процессами | Multi-GPU `gpulock` | Сортировка `device_key` + all-or-nothing откат в `gpulock_acquire_many()` (PR 2.1) |
| 8 | Use-after-close `dump_fp` / падение при выгрузке DLL на выходе | `--dump` / `--bench` в Multi-Device | Единый барьер `workers_stop_and_join()` на **всех** точках выхода + перенос `dump_fp` под `hit_lock` (PR 2.2) |
| 9 | Потеря диапазонов или ломка `checkpoint` v1 при разной скорости карт | Гетерогенные GPU + CPU | `RangeScheduler` (`InFlightSpan`) + выравнивание по времени батча (~0.5–1.5 с) + `max_lag` (PR 2.2) |
| 10 | Нарушение порядка `survivors` / `backfill` в `ton-24` | Multi-Device `ton-24` | Локальные `TonCand*` привязаны к `s1_span`, слияние в FIFO строго по голове окна; Stage 2 предпочтительно на GPU (PR 2.2) |
| 11 | CPU-воркер «душит» подачу батчей в GPU | `parallel()` + `backend_cpu` | Постоянный `HostPool` с резервом ядер под GPU + пониженный приоритет OS для потоков `backend_cpu` (PR 2.2) |
| 12 | `SIGILL` от AVX2/AVX-512 на старых CPU или VM | `backend_cpu` SIMD | Точечные `__attribute__((target(...)))` + проверка `CPUID` **и** `OSXSAVE` + `XGETBV(0)` (PR 1.2) |
| 13 | Windows TDR сброс видеодрайвера (> 2 с на ядро) | CUDA / Vulkan / OpenCL | Пер-контекстный `chunk_iters` (~0.25 с/запуск) + отдельные сабмиты на каждый чанк (PR 1.1, 1.3, 4.1) |
| 14 | Протухший кэш бэкендов / нарушение read-only `--list-devices` | C-кэш на диске | Отказаться от C-кэша в `config/`; stateless параллельный `--probe-backend` (~50 мс) + `BenchProfile.Backend` в Go (PR 1.4) |
| 15 | Порча системы или загрузка без проверки хэша при автоустановке | `install-deps` / `setup-dev` | Автоустановка только user-space ICD с подтверждением / `--auto-deps`; SHA-256 для portable Go; ноль `sudo` из веб-UI (PR 3.2, 3.3) |

---

## 5. Сводная дорожная карта PR и чеклист верификации

| # | PR | Этап | Краткое содержание | Ключевые ворота приёмки |
|---|---|---|---|---|
| 1 | **PR 0.1** | 0 | Прямой `run_verifier()` (`CreateProcessA` + `HANDLE_LIST` / `posix_spawn`, чтение stdout pipe) | Windows без MSYS2 в `PATH`, `test_det.sh` T2/T2c/T14 |
| 2 | **PR 0.2** | 0 | Динамический `ocl_loader`, удаление `-lOpenCL`, очистка `gpulock.c` от `gpu.h` | `ldd`/`objdump` без OpenCL, запуск `--selftest-det` без ICD, `test_det.sh` |
| 3 | **PR 0.3** | 0 | Закрытие гонки F2 (`det.next`/`det.s1_next` под `stat_lock`) | `make DEBUG_LOCKS=1`, `--selftest-det`, `test_det.sh`, `check_i18n.py` |
| 4 | **PR 1.1** | 1 | `ComputeBackend` vtable + `backend_opencl.c` без глобального `gpu` + `SaltKind` | `--selftest-det`, `test_det.sh`, A/B OpenCL (≤ 1% разницы) |
| 5 | **PR 1.2** | 1 | Нативный `backend_cpu.c` + SIMD SHA-512 (AVX-512/AVX2/NEON/scalar + `XGETBV`) | SIMD-сверка с Monocypher в `--selftest-det`, CPU-поиск + `w5addr` в CI |
| 6 | **PR 1.3** | 1 | CUDA Driver API (`cuda_loader.c`, `backend_cuda.c`, `cuda/*.cu`, `embedded_cuda.h`) | `self_test()` + `test_det.sh` на `--backend cuda`, A/B vs OpenCL |
| 7 | **PR 1.4** | 1 | Изолированный `--probe-backend`, дедупликация `PhysicalDevice`, `--backend auto`, `BenchProfile.Backend` + UI | Тесты дедупликации и краша probe, кросс-бэкенд lock CUDA vs OpenCL, `go test -race ./ui/...`, `impeccable detect` |
| 8 | **PR 2.1** | 2 | CLI `--devices` + атомарный all-or-nothing `gpulock_acquire_many()` | Тесты отката в `--selftest-det`, 2-процессный тест в `test_det.sh` |
| 9 | **PR 2.2** | 2 | `RangeScheduler` (`GV_LOCK_SCHED`), `HostPool` + бюджет ядер, `workers_stop_and_join()`, `dump_fp` под `hit_lock` | `make DEBUG_LOCKS=1`, стресс-тест 1:50, эквивалентность multi↔single для всех 4 режимов |
| 10 | **PR 2.3** | 2 | Аддитивные `status.json`/`run.lock` `devices[]`, мульти-селектор и покарточная скорость в UI | `go vet`, `go test -race ./ui/...`, `TestI18nKeyAndPlaceholderParity`, `impeccable detect` = `[]` |
| 11 | **PR 3.1** | 3 | `hwprobe.c` (`--probe-env --json`: PCI GPU без драйверов, SIMD, ICD, CUDA) + `diag/doctor.go` | Тесты `--probe-env` без GPU и без ICD, `go test ./ui/internal/diag/...` |
| 12 | **PR 3.2** | 3 | `tools/install-deps.{sh,ps1}` + `install-user.{sh,ps1}` + release CI smoke без OpenCL | `--dry-run`, тест в чистых контейнерах Ubuntu/Fedora/Arch и Windows без MSYS2/OpenCL |
| 13 | **PR 3.3** | 3 | Мульти-дистро `setup-dev-linux.sh` (+ `ui/`), SHA-256 portable Go, UI «Проверка системы» | `--dry-run`, `check_i18n.py`, `check_tr.py`, `go test -race ./ui/...`, `impeccable detect` |
| 14 | **PR 4.1** | 4 | *(Исключён / DROPPED)* Vulkan Compute — исключён по итогам аудита | — |
| 15 | **PR 4.2** | 4 | *(Исключён / DROPPED)* OpenCL vs Vulkan — исключён по итогам аудита | — |

### Обязательные команды проверки перед каждым PR
```bash
# C (проверка порядка замков + релизная сборка)
make -C opencl clean && make -C opencl DEBUG_LOCKS=1 && ./opencl/gramvanity --selftest-det
make -C opencl clean && make -C opencl && ./opencl/gramvanity --selftest-det

# Go (верификатор и Control Center UI)
go vet ./verify-go ./ui/...
go test -race -count=1 ./verify-go ./ui/...

# Локализация, документация (.md/.ru.md) и UI-инварианты
python3 tools/check_i18n.py
python3 tools/check_tr.py
.agents/skills/impeccable/scripts/impeccable.cmd detect --json ui/web/index.html

# Полный локальный GPU-набор (при наличии GPU; на Windows для сборки — bash ./build-windows.sh --check)
sh opencl/tests/test_det.sh
```
