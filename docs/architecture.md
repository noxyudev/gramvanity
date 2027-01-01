# gramvanity: architecture

> Language: **English** | [Русский](architecture.ru.md)

This document describes the module layout of the two programs, the ownership of shared state and
the contracts between them. It reflects the decomposition of the former 4,400-line `gramvanity.c`
monolith into focused modules (see the "Decisions" section for the reasoning).

## Bird's-eye view

One product, two cooperating binaries in one repository:

```
opencl/gramvanity(.exe)      C + OpenCL: the search itself (GPU derives candidates, CPU checks)
verify-go/w5addr(.exe)       Go: independent verifier (stdin JSON pipe) + tg-wallet activator
```

```
+--------------------------- opencl/src/ ---------------------------+
| main.c        CLI parsing/validation, utility modes, multi-device |
| platform      OS portability: die/time/CSPRNG/fs/threads/signals  |
| ocl_loader    dynamic OpenCL 1.2 ICD loader (no -lOpenCL link)    |
| cuda_loader   dynamic CUDA Driver API loader (nvcuda/libcuda)     |
| backend.h     ComputeBackend vtable (CUDA, OpenCL, CPU SIMD)      |
| backend_opencl OpenCL 1.2 context, job pipeline, chunk tuning     |
| backend_cuda  CUDA Driver API context, event/buffer pool, PTX     |
| backend_cpu   native CPU worker backend (AVX-512/AVX2/NEON/scalar)|
| sha512_simd   multi-lane PBKDF2-HMAC-SHA512 SIMD kernels + XGETBV |
| device        isolated --probe-backend, dedup, scoring, selection |
| hwprobe       --probe-env PCI GPU / ICD / SIMD / w5addr inspector |
| scheduler     RangeScheduler (GV_LOCK_SCHED): watermarks & hits   |
| worker_pool   persistent HostPool + GPU/CPU core budget           |
| options       opt struct, job folder, usage()                     |
| pattern       targets, patterns, UTF-8/translit, matching, odds   |
| crypto        PBKDF2/SLIP-10/BIP39/TON (Monocypher, sha256.c)     |
| addresses     W5 v5r1 / WalletTg ids, friendly(), derive_candidate|
| detsearch     deterministic search state (index -> entropy)       |
| gpulock       per-device OS lock + device identity key + JSON list|
| json          growable JSON text builder (escaping, no parsing)   |
| status        status.json v1 writer, recent_hits ring, fatal hook |
| control       local stop-control file reader                      |
| runlock       diagnostic <job>/run.lock snapshot writer           |
| lockdbg.h     debug-only lock-order checks (make DEBUG_LOCKS=1)   |
| stats         counters + hit_lock/stat_lock                       |
| checkpoint    text checkpoint format, resume reconstruction      |
| hits          re-derivation, verifier spawn, hit files, stop file |
| search        BIP39/TON pipelines, hit collection, bookkeeping    |
| selftest      startup vectors + --selftest-det unit tests         |
| i18n          --lang/GRAMVANITY_LANG, tr() message selection      |
+-------------------------------------------------------------------+
        |  process pipe: {"words",mode?,net?} -> {uq,eq,pub,as,...}
        v
+--------- verify-go (one Go package main) ----------+
| main.go       stdin verifier loop, w5 mode         |
| tgaddress.go  WalletTg addresses, tg check         |
| tgkey.go      key derivation, signed message build |
| tonclient.go  toncenter v2 HTTP client             |
| tgactivate.go `w5addr activate` CLI                |
+----------------------------------------------------+
```

