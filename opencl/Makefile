# gramvanity (OpenCL)
#
# EN: Linux:    make
# EN: Windows:  make   (in an MSYS2 UCRT64 or MINGW64 shell, see README)
# RU: Linux:    make
# RU: Windows:  make   (в оболочке MSYS2 UCRT64 или MINGW64, см. README)
#
# EN: embedded.h (kernels + wordlist) is generated from sha512_consts.h, kernel.cl, ed25519_gpu.cl
# EN: and english.txt; regenerate it with `make embed`. It needs Python 3; when only `python` is
# EN: available, run `make embed PYTHON=python`.
# RU: embedded.h (ядра + словарь) генерируется из sha512_consts.h, kernel.cl, ed25519_gpu.cl и
# RU: english.txt; перегенерировать можно командой `make embed`. Нужен Python 3; если доступен
# RU: только `python`, запускайте `make embed PYTHON=python`.
SRC = src/main.c src/platform.c src/ocl_loader.c src/cuda_loader.c src/options.c src/pattern.c src/crypto.c src/detsearch.c src/addresses.c src/sha512_simd.c src/backend_opencl.c src/backend_cpu.c src/backend_cuda.c src/device.c src/hwprobe.c src/gpulock.c src/worker_pool.c src/scheduler.c src/stats.c src/checkpoint.c src/hits.c src/search.c src/selftest.c src/i18n.c src/json.c src/status.c ed25519_fast.c sha256.c third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c
SRC += src/control.c
SRC += src/runlock.c
CFLAGS ?= -O3 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation
LOCK_CFLAGS =
ifeq ($(DEBUG_LOCKS),1)
  LOCK_CFLAGS = -DGV_LOCK_DEBUG
endif

# EN: Python interpreter for `make embed` (tools/embed.py); override on the command line.
# RU: Интерпретатор Python для `make embed` (tools/embed.py); переопределяется из командной строки.
PYTHON ?= python3

# EN: Platform-specific link libraries and executable suffix. The Makefile does not create object
# EN: files: every build compiles the whole SRC list into a single binary.
# RU: Библиотеки линковки и суффикс исполняемого файла для каждой платформы. Makefile не создаёт
# RU: объектных файлов: каждая сборка компилирует весь список SRC в один бинарник.
# EN: Windows when the environment declares it (build-windows.sh exports OS=Windows_NT) or when
# EN: uname reports an MSYS2/MINGW host, so a plain `make` works in a clean MSYS2 shell too;
# EN: everything else takes the Linux branch.
# RU: Windows, когда об этом говорит окружение (build-windows.sh экспортирует OS=Windows_NT),
# RU: или когда uname сообщает о хосте MSYS2/MINGW, поэтому обычный `make` работает и в чистой
# RU: оболочке MSYS2; всё остальное собирается по Linux-ветке.
UNAME := $(shell uname -s 2>/dev/null)
ifeq ($(OS),Windows_NT)
  WINBUILD = 1
else ifneq (,$(findstring NT,$(UNAME)))
  WINBUILD = 1
endif

ifeq ($(WINBUILD),1)
  ifeq ($(origin CC),default)
    CC = gcc
  endif
  LIBS = -lbcrypt -ladvapi32 -static-libgcc
  EXE = .exe
else
  LIBS = -lpthread -lm -ldl
endif

# EN: -I.: src/*.c resolve "embedded.h", "sha256.h" and the third_party headers relative to opencl/.
# RU: -I.: файлы src/*.c находят "embedded.h", "sha256.h" и заголовки third_party относительно opencl/.
gramvanity$(EXE): $(SRC) embedded.h embedded_cuda.h sha256.h
	$(CC) $(CFLAGS) $(LOCK_CFLAGS) -I. -o $@ $(SRC) $(LIBS)

# EN: Regenerate embedded.h after editing kernel.cl, ed25519_gpu.cl, sha512_consts.h or english.txt.
# RU: Перегенерировать embedded.h после правки kernel.cl, ed25519_gpu.cl, sha512_consts.h или english.txt.
embed:
	$(PYTHON) tools/embed.py

# EN: Regenerate embedded_cuda.h after editing cuda/kernel.cu or cuda/ed25519_gpu.cu (requires nvcc).
# RU: Перегенерировать embedded_cuda.h после правки cuda/kernel.cu или cuda/ed25519_gpu.cu (нужен nvcc).
embed-cuda:
	$(PYTHON) tools/embed_cuda.py

# EN: Remove the built binary; embedded.h stays because it is committed.
# RU: Удалить собранный бинарник; embedded.h остаётся, потому что хранится в репозитории.
clean:
	rm -f gramvanity gramvanity.exe

.PHONY: embed embed-cuda clean