Dependency rule: `main -> {search, hits, checkpoint, selftest, device, backend_opencl, backend_cuda,
backend_cpu, scheduler, worker_pool, gpulock, detsearch, addresses, crypto, pattern, options, i18n,
platform}` (the legacy single `gpu` module was replaced by `device`, `hwprobe`, `scheduler`,
`worker_pool`, `backend_opencl`, `backend_cuda`, `backend_cpu`, `cuda_loader`, and `sha512_simd`),
and within the lower layers only downward (`search -> {crypto, detsearch, stats, checkpoint, hits}`,
`checkpoint -> {pattern, stats, detsearch, options}`, `hits -> {checkpoint, stats, pattern, crypto,
addresses}`). There are no
cycles; the former monolith cycle `checkpoint <-> hits` is broken by the dedicated `stats` module.
`i18n` is a leaf: it depends only on libc, so any module may include it. `json` is another leaf
(libc only): `gpulock`, `status`, `runlock`, `main` and `selftest` use it for JSON output and
tests. `ocl_loader` depends only on `platform` (`dynlib_*`) and OpenCL headers (compile-time types
only; `OpenCL.dll` / `libOpenCL.so.1` is loaded dynamically at runtime). `gpulock` depends on
`platform` (file and directory helpers), `ocl_loader`, `sha256.h` and libc; it does not include
`gpu`, so the lock can be taken before any OpenCL context exists.

The Control Center PR 1 work adds `json.c`, `status.c`, `control.c`, `runlock.c`, `gpulock.c` and
the debug-only `lockdbg.h` — all are implemented and integrated in the current build. All modules
follow the acyclic dependency rule and the lock rules below. `control` depends on `platform`,
`gpulock.h` (the ASCII path predicate of docs/ui.md section 7.1) and libc only; `main` calls
`control_init()` before the GPU lock and `control_poll()` in the search loop and power pause.
`runlock` depends on `platform`, `gpulock.h`, `status.h` (`status_run()`, used only for the run
id), `json.h` and `options.h`; it holds no internal mutexes and is removed inside `finish_lock` in
`save_all_and_report_status()`. `lockdbg.h` is a Layer 0 header included by `platform.h` and active
only under `make DEBUG_LOCKS=1` (`-DGV_LOCK_DEBUG`).

## Module notes

- **platform** — every `#ifdef _WIN32` fork of the program lives here (CSPRNG, directory and file
  helpers, mutexes/threads, signal handling). The Windows console-close handler needs to save state
  from its own thread; instead of depending on a higher layer, `main` wires an
  `set_emergency_save()` hook to `save_all_and_report()` — `platform` stays a leaf module.
- **pattern** — the domain model: `Target`/`Pattern`/`StrList`, the UTF-8 codec, CP1251 fallback and
  Cyrillic transliteration for file-name ids, pattern compilation, matching and probability math.
- **stats** — the shared counters (`total_done`, `hits_found`, `verified`, ...) and the two locks
  `hit_lock`/`stat_lock`. It exists to break the checkpoint/hits cycle: the checkpoint serializer
  reads counters under `stat_lock`, while hit handling needs `checkpoint_save()`.
- **checkpoint** — owns the text checkpoint format (one `key = value` per line, `[target]` sections,
  a trailing SHA-256 `checksum` line) and the resume-side reconstruction (`job_dir_from_checkpoint`,
  `resume_apply_target_overrides`, `targets_from_checkpoint`). The writer snapshots the live state
  into reusable storage so saves stay allocation-free for the Windows console handler; the parser is
  strict (unknown and duplicate keys are errors), and `checkpoint_fix()` re-signs a hand-edited file.
- **hits** — one hit flows through `handle_hit` exactly as before: active-target filtering
  (`--all-patterns`), CPU re-derivation, wallet-ambiguity skip, optional external verifier, hit file
  writing, counter updates — all under `hit_lock`. The end-of-session report
  (`write_stop_file`/`save_all_and_report`) is idempotent via `finish_lock`.
- **search** — the two GPU pipelines. BIP39: single-stage double-buffered batches. TON: stage 1
  (basic-seed check, keeps 1/256) with stage 2 (`ton_flush`) for the survivors. The main loop calls
  the exported thread callbacks (`bip_prep_fn`/`bip_post_fn`/`ton_prep_fn`/`ton_post_fn`) directly
  for double buffering.
- **backend / backend_opencl** — the `ComputeBackend` vtable (`backend.h`) and its OpenCL 1.2
  implementation (`backend_opencl.c`): per-context OpenCL handles, constant buffers, the
  `ComputeJob` submit/wait/release pipeline, and adaptive chunk tuning (each launch stays ~0.25 s
  to survive Windows TDR) with zero per-device globals. The CPU SHA-512 compressor (`K512C`) lives
  here as the one-off helper for the SLIP-10 master-key states; backend/CPU agreement is guarded by
  the startup self-test.
- **gpulock** — the mandatory per-device OS exclusivity for every GPU mode. `gpu_enumerate()` lists
  devices without creating a context; `gpulock_acquire()` turns
  the selected device into a stable key, opens
  `<root_dir>/data/locks/gpu-<32 hex>.lock` and takes a non-blocking exclusive OS lock on byte 0
  (`LockFileEx` on Windows, `flock` on Linux). The same module owns the key derivation
  (`CL_DEVICE_UUID_KHR`, then `CL_DEVICE_PCI_BUS_INFO_KHR`, then
  vendor/global-memory/index/name), the human-readable busy error, the fail-closed error for any
  other lock failure, and the diagnostic metadata written in place while the lock is held.
  On Windows the handle is created non-inheritable (`SECURITY_ATTRIBUTES` is `NULL`;
  `SetHandleInformation` is defense in depth) because the verifier is spawned with
  `bInheritHandles=TRUE`; on Linux `O_CLOEXEC` is set at open. The lock file is never deleted or
  renamed, and the OS lock, not the metadata, is the only source of truth about GPU availability;
  PID, `proc_start` and file age are diagnostic only.
  Metadata is one UTF-8 line at byte 1 with a SHA-256 checksum; the writer holds the OS lock and
  writes the line in one call without truncating the file, and a reader accepts only a complete
  line with a valid checksum. A crash can leave the previous owner's record, so a valid record is
  labelled "last recorded owner (may be stale)" and is never attributed to a live process without
  a `run`/pid cross-check. A failed metadata write warns once and does not abort. Windows handles
  use `FILE_SHARE_READ | FILE_SHARE_WRITE` without `FILE_SHARE_DELETE`; readers may read
  concurrently, and the checksum rejects a torn record. The module does not know about jobs,
  checkpoints or status files, which is what lets `main` take the lock before creating any of them.
- **selftest** — `self_test()` (published vectors: SHA-256, BIP39 PBKDF2, W5/WalletTg addresses,
  GPU-vs-CPU cross-checks) runs before every search; `--selftest-det` runs the deterministic
  search assertions without a GPU (400+ checks in the current build; CI runs it on Linux x64,
  Linux arm64, and Windows including `DEBUG_LOCKS=1`). The exact count grows with the suite and
  depends slightly on platform and CWD (fixture-gated blocks 12b–14 report any skipped check).
- **i18n** — the message language: `--lang en|ru` and `GRAMVANITY_LANG`, English by default with no
  locale auto-detection. `tr("english", "русский")` picks the variant; both variants must carry the
  same printf conversion specifiers. Machine-readable output (tags, keys, JSON, file names, the
  checkpoint format line, the verifier pipe) stays English regardless of the language, and `w5addr`
  does not take `--lang` at all.

## Ownership of shared state

Every global has exactly one owning module and is exported from its header:

| State | Owner | Guards |
|---|---|---|
| `opt`, `root_dir`, `job_dir` | options.h | — (read-only after startup) |
| `targets[]`, `n_targets`, `g_active_snap` (`TargetSnapshot`), `cur_target`, `g_prefix/g_suffix` | pattern.h | `TargetSnapshot` is reference-counted and swapped under `stat_lock` on live `--targets-file` hot-reload (`reload <seq>`); workers acquire a ref once per batch and scan lock-free; `handle_hit` and `checkpoint_save` retain a ref across I/O |
| `det` (cursors, search key, `last_save`) | detsearch.h | cursors (`next`, `s1_next`, `cursor`, `backfill_base`, `backfill_end`) and `last_save`: `stat_lock` on both read and write sides (F2 closed; `checkpoint_save` holds `stat_lock` nested in `checkpoint_lock`); the key, `start`, `end`, `has_end`: final after startup |
| `ComputeBackend` / `ComputeContext` (handles, `chunk_iters`, `iter_cost`, `last_iter_time`) | backend.h / backend_opencl.c | — (no per-device globals; single-threaded setup, loop thread) |
| counters, `hit_files[]`, `hit_lock`, `stat_lock` | stats.h | `stat_lock` |
| the `recent_hits` ring (`StatusHit ring[8]`, `ring_n`; every entry carries `files_truncated` and `files_path_truncated`) | status.c | `stat_lock` (published by `handle_hit` inside its existing sections, deterministic mode only; copied out by `snap_fill`) |
| the control state (the normalized local paths for `--control` and `--targets-file` + initialized flags) | control.c | no locks: written by `control_init()` / `control_targets_init()` before the search, read by `control_poll_ex()` / `control_targets_read()` from the main search loop only |
| the `run.lock` snapshot state (the cleanup path + the written flag) | runlock.c | no locks: `runlock_init()` writes the snapshot from `main.c` before the search (real searches only, after the GPU lock and the job folder); `save_all_and_report()` removes it inside the bodies serialized by `finish_lock` + `g_finished`, including the Windows console-close callback context |
| `g_stop`, `g_ctrl_stop`, `g_finished` | platform.h | signal / control semantics |
| `g_sched` (rings, `ton_fifo`, `stop_alloc`, `exhausted`) | scheduler.h / main.c | `sched_lock` (`GV_LOCK_SCHED`); `sched_lock -> stat_lock` |
| `g_feeder_pool`, `g_workers[]` | worker_pool.h / main.c | internal pool mutex / `stat_lock` for worker errors & `phrases` |
| `checkpoint_lock`, checkpoint buffers | checkpoint.h | `checkpoint_lock` |
| `finish_lock`, `g_stop_path` | hits.h | `finish_lock` |
| `survivors[]`, `n_surv` | search.h | main loop only |
| `g_lang` | i18n.h | — (set once during startup, read-only after) |
| GPU lock handle, device key, lock path | gpulock.h | OS file lock (cross-process), not a pthread mutex |

Lock discipline (unchanged from the monolith, documented here): `handle_hit` holds `hit_lock` for
its whole body and takes `stat_lock` inside for counter updates; `checkpoint_save` takes
`checkpoint_lock` (and `stat_lock` inside the state snapshot and for the `det.last_save` publication
after a successful write); `save_all_and_report` takes
`finish_lock`, then calls `checkpoint_save` (`checkpoint_lock -> stat_lock`) and `write_stop_file`
(`stat_lock`). `stat_lock` is the innermost lock and `finish_lock` is the only lock that may nest
`checkpoint_lock`. No in-process lock is ever held across GPU calls. Do not narrow these critical
sections without re-running the full `tests/test_det.sh` suite.

### GPU exclusion and the initialization boundary

The GPU lock is not part of the in-process lock order: it is an OS-level file lock held by one
process for the whole GPU lifetime. Device enumeration (`clGetDeviceIDs` and the device-identity
queries) is the only pre-lock OpenCL work. The lock must be taken after enumeration and `--device`
selection but before any of the following: job folder creation, `<job>/run.lock`, initial
`status.json`, OpenCL context creation, kernel build, or any device-using GPU call. `gpulock.c` must
therefore not depend on `backend_opencl.c`, `hits.c`, `checkpoint.c` or `status.c`. On Windows every path C
opens must be ASCII; `gpulock` rejects a non-ASCII root or lock path before opening the file, and the
other modules apply the same rule at their own open/create points (the full matrix is in
`docs/ui.md` section 7.1). The ANSI file APIs cannot represent UTF-8 paths reliably.

Target order for PR 1 (all 11 steps are implemented in the current build: enumeration/context
split, mandatory GPU lock, resume ASCII check before `mkdir`, `run.lock` snapshot, `status.json`
init + conditional `die()` fatal hook before startup self-test, and `searching` transition before
the loop):

1. parse and validate argv;
2. resolve `root_dir` from the executable path (on Windows via `GetModuleFileNameW` and UTF-8, not
   `GetModuleFileNameA`) and, for a mode that will take the GPU lock, create/open
   `<root_dir>/data/locks/`; `--list-devices` and CPU-only modes skip this step;
3. enumerate devices without a context and select `--device`; `--list-devices` prints the list and
   exits 0 here (for `--json` it computes each device key and lock filename first), creating no
   application data and taking no lock;
4. compute the device key and the lock path;
5. `gpulock_acquire()` — on failure print the busy error or the failing path and OS error, then exit
   1, before any job artifact exists; never fall back to another device or to an unlocked run;
6. when `--resume` is used, load and validate the checkpoint read-only and rebuild targets in memory;
   no checkpoint is written and the only filesystem side effect of resume is step 7;
7. create the job folder;
8. write the `run.lock` snapshot (best effort; a failure warns and does not stop the search);
9. write the initial `status.json` (`starting`) when enabled (a failure disables status, not the
   search), then register the fatal-status hook before step 10 so a startup self-test failure is
   recorded as `gpu_error`;
10. create the OpenCL context, build kernels and run the startup self-test;
11. enter the search loop.

The lock is released by closing the handle in normal teardown and by process termination after a
crash or kill; the lock file itself stays on disk forever. No code path may unlink, rename, truncate
or re-create the lock file to "free" it, and no code path may use PID, `proc_start` or file age to
decide that the lock is stale. `--run-lock` does not control either the OS lock or the best-effort
diagnostic snapshot. `--bench` and `--dump` take the lock but skip steps 6–9: no job folder,
`run.lock` or status. `--random` is a real search and writes a job folder and `run.lock`, but
rejects `--status`/`--control`. CPU-only modes skip every GPU step. `--list-devices` performs only
step 3, including the key computation needed by `--json`, and exits before step 5.

### Rules for new code

The order is mandatory. `GV_LOCK_DEBUG` (added in PR 1) checks it in debug builds:

```text
hit_lock        -> stat_lock
checkpoint_lock -> stat_lock
sched_lock      -> stat_lock
finish_lock     -> checkpoint_lock -> stat_lock
status_lock     (standalone; only after stat_lock is released)
```

`finish_lock` is the only lock that may nest `checkpoint_lock`; this is the existing
`save_all_and_report()` path. No other lock may be added inside that chain.

1. `stat_lock` is the innermost lock. Never take `hit_lock`, `checkpoint_lock`, `finish_lock`,
   `sched_lock` or `status_lock` while holding it.
2. While holding `stat_lock`, only read or write fields and `memcpy` pointer-free structures (the
   recent-hits ring). Do not format JSON, call `printf`/`snprintf`, allocate (`malloc`/`realloc`),
   touch the disk or network, or call `checkpoint_save()`.
3. Snapshot the counters and target state under `stat_lock`, release it, then compute
   rate/chance/ETA, format JSON, allocate buffers and write the file.
4. `status_lock` in `status.c` only serializes the status file write. It is
   taken after `stat_lock` has been released and never overlaps another lock. The writer checks a
   `status_finalized` flag under `status_lock`: a periodic write never starts after a terminal
   write, and a terminal write waits for an in-flight periodic write and then replaces it. A
   terminal attempt sets the flag even if the write fails and disables status; no later writer may
   overwrite the file. The status snapshot copies counters under `stat_lock`, releases it, formats
   the JSON and writes under `status_lock`; no file I/O or formatting happens under `stat_lock`.
5. Publish a hit into the recent-hits ring inside the existing `stat_lock` section of `handle_hit`,
   with a `memcpy` of a pointer-free, phrase-free summary.
6. No in-process lock is held across a GPU call, and no lock is added to the per-candidate hot path.
   The OS GPU lock is different: it is held across the whole GPU lifetime, including GPU calls and
   verifier spawns, and is never inherited by the child.
7. New locks are allowed only with an update to this section and a lock-order test under
   `GV_LOCK_DEBUG`; run it in `--selftest-det` and `tests/test_det.sh`. The debug wrappers are built
   only with `make DEBUG_LOCKS=1` and cost nothing in the release build.
8. Known cold-path exceptions in the current code: `write_stop_file` formats its report while
   holding `stat_lock`, and `capture_view` can `realloc` under it. They are tolerated because they
   run once per session or checkpoint, not per candidate. Do not copy this pattern into new code;
   changing them requires the full GPU suite.
9. The GPU file lock is outside these rules: it is acquired once before the job exists, held for the
   whole process, never taken while `hit_lock`, `stat_lock`, `checkpoint_lock`, `finish_lock`,
   `sched_lock` or `status_lock` is held, and released only by closing the handle. `GV_LOCK_DEBUG` does not track it.
   The process holds the GPU lock while it spawns the verifier; the child must not inherit the lock
   handle (non-inheritable on Windows, `O_CLOEXEC` on Linux).
10. Previously known race F2 (**fixed in PR 0.3**): `det.next`, `det.s1_next`, `det.cursor`,
    `det.backfill_base` and `det.backfill_end` are now read and written under `stat_lock`
    (`det_alloc`, `det_commit`, `det_commit_s1`, `checkpoint.c:capture_view`, `status.c:snap_fill`,
    `hits.c:write_stop_file`, and the loop/progress reads in `main.c`), keeping `stat_lock` strictly
    innermost (`checkpoint_lock -> stat_lock`). `det_commit`/`det_commit_s1` release `stat_lock`
    before calling `checkpoint_save()`. `save_all_and_report_status()` still skips
    `status_refresh_snapshot()` when `in_handler != 0` so the handler path builds terminal status
    from the retained snapshot.

## Control Center state ownership (PR 2)

The UI is not a singleton. State is split by scope, and no single file is the source of truth for
all instances:

| Scope | Data | Owner | Location |
|---|---|---|---|
| Installation | GPU locks, job folders, logs, settings | C (locks), Go (rest) | `data/locks/`, `data/jobs/`, `logs/`, `config/` |
| Sidecar instance | `launch_id`, UI pid/`proc_start`, port, owned jobs | Go | one instance record per sidecar (`config/ui-run-<launch_id>.json`, approved) |
| Job | spec, control, status, `run.lock`, checkpoint, hits | Go (spec/control), C (rest) | `<job>/` |
| Run | C `run`, pid/`proc_start`, device, control | C | `run.lock`, `status.json` |

Process existence is decided only by the OS process table or a process handle, never by
`run.lock`, `status.json` or file age. A PID is verified with a process-creation token (Windows
creation FILETIME; Linux `boot_id:starttime`) before adoption or signalling. The OS GPU lock, not
lock metadata, decides whether a device is free. Control of a job requires a per-job UI claim
(`<job>/ui-job.lock`, an OS file lock, approved) plus verified process identity. The invariants
and the recovery matrix are in `docs/ui.md` sections 2.1–2.3.

## Contracts

**search <-> verifier (process pipe).** The search spawns `<root>/verify-go/w5addr` directly
(`CreateProcessA` with `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` on Windows — no MSYS2 bash or shell;
`posix_spawn()` with `FD_CLOEXEC` on POSIX — no `fork()` or shell), feeds JSON lines on stdin,
and reads the JSON answer directly from stdout without creating a scratch file:

```
in:  {"words": "<phrase>", "mode"?: "w5"|"tg", "net"?: "mainnet"|"testnet"}
out: {"uq","eq","pub","as","tonValid","bip39Valid"}          (w5)
     {"uq","eq","pub","as","signpub","bip39Valid","tonValid"} (tg)
```

**Job paths:** the default job folder is `<root_dir>/results/job-<UTC timestamp>` — inside the
application root, not the working directory (verified in `options.c:job_dir_make`). An explicit
`--out` is used as supplied; a relative explicit path keeps its CWD-relative meaning. The checkpoint
stores `job_dir` and per-target `out` verbatim when non-empty; `--resume` uses the stored values and
`--out` overrides them, while a merged checkpoint omits both and uses its own folder. The UI always
passes absolute paths. The audit confirmed that the default is already `<app_root>/results/`; no
change is needed. UI-created jobs use `<app_root>/data/jobs/` from PR 2.

**Secrets in CLI modes:** `--derive KEY INDEX` takes the 64-hex secret search key in argv. It stays
a CLI-only utility; the UI uses `--reveal` on a checkpoint so the key never appears in a process
list or UI log.

**checkpoint format "gramvanity-checkpoint" v1** (plain UTF-8 text, one `key = value` per line,
`[target]` sections, value enumerations as trailing comments): global scalars (`format`, `version`,
`mode`, `bounceable` (or `form = both` when matching both UQ/EQ or 0Q/kQ forms), `net`, `job_dir`, `start`/`next`/`s1_next`/`end`, `done`/`unique_hits`/
`verified`, `key`), then per-target `{name, label, out, count, hits, ignore_case, match,
all_patterns, suffix/suffix_hits and prefix/prefix_hits pairs}`. The last significant line is
`checksum = <hex>` — SHA-256 over every other line of the file (CR bytes ignored), so any corruption
or hand edit is caught; `--checkpoint-fix` validates the fields and re-signs the file. Quoted values
(`\\ \" \n \r \t \xNN` escapes) keep spaces, quotes, `#` and arbitrary bytes intact; unknown or
duplicate keys are errors. The file is intentionally hand-editable: raise a `count`, change
patterns, add or remove a `[target]` block — then run `--checkpoint-fix` and `--resume`. Empty
`job_dir`/`out` values are not written at all (a merged file then uses its own folder as the job
folder). `--checkpoint-merge` builds a new checkpoint from the unfinished targets of one or more
inputs: done targets are dropped, same targets combine by the per-field maximum, a reused name with
other patterns gets a `-N` suffix; the result is a new job — a fresh search key, position 0, zeroed
counters (candidates are derived from the key, so nothing has been searched under a new key yet).

**Deterministic search:** candidate entropy = `HMAC-SHA512(searchKey, "svDET1" || mode || be64 index)`;
the tg-wallet signing half uses the separate mode byte 16 (`DETSIGN`). Same key + index = same
candidate; the key lives only in the checkpoint (owner-only file).

## Decisions and deviations from the original plan

1. **stats is its own module** (the plan initially folded it into hits): the checkpoint serializer
   must read counters under `stat_lock`, while hit handling calls `checkpoint_save()` — extracting
   stats keeps the dependency graph acyclic without changing any locking.
2. **The CLI parser stays a strcmp chain** inside `parse_args()` instead of becoming a table-driven
   parser: options have context-dependent semantics (global defaults vs the current `--target`
   block) and order-sensitive flags (`--ignore-case` position matters); a table would be a rewrite
   with regression risk for zero behavioral gain. The chain is now isolated in one function.
3. **`Derived` lives in addresses.h** (the plan placed it in sv.h): it is produced by
   `derive_candidate()` and consumed by main/hits/selftest, so the producer's header is its natural
   home; sv.h stays limited to cross-cutting enums and constants.
4. **`die()` is `__attribute__((noreturn))`** — it became a cross-module call during the split, and
   the annotation preserves both the optimizer's view and warning-parity with the monolith build.
5. Fixed-size buffers (`exe[4400]`, `hit_files[64][300]`, 4 KB path buffers) were kept as-is on
   purpose: resizing them changes failure behavior; they are documented here as known limits
   (`hit_files` caps the stop-report file list at 64 per session).

## Verification

- `make -C opencl` — clean build, no new warnings (gcc -Wall -Wextra).
- `opencl/gramvanity --selftest-det` — all deterministic assertions pass (400+ checks in the current
  build; runs in CI on Linux x64/arm64 and Windows, including `DEBUG_LOCKS=1`, no GPU needed).
- `sh opencl/tests/test_det.sh` — the GPU integration suite (26 named sections including T14 plus
  the trailing T13 checks; the assertion count grows with the suite and is not pinned here). It pins
  `GRAMVANITY_LANG=en` because its assertions match English output.
- `python3 tools/check_i18n.py` — every `.md` pair exists and links to its translation (CI).
- Golden runs: deterministic-range scenarios produce identical `--checkpoint-info` output before and after
  the refactor (key-dependent fields such as the ton-24 "candidates done" count vary run-to-run by
  design, because every run draws a fresh random search key).
- `go vet ./verify-go && go test ./verify-go` — verifier parity tests pin the JS-tool golden values.

The Windows two-process GPU-lock tests and PR 1 scenarios run in `test_det.sh` T14 (202 passed,
0 failed); Linux runtime lock tests, UI process-identity tests (PR 2), and the owner's final A/B
performance gate remain open. The baseline numbers in `docs/ui.md` section 9 are owner-measured
values.
