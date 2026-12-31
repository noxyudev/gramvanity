# gramvanity UI

> Language: **English** | [Русский](ui.ru.md)

**Status: v1 contract.** PR 0 is accepted. PR 1 (all 13 stages: JSON builder, GPU lock,
`status.json`, `recent_hits`, `control.c/h`, `run.lock`, `die()` fatal hook, CLI flags & JSON
modes, `gpu_list_json()`, `DEBUG_LOCKS=1`, selftest blocks 12–18, `test_det.sh` T14, and docs) is
implemented and independently audited; PR 2–8 are next (section 10). The Control Center binary is
not part of the current release yet. This document fixes the architecture, file contracts, security
rules and limitations that PR 1 (C introspection) through PR 8 (tray and release) implement. Until
then the CLI remains the only supported way to search. Without the new flags, a single CLI run keeps
its file formats and exit codes; of the two owner-approved additions, the mandatory per-device GPU
lock and the diagnostic `run.lock` snapshot are in effect. The approved startup order of section 1.3
moves the resume load before the OpenCL context, so a resumed run prints its `resuming` line before
the startup self-test line.

The gramvanity UI is an optional local interface. It is a separate static Go binary (`CGO_ENABLED=0`) that
serves embedded HTML/CSS/JS on `127.0.0.1`, spawns the existing `gramvanity` search process with
explicit flags, and reads the status file that the search writes. It never performs cryptography in
JavaScript and never becomes a required component: everything the UI does is still available from
the CLI.

## 1. Process model

```text
+-------------------------------+   spawn    +--------------------------------------+
| ui/gramvanity-ui(.exe)        |----------->| opencl/gramvanity(.exe)              |
| HTTP 127.0.0.1:<ephemeral>     |            | GPU search (hot loop unchanged)      |
| token + Host/Origin guard     |            | --out <job>                          |
| SSE, jobs, presets, tray      |            | --status <job>/status.json           |
+--------------+----------------+            | --control <job>/control-<unique>.txt |
               | HTTP/SSE                    | --status-interval 2000               |
               v                            +------------------+-------------------+
      +------------------+                    | writes atomically |
      | browser          |<---- status.json ---------------------+                   |
      +------------------+      (0.5-2 s)                        +-------------------+
```

Rules:

- One installation is one lock namespace. Every real GPU run takes an exclusive OS-level
  lock in `<app_root>/data/locks/` before it creates the job folder or an OpenCL context. A second
  process that selects the same device exits with code 1 and leaves no job folder, checkpoint,
  `run.lock` or `status.json`. Different devices use different lock files and may run independently.
- One job uses one GPU. The engine selects a single OpenCL device with `--device`; switching the
  device requires a new run. The UI warns when the selected device is the `gfx1036` iGPU with one
  compute unit.
- The UI starts the search without a shell. On Windows it uses `CREATE_NO_WINDOW |
  CREATE_NEW_PROCESS_GROUP`; on Linux it uses a new session (`setsid`).
- The UI does not create the job folder before spawning. C creates it only after it owns the GPU
  lock, so a busy device cannot leave an empty job folder behind. The UI redirects stdout and
  stderr to `<app_root>/logs/ui-<UTC>-<4hex>.log`. There is no pipe. Closing the UI, crashing the UI
  or closing the browser therefore cannot kill the search with `SIGPIPE`. The log path is recorded
  in the per-sidecar instance record; `<job>/search.log` is not part of the v1 contract.
- The UI records `pid` and `proc_start` in the instance record immediately after a successful spawn,
  then waits up to 30 seconds for `status.json` or `run.lock` to record the C-generated `run`, the
  control path and the observed state. `status.json` is not required for adoption: if it is missing
  or disabled, the UI falls back to `run.lock`, the process handle and the recorded identity. It must
  not kill a live search merely because status is unavailable.
- If the UI restarts while the search is alive, it adopts the job only after verifying the process
  identity (pid plus the OS process-creation token from the instance record or `run.lock`) and, when
  available, the `run` value in `status.json`. `run.lock` is a discovery hint, never proof of
  liveness or GPU availability. If the instance record is lost, the UI scans job folders
  (`data/jobs/*` and the legacy `results/*`) and uses `run.lock` only to locate a candidate. A stale
  snapshot never authorizes a signal to a PID or a conclusion that the GPU is free. If the instance
  record is lost and both `status.json` and `run.lock` are missing, a restarted UI cannot prove
  process identity: it must not adopt or signal the process and must report it as an unidentified
  live process.
- C owns the search, its hit/checkpoint files, `status.json` and the `run.lock` snapshot. Go owns
  the control file, `ui-job.json`, the instance record, settings and presets. C never reads a Go file
  except the control file; Go never writes a C file except the control file.
- The UI has one active search per instance. Starting a second search while one is alive asks the
  user to stop the current search or cancel; the per-device OS lock is the final authority even
  when two UI instances or a UI plus a CLI process compete.

### 1.1. Application root and data directories

The application root is the directory that contains `opencl/` and `verify-go/`. C derives it from
the executable path (`parent(executable_directory)`), never from the current working directory.
All application-managed data lives under that root:

```text
<app_root>/
├── opencl/gramvanity(.exe)
├── verify-go/w5addr(.exe)
├── config/                 # PR 2+: per-instance UI state; PR 3+: settings and presets
├── data/
│   ├── locks/              # PR 1: gpu-<hash>.lock files
│   ├── jobs/               # PR 2+: UI-created job folders
│   └── history/            # PR 5+: history index
├── logs/                   # PR 2+: UI and search process logs
└── results/                # legacy CLI default job folders (inside the root)
```

Directories are created on demand, not all at startup. PR 1 creates only `data/` and
`data/locks/`, and only for a mode that needs the GPU lock. CPU-only commands create no application
data. `config/`, `data/jobs/`, `data/history/` and `logs/` are reserved for later PRs.

`results/` remains the default container for plain CLI jobs in PR 1 for backward compatibility; it
is inside the application root and is not relative to the working directory. UI-created jobs go to
`data/jobs/` from PR 2. Explicit `--out`, `--checkpoint`, `--status`, `--control` and `--dump` paths
keep their existing CLI meaning and are used as supplied. A relative explicit path is still resolved
by the OS against the current working directory, as before; the UI never passes relative paths, and
the automatic default job path never depends on the working directory. C never falls back to
`%LOCALAPPDATA%`, `%APPDATA%`, `%PROGRAMDATA%`, `$HOME/.cache`, `$XDG_RUNTIME_DIR`, a system
temporary directory or the working directory for application-managed data.

The UI keeps its own state under the same root in PR 2: one instance record per sidecar in
`<app_root>/config/` (`ui-run-<launch_id>.json`), settings and presets in the same directory, and
process logs in `<app_root>/logs/`. There is no single shared `ui-run.json`: two sidecars may run
at once, so one file cannot describe both. The approved instance record and per-job claim
(`<job>/ui-job.lock`) are defined in sections 2.1–2.2. The UI never uses `%APPDATA%`,
`%LOCALAPPDATA%`, `$XDG_CONFIG_HOME` or `$XDG_STATE_HOME`.

Files that can contain a phrase, the search key or the UI token are owner-only: POSIX `0600` for
files and `0700` for directories; on Windows a best-effort DACL granting the current user only.
C already creates checkpoints, hit files, stop reports and job directories this way
(`write_file_atomic`, `write_new_secret`, `make_dir`). The UI must apply the same rule to its
instance records and logs; there an ACL failure is a warning, not a start failure. The existing
C helpers ignore ACL failures silently and the file keeps its inherited DACL; that behavior is
kept in v1 so unchanged CLI runs keep their stderr. On FAT or a filesystem without ACL support
the default permissions remain in both cases, and that is a documented v1 limitation.

The installation directory must be writable by the user who starts the search. If `data/locks/`
cannot be created or opened for writing, or a job folder cannot be created, C prints the failing
path and exits with code 1. There is no silent fallback to another directory. Installing under
`Program Files` therefore needs an explicit write ACL for `data/`; the default installer must not
claim that this works without one.

### 1.2. GPU exclusivity

The lock namespace is exactly one installation: all processes that use the same `<app_root>` share
`<app_root>/data/locks/`. Within that namespace, exclusion is per device: each selected device maps
to its own lock file. Two independent copies of gramvanity do not coordinate with each other. There
is no machine-wide lock across installations. Different operating-system users that can open the
same installation's lock file do coordinate through it; if they cannot access it, the run fails
closed rather than running unlocked. This is a deliberate v1 limitation.

A real GPU run takes a non-blocking exclusive lock on
`<app_root>/data/locks/gpu-<hash>.lock` after enumerating devices and selecting `--device`, but
before creating a job folder, `run.lock`, `status.json` or an OpenCL context:

- **Windows:** `CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
  FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL)` with a
  non-inheritable handle (`SECURITY_ATTRIBUTES` is `NULL`;
  `SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0)` is defense in depth), then
  `LockFileEx(LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY)` on byte 0. The handle uses
  `FILE_SHARE_READ | FILE_SHARE_WRITE` and deliberately not `FILE_SHARE_DELETE`, so another process
  cannot delete the file while it is open; readers use the same sharing. The verifier is spawned
  with `bInheritHandles=TRUE` for its stdin/stdout, so the lock handle must not be inheritable.
  Diagnostic metadata starts at byte 1, outside the locked range, so a competing process can read
  it; the file is never truncated. Closing the handle, including at process termination, releases
  the lock.
- **Linux:** `open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600)`, then
  `flock(fd, LOCK_EX | LOCK_NB)`. `O_CLOEXEC` is set atomically at open and prevents a verifier
  child from keeping the lock alive after the search exits. Metadata is written at byte 1 and the
  file is never truncated; `flock` does not block readers.
- The lock file is never deleted or renamed. Releasing the lock means closing the handle or file
  descriptor. A later process opens the same path, takes the OS lock and overwrites the diagnostic
  metadata in place.
- Lock metadata is a versioned diagnostic record, not part of exclusion. The writer formats one
  UTF-8 line `<json>\t<sha256>\n`, where the checksum covers the exact JSON bytes; it writes the
  line at byte 1 in one `WriteFile`/`pwrite` call while holding the lock and never truncates the
  file. A reader opens the file with shared read/write access, reads a bounded region (for example
  4 KiB) from byte 1, takes the bytes up to the first newline, splits at the last tab and verifies
  the checksum. A missing, empty, partial, mixed or checksum-mismatched record is reported as
  `owner metadata unavailable`; it never changes the busy decision and is never required for
  correctness. Because a crash can leave the previous owner's record in place, a valid record is
  still labelled "last recorded owner (may be stale)" and is attributed to the current process only
  after a `run`/pid cross-check against a live `status.json` or a verified process identity. The
  next owner overwrites the record in place; a failed metadata write warns once and does not abort
  the search. Multiple readers may read concurrently; the writer's single-call line plus the
  checksum prevents a torn record from being accepted.

PID, process start time and file age are diagnostics only. They are never used to break a lock.
The operating system releases the lock when the process exits normally, crashes or is killed, so a
stale metadata record cannot block the next run and a hard kill does not require manual cleanup.
A competing process gets `ERROR_LOCK_VIOLATION` or `EWOULDBLOCK`, prints the selected device, GPU
name, lock path and any readable owner metadata to stderr, and exits with code 1. It does not wait,
retry in a loop, create a job folder, write a checkpoint or write a fake search status.

Any other failure to create `data/` or `data/locks/`, open the lock file, query the OS lock, or read
the selected device identity is a lock error: print the failing path and the OS error, release any
partial handle, and exit with code 1. It is never treated as "not busy", never retried in a loop, and
never falls back to another device, index or CPU. A run never proceeds without the lock.

On Windows the file APIs are ANSI (`CreateFileA`), while argv is rebuilt as UTF-8. The application
root must also be resolved from the wide executable path (`GetModuleFileNameW`) and converted to
UTF-8 before this check; `GetModuleFileNameA` would replace non-ASCII characters before validation.
Before creating `data/locks/` or opening the lock file, C validates that the application root and the
lock path are ASCII; a non-ASCII path is a lock error with exit code 1. This prevents two UTF-8 paths
from being silently remapped to the same or different ANSI paths and breaking the lock namespace.
Non-ASCII paths are not supported in v1.

The device key is derived in this order:

1. `CL_DEVICE_UUID_KHR`, when the device reports `cl_khr_device_uuid`, the query succeeds and
   returns 16 non-zero bytes;
2. `CL_DEVICE_PCI_BUS_INFO_KHR` (`domain`, `bus`, `device`, `function`), when
   `cl_khr_pci_bus_info` is reported, the query succeeds and the four fields are not all zero;
3. fallback: vendor id, global memory size, selected device index and device name.

A driver that reports an extension but returns an error or an all-zero record falls through to the
next form. The canonical key text is one of:

- `uuid:<32 lower-case hex>`;
- `pci:<domain4>:<bus2>:<device2>.<function1>` (for example `pci:0000:01:00.0`);
- `fallback:<vendor_id_decimal>:<global_mem_decimal>:<device_index_decimal>:<device_name_utf8>`.

The device name is last in the fallback form, so colons, spaces or non-ASCII text in the name are
unambiguous. The lock filename is the first 16 bytes of SHA-256 over the fixed UTF-8 prefix
`gramvanity-gpu-lock-v1\n` followed by the UTF-8 bytes of the canonical key text, lower-case hex
(`gpu-<32 hex>.lock`). The metadata records the same canonical text.

UUID and PCI keys do not depend on enumeration order. The fallback includes the index exactly as
specified, so it is stable within one boot and driver configuration but cannot prove physical
identity after a driver update, a device hot-plug or a change in enumeration order. In particular,
two identical GPUs that expose neither extension may swap indices; the fallback then cannot
guarantee that a later process selects the same physical card. A key collision is treated
conservatively: the processes share one lock and are serialized, never run concurrently. This is a
documented limitation; v1 does not claim reliable physical identification where the driver provides
none.

The lock is held for the whole GPU lifetime, including `--bench`, `--dump`, `--random` and a normal
search. CPU-only commands (`--selftest-det`, `--checkpoint-info`, `--checkpoint-fix`,
`--checkpoint-merge`, `--in`, `--reveal`, `--derive`, `--pattern-info`) and `--list-devices` never acquire
it. The `--run-lock` flag is accepted only for command-line compatibility and has no effect on the
OS lock or on the `<job>/run.lock` snapshot.

### 1.3. Startup order

1. Parse arguments and validate their combinations.
2. Determine the application root and, for a mode that will take the GPU lock, ensure
   `data/locks/` is writable. `--list-devices` and CPU-only modes skip this step.
3. Enumerate OpenCL devices with `clGetDeviceIDs` (no context) and select `--device`. For
   `--list-devices`, print the list and exit 0 without creating application data or taking a lock;
   with `--json`, compute the device key and lock filename for each listed device before printing.
4. Compute the device key and the lock filename.
5. Take the exclusive OS lock without blocking. On failure: error, exit 1, no job folder, no
   `run.lock`, no status and no checkpoint.
6. When `--resume` is used, load and validate the checkpoint (read-only) and rebuild the targets in
   memory. This step performs no checkpoint write; the only filesystem side effect of resume is
   creating the job folder in step 7. A corrupt checkpoint or conflicting override exits 1 and
   releases the lock automatically; no checkpoint is modified.
7. Create the job folder.
8. Write the `<job>/run.lock` snapshot atomically. A write failure prints one warning and does not
   stop the search; `run.lock` is diagnostic.
9. Write the initial `status.json` as `starting` when `--status` is active. A write failure here is
   handled like any other status failure: one warning, status disabled for the run, search
   continues. No status file is required for stop control. After a successful status init, register
   the fatal-status hook before step 10, so a startup self-test failure is recorded as `gpu_error`.
10. Create the OpenCL context, build kernels and run the startup self-test. On success, change the
    status state to `searching` immediately before the first loop iteration; a self-test failure is
    a fatal `gpu_error`.
11. Start the search loop.

`--bench` and `--dump` take the lock but skip steps 6–9: they create no job folder, `run.lock` or
status. `--random` is a real search and writes a job folder and `run.lock`, but rejects
`--status`/`--control`. CPU-only utility modes skip every GPU step. `--list-devices` performs only
step 3, including the key computation needed by `--json`, and exits before step 5.

### 1.4. Required verification in PR 1

The PR 1 test suite must cover at least:

- two processes selecting the same device: the second prints the busy error, exits 1, and creates no
  job folder, checkpoint, `run.lock` or `status.json`;
- the OS lock is tested with two real gramvanity processes, not with shell `flock`: the holder runs
  `--bench` or a bounded search; the contender selects the same `--device`, must exit 1 with the busy
  error and must leave no job folder or status. The same test runs on Windows and Linux;
- the lock is released after a normal exit, after `--tries`, after `--stop-after`, after Ctrl+C and
  after a hard kill (`SIGKILL`/`TerminateProcess`), and an immediate rerun succeeds;
- a crashed process leaves a readable diagnostic record but does not block the next run;
- an empty, partial or truncated lock metadata record is reported as `owner metadata unavailable`;
  the contender still exits busy, and metadata never changes the lock decision;
- two different devices use different lock files and run independently;
- the fallback key and its identical-GPU/index-order limitation are tested with a fake or stubbed
  device descriptor; a physical multi-GPU machine is not required for the deterministic part;
- CPU-only commands and `--list-devices` create no `data/` directory and take no lock;
- a busy GPU leaves no job folder behind;
- default CLI jobs are placed under `<app_root>/results/`, and an unwritable `<app_root>` produces a
  clear error with no fallback to a system directory;
- the verifier and any other child process do not inherit the lock handle (`O_CLOEXEC` or a
  non-inheritable handle); the verifier runs while the parent holds the lock and must not keep it
  after the parent exits;
- the lock file is never unlinked or renamed by normal code paths, and no PID/age heuristic is used;
- a first `status.json` write failure warns once, disables status, and does not stop the search; the
  UI adopts the job from `run.lock` and the process handle instead of killing it;
- an absent control file means no stop, a partial token is ignored and re-read, and the UI never
  creates the job folder or control file before C creates the folder;
- after a UI restart, a stale `run.lock` with a dead PID is not adopted, a recycled PID with a
  different process-creation token is not signalled, and a status file with a different `run` is
  ignored;
- a lock metadata line with a valid checksum is accepted, a line with a broken checksum, a partial
  line or a line from a previous owner is reported as `owner metadata unavailable` or as "may be
  stale", and none of these changes the busy decision;
- a non-ASCII `job_dir` or target `out` inside a checkpoint is rejected on resume before the job
  folder is created, and the checkpoint is not modified;
- a terminal status write is not overwritten by a later periodic write, and a failed initial write
  leaves status disabled with no terminal file.

The deterministic parts belong in `--selftest-det`; real two-process and GPU checks belong in
`opencl/tests/test_det.sh`. The owner runs the A/B performance gate separately; PR 1 does not run real
GPU benchmarks on its own.

### 1.5. Required verification in PR 2 (UI sidecar)

The UI suite must cover at least:

- `proc_start` round-trip on Windows (creation FILETIME) and Linux (`boot_id:starttime`), including
  a recycled PID and a reboot with a persisted instance record;
- adoption from an instance record, from a complete `run.lock`, and refusal when neither proves the
  identity; a missing, corrupt or partial `run.lock` never causes a signal;
- a live process with missing or stale `status.json`, and a terminal `status.json` with a dead
  process;
- two sidecars, two jobs, two devices: independent jobs run concurrently; the same device gets the
  busy error; the per-job claim prevents double control; one sidecar exiting does not stop the
  other's search;
- `--derive` is never present in a UI-built argv; only `--reveal` is used for phrase output;
- the bootstrap token is single-use and absent from the instance record, logs and access logs; the
  session cookie is `HttpOnly; SameSite=Strict`;
- a non-ASCII path is rejected before spawn, and a non-ASCII path that appears only in a checkpoint
  is rejected by C.

## 2. Job and UI state files

| File | Writer | Contains secrets | Purpose |
|---|---|---|---|
| `job.checkpoint` | C | **yes** (search key) | Resumable deterministic state; existing format, unchanged |
| `hit-*.txt` | C | **yes** (phrase in random mode, search key in deterministic mode) | Hit report; existing format, unchanged |
| `stop-*.txt` | C | **yes** in deterministic mode (search key) | Stop report; existing format, unchanged |
| `status.json` | C | no | Live machine-readable state for the UI; best effort, not a safety mechanism |
| `control-<unique>.txt` | Go | no | One word, `stop`; unique per UI launch; created after C creates the job folder |
| `run.lock` | C | no | Best-effort diagnostic snapshot of a real search: pid, process token, run, device, job, control |
| `ui-job.json` | Go, job folder | no | UI job specification, exact argv, owner `launch_id`; written after C creates the folder |
| `ui-job.lock` | Go, job folder | no | Per-job UI claim: OS file lock held by the controlling sidecar; never deleted |
| `ui-run-<launch_id>.json` | Go, `<app_root>/config/` | no | Per-sidecar instance record: UI pid/`proc_start`, port, launch ID, owned jobs; owner-only; no raw token |
| `gpu-<hash>.lock` | C, `<app_root>/data/locks/` | no | OS-level exclusive GPU lock plus diagnostic metadata; never deleted |
| `ui-<UTC>-<4hex>.log` | Go, `<app_root>/logs/` | no | stdout/stderr of the UI-managed search process |

`results/` and `data/` are never committed. Checkpoints, hit files, stop reports, `--dump` output and
`--reveal`/`--derive` stdout may contain seed phrases or the secret search key and must be treated
as private data. Lock metadata and logs never contain a phrase or a key.

`run.lock` is a small JSON snapshot:

```json
{"v":1,"pid":12345,"proc_start":"134000000000000000","run":"20261120T101500Z-7f3a91",
 "started":1760000000.1,"mode":"tg-wallet","form":"uq","net":"mainnet","device":0,
 "device_key":"uuid:0123456789abcdef0123456789abcdef",
 "gpu":"NVIDIA GeForce RTX 4070 Ti SUPER","job_dir":"D:/code/gramvanity/data/jobs/job-20261120-101500",
 "control":"D:/code/gramvanity/data/jobs/job-20261120-101500/control-a1b2c3.txt"}
```

C attempts to write it atomically after the GPU lock is held and the job folder exists, for every
real search, regardless of `--run-lock`. The writer uses a unique temporary name per process (for
example `run.lock.tmp.<pid>`) and replaces the target without fsync; two processes never share a
temporary name. A failed write prints one warning and does not stop the search; `run.lock` is
diagnostic. It removes it on a clean exit (completed or stopped) and leaves it after `failed` or a
hard kill as a trace; the terminal state is in `status.json` when status is available. `proc_start`
is an opaque OS process-creation token as a string (Windows `GetProcessTimes` creation
`FILETIME`; Linux `<boot_id>:<starttime>` from `/proc/<pid>/stat`, section 2.1). It is used only to
compare process identity after a UI restart, never to decide that the GPU lock is stale. `control`
is `null` when no control file was passed. `job_dir` and `control` are absolute for UI-started jobs
and preserve the spelling of explicit CLI paths otherwise.

A stale snapshot is harmless: readers may use it to find a candidate job, but it is not proof that
the PID is alive, that the run is the one they own, or that the GPU is free. The OS lock in
`data/locks/` is the only exclusion mechanism; the UI must verify pid + `proc_start` and, when
available, the `run` value before adopting a job or sending a signal.

### 2.1. Process identity and recovery

Files are not proof that a process exists. The operating system is the only source of truth for
process existence; `run.lock`, `status.json` and the UI instance record are diagnostics or hints.

| Question | Source of truth | Never sufficient |
|---|---|---|
| Is the C search alive? | OS process table or process handle | PID alone, `run.lock`, `status.json`, file age |
| Is this the same process? | pid + process-creation token, plus boot identity on Linux | PID alone |
| Is this the same run? | C `run` cross-checked in `run.lock`, `status.json` and the UI record | `run.lock` alone |
| Is the GPU free? | OS GPU lock | lock metadata, PID, file age |
| May this UI control the job? | per-job UI claim plus verified process identity | `ui-job.json`, `run.lock` |

`proc_start` is an opaque string:

- **Windows:** the `lpCreationTime` FILETIME from `GetProcessTimes` (100 ns units since 1601). It is
  absolute and survives a reboot.
- **Linux:** `<boot_id>:<starttime>`, where `boot_id` is the contents of
  `/proc/sys/kernel/random/boot_id` and `starttime` is field 22 of `/proc/<pid>/stat` (clock ticks
  since boot). The boot id prevents a matching PID/starttime pair from a previous boot from being
  accepted. Parse the stat line after the last `)` because the command name may contain spaces and
  parentheses.

Verification:

- **Windows:** `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, ...)`; add
  `PROCESS_TERMINATE` only when a signal is intended. Compare the creation FILETIME with the
  recorded value. Keep the handle for waiting and signalling: a handle pins the process object, so a
  recycled PID cannot redirect the signal.
- **Linux:** read `/proc/<pid>/stat`; reject a missing file, a zombie (`state Z`) and a mismatched
  `boot_id` or `starttime`. For signalling, open a pidfd first (`pidfd_open`), then read
  `/proc/<pid>` again and verify; send with `pidfd_send_signal`. If pidfd is unavailable, re-read the
  stat immediately before `kill` and accept the documented residual TOCTOU window; never signal a
  process group unless the recorded pgid also matches.

A PID is only an index. A recycled PID has a different creation token; the UI must treat it as a
different process and must not signal or adopt it. If the token cannot be read (permission, process
already gone, unsupported platform), the UI must not signal.

Matching a process to a job and a run:

- the UI instance record stores the job path, `launch_id`, the C `run` when observed, and the
  `pid`/`proc_start` captured at spawn;
- `run.lock` stores `run`, `pid`, `proc_start`, `job_dir` and `control`;
- `status.json` stores `run` and `pid`;
- every value that is present must agree. A mismatch means stale or foreign data: ignore it for
  control.

Recovery matrix:

| Situation | Decision |
|---|---|
| Instance record and a live process with a matching token | May adopt; claim the job first (section 2.2) |
| Complete `run.lock`, no instance record, live process with a matching token | May adopt read-only; control only after claiming and verifying a second time |
| `run.lock` missing, corrupt or partial | Use the instance record; without it there is no proof: show `unknown`, do not signal |
| Process alive, `status.json` missing or stale | Treat as running; status is optional; use the process identity and the log |
| `status.json` says terminal, process alive | Status is stale; process identity wins; do not kill |
| `status.json` exists, process gone | Overlay the terminal state when its `run` matches; otherwise `process_gone`; never edit the file |
| Recycled PID or token mismatch | Not ours; no adoption, no signal |
| Zombie on Linux | Not running for control purposes; no signal |

The UI distinguishes its own process from a foreign one by the recorded `pid` + `proc_start` (and
boot id on Linux), the C `run`, and the job path/control path. A coincidental PID reuse fails the
creation-token check. A file that merely mentions a PID is not evidence.

### 2.2. Multiple UI instances and ownership

The installation root is shared; the UI process is not a singleton. Two sidecars may run at once,
including on different GPUs. State is split by scope:

| Scope | Data | Location |
|---|---|---|
| Installation | GPU locks, job folders, logs, settings and presets | `data/locks/`, `data/jobs/`, `logs/`, `config/` |
| Sidecar instance | `launch_id`, UI pid/`proc_start`, port, owned jobs | one instance record per sidecar |
| Job | spec, control, status, `run.lock`, checkpoint, hits | `<job>/` |
| Run | C `run`, pid/`proc_start`, device, control | `run.lock`, `status.json` |

Approved file names: `config/ui-run-<launch_id>.json` for the per-sidecar instance record and
`<job>/ui-job.lock` for the per-job UI claim. The unsuffixed `config/ui-run.json` is never used.

Multi-instance CLI semantics (`gramvanity-ui`):

- **Default / `--open`**: if a live sidecar instance from this root already exists (verified by OS
  `pid` + `proc_start`), opens `http://127.0.0.1:<port>/` in the browser (reusing any existing
  browser session cookie; raw tokens are never stored on disk or replayed) and exits 0. If no live
  sidecar is running, starts a new instance on an ephemeral `127.0.0.1` port.
- **`--instance`**: always starts a new independent sidecar on an ephemeral `127.0.0.1` port with
  its own `launch_id`, its own `config/ui-run-<launch_id>.json` record, and a fresh single-use
  bootstrap token (for multi-GPU concurrent searches); opens the browser unless `--no-open` or
  `--background` is set.
- **`--stop`**: cleanly stops all live sidecar instance(s) belonging to this installation root
  (verified by OS `pid` + `proc_start`) **without** stopping any running C search process (searches
  survive sidecar exit and can be adopted later).
- **`--list-instances`**: lists live verified sidecar instance records (launch ID, PID, port,
  started time) without printing any tokens.

Ownership rules:

- any sidecar may list and read any job;
- control (stop, resume, merge) requires the per-job claim: open `<job>/ui-job.lock` and take a
  non-blocking exclusive OS lock, then hold it while the job is controlled and release it on UI exit
  or when the job reaches a terminal state;
- if the claim is held by a live sidecar, other sidecars show the job read-only and do not signal;
- after a crash the OS releases the claim; a new sidecar may take it only after verifying the C
  process identity as in section 2.1;
- the claim file is never deleted; the OS lock, not the file, is the exclusion mechanism.

Independent GPUs: jobs on different `device_key` values use different GPU locks and different job
folders and may run concurrently. The same GPU: the second C exits 1 with the busy error; the UI
shows the error and does not retry or fall back. Sidecar exit does not kill C: C is spawned without
a kill-on-close job object, so a search survives a UI restart and can be adopted.

### 2.3. Spawn and recovery sequence

1. `preparing`: choose `job_id`, `job_dir`, `launch_id` and the control/status/checkpoint paths;
   build argv without secrets; write the instance record atomically with `state=preparing`,
   `job_dir`, `argv` and `created`. The job folder is not created.
2. `spawned`: spawn C with `--out <job_dir>`, `--status <job_dir>/status.json` and
   `--control <job_dir>/control-<launch_id>.txt`. Immediately after a successful spawn, record
   `pid` and `proc_start` in the instance record (atomic replace), before waiting for any file.
3. `running`: after the job folder appears, write `<job>/ui-job.json` (no secrets) and acquire
   `<job>/ui-job.lock`; when `run.lock` or `status.json` appears, record `run` and set
   `state=running`.
4. `stopping`: on a user stop, write `stop` after the folder exists and wait for `stopped` or exit.
5. `exited`: record the exit code and terminal state; release the claim. A clean exit may remove the
   instance record; a stale record is ignored by the liveness rules.

Failure windows:

| Window | State | Recovery |
|---|---|---|
| Spawn returns an error | `failed/spawn_error` (UI-only) | No C process; no job folder expected; record the error |
| C started, sidecar died before step 2 | `preparing` without pid | If `run.lock` has pid + token and the process is live, adopt read-only and claim; otherwise `unknown`, never signal |
| C exited before the first status write | `exited` or `process_gone` | Use the exit code when the sidecar is alive; after a restart verify the process is gone and overlay `process_gone`; checkpoint and hits remain |
| Initial `status.json` write failed | `running` without status | C continues; use `run.lock` and the process identity; missing status is not a failure |
| Sidecar died while C runs | `unknown` in the old record | The new sidecar scans jobs, verifies identity, claims and adopts |

The state names here are internal to the UI. User-facing states and reasons remain those in
section 3.1; `spawn_error` is a UI overlay, not a C `status.json` reason.

## 3. `status.json` (version 1)

C writes; Go reads. The contract is versioned and additive: readers ignore unknown fields. It never
contains the phrase, the search key, the signing key or any private key.

```json
{
  "v": 1,
  "ts": 1760000000.123,
  "run": "20261120T101500Z-7f3a91",
  "pid": 12345,
  "state": "searching",
  "reason": null,
  "message": "",

  "job_dir": "D:/code/gramvanity/data/jobs/job-20261120-101500",
  "mode": "tg-wallet",
  "form": "uq",
  "net": "mainnet",
  "power": 65,
  "threads": 8,
  "device": 0,
  "gpu": "NVIDIA GeForce RTX 4070 Ti SUPER",
  "opencl": "OpenCL 3.0 CUDA",
  "verify": true,

  "phrases": "12345678",
  "rate": 405123.4,
  "hits": 2,
  "verified": 2,
  "skipped": 0,

  "index": "123456789",
  "confirmed": "123400000",
  "start": "0",
  "end": null,
  "pct": null,
  "checkpoint": "D:/.../job.checkpoint",
  "checkpoint_age_s": 4,

  "expected_phrases": 26000000,
  "chance": 0.37,
  "priority": "normal",
  "targets_gen": 0,
  "reload_seq": 0,
  "reload_error": "",

  "targets": [
    {
      "id": "HELLO",
      "label": "HELLO",
      "hits": 1,
      "count": "1",
      "done": true,
      "expected": 26000000,
      "probability": 3.8e-8
    }
  ],
  "targets_truncated": false,

  "recent_hits": [
    {
      "index": "123456789",
      "uq": "UQ...",
      "eq": "EQ...",
      "targets": ["HELLO"],
      "verified": true,
      "saved": true,
      "file": "hit-HELLO-123456789.txt",
      "files": ["hit-HELLO-123456789.txt"],
      "files_truncated": false,
      "files_path_truncated": false,
      "ts": "2026-11-20T10:15:00Z"
    }
  ]
}
```

Field rules:

- `v` only grows. Changes inside `v: 1` are additive.
- `ts` is Unix epoch seconds with millisecond resolution. `started` in `run.lock` uses the same
  clock. The C monotonic clock is used for internal measurements, not for these fields.
- `run` is generated by C after the GPU lock is held and before `run.lock`/`status.json`
  (`YYYYMMDDTHHMMSSZ-<6 hex>`), and is unique per process. It is the same value in `status.json` and
  `run.lock`. The UI treats it as an opaque string and uses a separate `launch_id` for the control
  filename; it must not assume the two are equal.
- The control path is chosen by the UI before spawn and is unique per launch, for example
  `<job>/control-<launch_id>.txt`. It is stored in the instance record; the C-generated `run` is
  recorded there once observed in `status.json` or `run.lock`. The control filename does not have to
  contain `run`; the association is explicit in the instance record and in the `run.lock` snapshot.
  This keeps C as the only authority for `run` while still preventing a previous launch's `stop` from
  being seen by a resume.
- 64-bit counters and indices are decimal strings: `phrases`, `index`, `confirmed`, `start`, `end`
  and `targets[].count`. `null` means "not applicable". This avoids JavaScript precision loss above
  2^53. Small counters (`hits`, `verified`, `skipped`, `pid`, `device`) and all rates,
  probabilities and percentages stay JSON numbers.
- `state` is one of `starting`, `searching`, `stopping`, `stopped`, `completed`, `failed`.
  `reason` is `null` or one of `control`, `signal`, `tries_exhausted`, `stop_after`,
  `all_targets_done`, `index_exhausted`, `gpu_error`, `io_error`, `usage_error`,
  `internal_error`. These are the reasons C can observe. `hard_kill` and `process_gone` are
  UI-supervisor reasons stored in the UI's own state, not in `status.json`; the UI overlays them for
  display and never edits a C file. `bench` is not a status state: `--status` is rejected with
  `--bench`.
- `message` is a short human-readable explanation in the run language (`--lang`); it is empty
  unless there is something to say. It never contains a phrase or a key.
- `phrases`, `hits`, `verified` and `skipped` are job totals, including work restored from a
  checkpoint. `hits` counts unique saved addresses, `verified` counts hits that passed the CPU
  re-derivation and, when enabled, the independent verifier; with `--no-verify` it reflects the
  CPU check only. `skipped` counts ambiguous phrases rejected before saving. `verified` can be
  greater than `hits`: the current code increments `verified` after a successful check even when
  writing the hit file fails, while `hits` (and target counts) only advance when a file was saved.
  This is the existing counter semantics, preserved on purpose.
- `priority` is the currently active OS process priority (`below`, `normal`, `above`, `high`).
- `targets_gen` and `reload_seq` (unsigned integers) plus `reload_error` (empty on success)
  report live target hot-reload state when `--targets-file` is active.
- `rate` is measured over a rolling window of about 30 seconds (or since the start of the run if it
  is younger), using the same phrase counter as the CLI progress line. It may be `0` until the first
  window is available. `expected_phrases` is `expected_tries_remaining()` for the targets that are
  not done yet; `chance` is `1 - exp(-phrases / expected_phrases)`. `chance` and
  `expected_phrases` are `null` when the CLI progress line would print "all targets reached" or
  "no possible hit remains" instead of a percentage. Both are approximate: they use the same
  per-target probability model as the CLI and do not compute an exact union of overlapping
  patterns.
- `index` is the verified search boundary (`det.s1_next`), `confirmed` is the resume point
  (`det.next`), `start` is the range start, `end` is the range end or `null`, and `pct` is
  `100 * (index - start) / (end - start)` when `end` is known and greater than `start`; otherwise
  `pct` is `null`. For one-stage modes `index` and `confirmed` are equal; for `ton-24`, `index` can
  be ahead of `confirmed` while stage-2 survivors are being decided. This is the same meaning as in
  the CLI progress line.
- `checkpoint_age_s` is the age of the last successful checkpoint save, or `null` before the first
  successful save or when no checkpoint is configured.
- `targets` has at most 64 entries; `targets_truncated` says whether more targets exist.
  `targets[].expected` is the expected phrases per hit (`1 / probability`) and is `null` for an
  impossible target. `targets[].hits` is the same counter the CLI uses; `targets[].count` is a
  decimal string because the limit is a 64-bit value.
- `recent_hits` has at most 8 entries, newest first. `file` is the primary hit file or `null`; a
  `null` with `files_path_truncated: false` means nothing was saved, a `null` with
  `files_path_truncated: true` means the hit was saved but the primary path is not representable.
  `files[]` lists the stored files of the hit, with `file` first. A path inside `job_dir` is a
  basename; a path outside `job_dir` is absolute. At most 8 paths are stored per hit.
  `files_truncated` is defined verbatim as `n_written > 8` — the limit on the number of written hit
  files, not "the files did not fit the list": `files[]` may contain every representable path while
  `files_truncated` is `true`, when some written paths were skipped by length. `files_path_truncated`
  is `true` when at least one successfully written file has a path representation (after the
  basename rule) that does not fit the 300-byte limit together with its NUL; a long path is skipped,
  never truncated, and the flag is independent of `files_truncated`. `ts` is ISO 8601
  UTC. No phrase or key is ever included.
- Writes are atomic and do not fsync (`durable=0`). The temporary name is unique per process (for
  example `status.json.tmp.<pid>`), so two writers never share a temp file. On Windows the replace
  retries transient sharing violations a few times before giving up. The default interval is
  2000 ms, overridable with `--status-interval`. The parent directory must already exist (the UI
  uses the job folder). If a write fails after those retries, C prints one warning to stderr and
  disables status for the rest of the run; the search continues. This includes the initial
  `starting` write: there is no separate fatal path. In that case no `status.json` exists, or a
  previous run's file remains; the UI must compare `run`/pid and fall back to `run.lock` and the
  process handle. It must not kill a live search just because status is missing. If status was
  disabled after a successful initial write, the last file may remain `starting` or `searching`;
  the UI treats it as stale and overlays its own terminal state.
- Status begins only after the GPU lock is held, the job folder exists and the `run.lock` snapshot
  has been attempted. Errors before that point (bad argv, usage error, busy GPU, unwritable job
  folder) do not create a status file; the UI sees the process exit and stderr/log. `--status` is
  accepted only for a normal deterministic search, not for `--bench`, `--dump`, `--random`,
  `--list-devices` or a CPU-only utility mode.
- Every terminal exit after status initialization writes a terminal state when status is still
  enabled. Normal completion, `--tries`, `--stop-after`, control stop and signals go through
  `status_finalize()`. A fatal error goes through a separate `die()` hook that writes
  `state=failed`, keeps the reason and message, does **not** write a stop report, and exits with
  code 1. A `die()` site that knows the cause sets `gpu_error`, `io_error` or `usage_error`;
  otherwise the reason is `internal_error` (startup self-test failure is `gpu_error`). The fatal
  writer uses a preallocated minimal record and does not take `hit_lock`, `stat_lock`,
  `checkpoint_lock` or `finish_lock`, so a fatal error inside a critical section cannot deadlock the
  status hook. The hook is registered through a function pointer, so `platform.c` does not include
  `status.h`. A hard kill cannot be written by C: the UI supervisor records `failed/hard_kill` in
  its own state, and `status.json` may still say `searching` or be absent.
- All writes are serialized by `status_lock`. The writer checks a `status_finalized` flag under that
  lock: a periodic write never starts after a terminal write, and a terminal write waits for an
  in-flight periodic write and then replaces it. The stop path writes `stopping` first and
  `stopped` last; the fatal path writes `failed` once. This is what prevents a periodic writer from
  overwriting a terminal state.
- A terminal attempt sets `status_finalized` even when the write fails, then disables status; no
  later writer may overwrite the file. If the initial write failed, status is disabled before the
  fatal hook is registered, so a startup self-test failure produces no `status.json`. In that case
  the UI sees exit code 1 and stderr and must not claim that a terminal status was written.
- The guarantees are deliberately narrow: C attempts a terminal write after a successful
  initialization while status remains enabled, and never writes a terminal state twice.
  `status.json` is best effort. `hard_kill`, `process_gone` and `spawn_error` are UI overlays in the
  UI's own state, not C writes.

### 3.1. Completion state mapping

| Existing C exit path | `state` | `reason` | Notes |
|---|---|---|---|
| `range complete` (`--tries`/known end) | `completed` | `tries_exhausted` | Exit code 0; checkpoint and stop report are written as before |
| `all target counts reached` | `completed` | `all_targets_done` | Exit code 0 |
| `stopped by --stop-after` | `stopped` | `stop_after` | Checkpoint saved; exit code 0 |
| Ctrl+C / `SIGTERM` | `stopped` | `signal` | Checkpoint saved; exit code 0 |
| Windows console close | `stopped` | `signal` | `message` is `console closed`; if the OS kills the process first, the UI records `hard_kill` |
| `index space exhausted` (`ton-24` without end) | `completed` | `index_exhausted` | Exit code 0 |
| Control file contains `stop` | `stopped` | `control` | Same save-and-stop path; exit code 0 |
| Fatal `die()` after status init | `failed` | `gpu_error`, `io_error`, `usage_error` or `internal_error` | Exit code 1; no stop report. Startup self-test failure is `gpu_error` |
| Busy GPU lock before any job artifact | — | — | No status, no job folder, no `run.lock`, no checkpoint; busy error on stderr; exit code 1 |
| Other lock error (permissions, I/O, OS failure) | — | — | No status, no job folder, no `run.lock`, no checkpoint; path and OS error on stderr; exit code 1 |
| Job folder creation failure after the lock | — | — | No status; lock released; exit code 1 |
| Initial `status.json` write failure | — | — | One warning; status disabled; search continues; `run.lock` may exist |
| Bad argv / usage error before status init | — | — | No status file, no job folder, no GPU lock; exit code 1 |
| `--bench` finishes or has no batch | — | — | No status/control; exit code 0, unchanged stdout |
| `--dump` reaches its limit | — | — | No status/control; exit code 0 |
| `--random` terminates | — | — | No status/control; job folder and `run.lock` as a real search; no checkpoint |
| Hard kill (`TerminateProcess`, `SIGKILL`) | `failed` | `hard_kill` | UI overlay in its own state; Go never writes `status.json`; the file may still say `searching` or be absent |
| Process disappears without a terminal status | `failed` | `process_gone` | UI overlay in its own state; `status.json` is not edited |

`--bench` and `--dump` still take and release the GPU lock, but they do not create a job folder,
`run.lock`, `status.json` or a control file. Existing exit codes are not changed.

## 4. CLI flags used by the UI

New flags are opt-in; the GPU lock is not a flag. `--status`, `--status-interval`, `--control`,
`--pattern-info`, `--json`, `--verify` and the `<job>/run.lock` snapshot are implemented in PR 1
(section 10 tracks all stages). Without the new flags, a single CLI run keeps its search behavior,
file formats and exit codes, except for the two owner-approved additions: a real search always
takes the OS GPU lock and writes a `<job>/run.lock` diagnostic snapshot.

| Flag | Default | Meaning |
|---|---|---|
| `--status PATH` | off | Write `status.json` v1 to this explicit path. There is no default path. Valid only for a normal deterministic search (including `--resume`); rejected with `--bench`, `--dump`, `--random`, `--list-devices` and CPU-only utility modes. |
| `--status-interval MS` | 2000 | Status write period, integer 100..3600000; rejected without `--status`. |
| `--control PATH` | off | Poll this file at the start of each loop iteration; explicit path only. Supports `stop`, `power <1..100>`, `priority <below\|normal\|above\|high>`, and `reload <seq>`. C only reads it and never creates it. Same mode restrictions as `--status`. The path must normalize (GetFullPathNameA) to a local drive-letter path on a local drive; UNC/device-namespace paths and mapped-remote drives are rejected fail-closed at init. Local paths outside the job folder remain allowed. |
| `--targets-file PATH` | off | Pre-registered local ASCII file (`gramvanity-targets` v1 text format) read on `reload <seq>` over `--control` for zero-downtime target hot-reload without restarting compute workers; requires `--control` and uses the same V1 fail-closed path policy. |
| `--priority LEVEL` | `normal` | OS process scheduling priority (`below`, `normal`, `above`, `high`; never `realtime`). Can also be changed live via `priority <level>` over `--control` (`POST /api/v1/search/priority`). |
| `--run-lock` | accepted no-op | Kept for CLI compatibility. It neither enables nor disables the OS GPU lock or the best-effort `<job>/run.lock` snapshot. |
| `--pattern-info` | off | Print the CPU-only target estimate as JSON and exit; no GPU, no job folder, no checkpoint, no `run.lock`, no GPU lock. |
| `--json` | off | JSON output for `--list-devices`, `--checkpoint-info`, `--reveal` and `--derive`; usage error with other modes. `--pattern-info` always emits JSON and treats `--json` as a no-op. |

Mode matrix for `--status`/`--control`:

| Mode | `--status` and `--control` |
|---|---|
| Normal deterministic search, including `--resume` | allowed |
| `--bench`, `--dump`, `--random` | rejected, not ignored |
| `--list-devices` | rejected |
| CPU-only utility modes (`--selftest-det`, `--checkpoint-info`, `--checkpoint-fix`, `--checkpoint-merge`, `--in`, `--reveal`, `--derive`, `--pattern-info`) | rejected |

`--status-interval` without `--status` is a usage error. `--status` and `--control` paths may be
explicit and outside the job folder; the UI always places them inside the job folder. C does not
create the control file or its parent directory.

Existing flags the UI passes explicitly: `--mode`, `--form`, `--net`, `--suffix`, `--prefix`,
`--ignore-case`, `--match`, `--all-patterns`, `--count`, `--power`, `--threads`, `--device`,
`--verify`/`--no-verify`, `--out`, `--resume`, `--tries`, `--checkpoint`, `--checkpoint-interval`.
The UI never passes `--random` in v1: random mode has no checkpoint, so there is no resume and no
reveal by index. The CLI keeps `--random`.

UI controls map to flags and commands as follows:

| UI control | CLI flag or command |
|---|---|
| Mode, form, network | `--mode`, `--form`, `--net` |
| Prefix / suffix patterns | `--prefix`, `--suffix`; additional target blocks use `--target` |
| Ignore case, match mode, all patterns | `--ignore-case`, `--match` (`and` or `or`), `--all-patterns` |
| Hits per target | `--count` |
| Power limit | `--power` |
| CPU threads, GPU device | `--threads`, `--device` |
| Verification | `--verify` / `--no-verify` |
| Job folder | `--out` |
| Resume | `--resume` |
| Stop after N phrases | `--tries` |
| Checkpoint path and period | `--checkpoint`, `--checkpoint-interval` |
| Live status | `--status`, `--status-interval` |
| Stop control | `--control` |
| GPU exclusivity | automatic per-device OS lock; no flag |
| Pattern estimate | `--pattern-info` |
| Device list | `--list-devices [--json]` |
| Checkpoint summary | `--checkpoint-info FILE [--json]` |
| Reveal | `--reveal FILE INDEX [--json]`; `--derive` is CLI-only and is not used by the UI (its `KEY` argument is the secret search key) |
| Activation | `w5addr activate --phrase -` (stdin) |

A typical spawn (one target, deterministic, resumable):

```bash
./gramvanity --mode tg-wallet --form uq --net mainnet \
  --suffix HELLO --count 1 --power 65 --device 0 \
  --out D:/code/gramvanity/data/jobs/job-20261120-101500 \
  --status D:/code/gramvanity/data/jobs/job-20261120-101500/status.json \
  --status-interval 2000 \
  --control D:/code/gramvanity/data/jobs/job-20261120-101500/control-a1b2c3.txt
```

The UI does not create `--out`; C creates it only after taking the GPU lock. The UI never puts a
phrase, a search key or a private key into argv. Arguments are built as a list, not as a shell
string, and paths are validated before spawn.

### 4.1. `--pattern-info`

`--pattern-info` always prints JSON, even without `--json`:

```json
{
  "ok": true,
  "v": 1,
  "mode": "tg-wallet",
  "form": "uq",
  "net": "mainnet",
  "targets": [
    {
      "id": "t1",
      "label": "HELLO",
      "prefix": [],
      "suffix": ["[a-z_]HELLO"],
      "ignore_case": false,
      "match": "and",
      "possible": true,
      "probability": 3.8e-8,
      "expected": 26000000
    }
  ],
  "combined_expected": 26000000
}
```

- It does not initialize the GPU, create a job folder or checkpoint, take the GPU lock, or write
  `run.lock` or `status.json`. `--json` is not required and has no effect with this mode.
- The implicit target is created here as it is for a normal `--suffix`/`--prefix` run. `prefix` and
  `suffix` contain the pattern strings exactly as parsed from the command line, not a normalized
  expansion of character classes. `id` is the resolved file-safe identifier (`t1`, `Pasha`), and
  `label` is the UTF-8 user label.
- The following flags are rejected when they are explicitly present, even if their value equals a
  default: `--resume`, `--status`, `--status-interval`, `--control`, `--run-lock`, `--bench`,
  `--dump`, `--list-devices`, `--random`, `--tries`, `--stop-after`, `--start-offset`, `--out`,
  `--checkpoint`, `--checkpoint-interval`, `--checkpoint-info`, `--checkpoint-fix`,
  `--checkpoint-merge`, `--in`, `--reveal`, `--derive`, `--selftest-det`. `--json` is accepted as a
  no-op. The implementation must track whether a flag was actually supplied; a default value alone
  must not trigger the error.
- `possible` is `true` when every prefix pattern of the target can match: the first character after
  the form tag is always A, B, C or D, and the current `pattern_possible()` checks exactly that.
  Suffix patterns are syntax-checked but are always treated as possible by the current matcher; the
  JSON does not claim a stricter suffix analysis that the engine does not perform. If a prefix is
  unreachable, the command still returns valid JSON with `possible: false`; it does not call
  `die()`.
- `probability` is the approximate per-phrase hit probability from `target_probability()`, and
  `expected` is `1 / probability` or `null` when probability is zero. `combined_expected` is the
  approximate expected phrases until the first hit across all targets, or `null` when no target can
  hit. It uses the same independent-probability model as the CLI progress line; it does not compute
  an exact union of overlapping patterns. The field name is kept for the UI, but the value is an
  estimate, not a mathematical guarantee.
- A syntax error remains an ordinary `die()`: exit 1 and a localized message on stderr. The UI shows
  that text as-is. `--pattern-info` is not a run: it never creates data directories.

### 4.2. JSON modes of existing commands

| Command | Shape |
|---|---|
| `--list-devices --json` | `{"v":1,"devices":[{"index":0,"name":"...","version":"...","compute_units":66,"device_key":"uuid:...","lock_file":"gpu-....lock"}]}` |
| `--checkpoint-info FILE --json` | checkpoint summary; see below |
| `--reveal FILE INDEX --json` | `v`, `mode`, `index`, `phrase`, `pub`, `spub`, `uq`, `eq`, `net` |
| `--derive KEY INDEX --json` | CLI only; not a UI mode. `KEY` is the secret search key, so argv exposes it |

`--list-devices --json` enumerates devices without taking the GPU lock, creating data or writing a
status. `compute_units` is the same value as the human line. `device_key` is the canonical key text
from section 1.2 (`uuid:`, `pci:` or `fallback:`), and `lock_file` is its basename
(`gpu-<32 hex>.lock`). There is no `busy` field: determining it would require taking the lock, which
the listing must not do. The UI learns busy from the spawn error. An empty list is valid
(`{"v":1,"devices":[]}`) and exits 0; this mode creates no `data/` directory.

`--checkpoint-info FILE --json`:

```json
{
  "v": 1,
  "mode": "bip39-12",
  "form": "uq",
  "net": "mainnet",
  "job_dir": "D:/code/gramvanity/results/job-20261120-101500",
  "start": "0",
  "next": "123400000",
  "s1_next": "123400000",
  "end": null,
  "done": "123400000",
  "unique_hits": "2",
  "verified": "2",
  "targets": [
    {
      "id": "t1",
      "label": "HELLO",
      "count": null,
      "hits": "1",
      "out": null,
      "ignore_case": false,
      "match": "and",
      "all_patterns": false,
      "prefix": [{"pattern": "A", "hits": null}],
      "suffix": [{"pattern": "[a-z_]HELLO", "hits": "1"}]
    }
  ]
}
```

- `end` is `null` when the checkpoint has no range limit; `start`, `next`, `s1_next`, `done`,
  `unique_hits`, `verified`, target `hits` and non-null pattern `hits` are decimal strings because
  they are 64-bit values.
- `net` is always `mainnet` or `testnet`; for non-tg modes it is `mainnet` unless the checkpoint
  explicitly stores testnet (which the current parser rejects for those modes).
- `form` is `uq`, `eq`, or `both`. `job_dir` and target `out` are `null` when the checkpoint does not store
  them. `count` is `null` for an unlimited target.
- `prefix` and `suffix` are separate arrays in checkpoint order. Each entry has the saved pattern
  string and its per-pattern hit counter, or `hits: null` when per-pattern counters were not stored.
  These are the same values as the human `--checkpoint-info` output.
- `--checkpoint-info` is CPU-only: no GPU lock, no job folder, no status, no checkpoint changes.

`--reveal` and `--derive` use the same shape:

```json
{"v":1,"mode":"tg-wallet","index":"123456789","phrase":"...","pub":"<64 hex>",
 "spub":"<64 hex>","uq":"UQ...","eq":"EQ...","net":"mainnet"}
```

`spub` is the tg-wallet signing public key (words 13-24), matching the human `signing public key`
line; it is `null` for other modes. `index` is a decimal string. `--reveal` takes `net` and `mode`
from the checkpoint and rejects a conflicting `--net`; a conflicting `--mode` is not rejected — the
checkpoint's mode silently wins (existing CLI behavior, kept in v1). `--derive` takes them from the
command line. Human-readable output of these commands does not change.

The UI never invokes `--derive`. Its `KEY` argument is the 64-hex secret search key and would be
visible in the process list, the UI log and any crash dump. The only phrase path in the UI is
`--reveal` on a checkpoint: the secret is read from the checkpoint file, not from argv. `--derive`
remains available for manual CLI use.

JSON `phrase` is a secret: it is returned only for an explicit reveal action, with `no-store`,
never logged, never stored in browser storage, and never placed in a URL. Activation uses stdin, not
argv (see section 6).

## 5. Control and stop protocol

1. The UI writes one short command (at most 64 bytes, case-insensitive, ending with a newline) to
   the control file using atomic temporary-file replacement:
   - `stop` — graceful save-and-stop;
   - `power <1..100>` — adjust GPU/CPU duty cycle live;
   - `priority below|normal|above|high` — adjust OS process priority live (`realtime` is rejected);
   - `reload <uint64_seq>` (where `<seq> >= 1`) — hot-reload the target table from the
     pre-registered `--targets-file` path without restarting GPU kernels (reports result in
     `status.json` `targets_gen`, `reload_seq`, and `reload_error`; invalid payloads are rejected
     non-fatally while keeping the previous target set active).
   The UI does not create the job folder or the control file before C creates the folder. It writes
   `stop` only after the folder exists; an early stop request is kept in UI memory and written once
   the folder appears, or dropped if the process exits first.
2. C checks the file at the start of each search-loop iteration (about 4 times per second) with a
   `stat` and a read of at most 64 bytes. An absent file means no stop. A partial or unknown token is
   ignored and re-read on the next iteration.
3. C sets `state=stopping`, finishes the current batch, saves the checkpoint, writes
   `state=stopped`, and exits with code 0. The reaction is identical to Ctrl+C. If status is
   disabled, the save-and-stop path still runs; only the terminal status write is skipped.
4. The UI waits for `stopped` and process exit for up to 20 seconds. When status is unavailable or
   was disabled, it waits for process exit and treats exit code 0 on the save-and-stop path as
   `stopped`; it must not report `hard_kill` before the timeout. Escalation is:
   - **Windows:** keep the process handle from spawn, or reopen with
     `PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE` (add `PROCESS_TERMINATE` only for the kill),
     compare the creation FILETIME with the recorded token, then call `TerminateProcess` on that
     handle. A handle pins the process object, so a recycled PID cannot receive the signal.
   - **Linux:** open a pidfd, re-read `/proc/<pid>/stat`, compare `boot_id` + `starttime` (and the
     pgid before a group signal), then send `SIGTERM` with `pidfd_send_signal` and wait up to 5
     seconds for the process to exit. `SIGTERM` uses the existing save-and-stop route. If it does
     not exit, verify the identity again and send `SIGKILL`. If pidfd is unavailable, re-read the
     stat immediately before `kill`; signal only the verified PID, never a group unless the pgid
     matches. The residual TOCTOU window is documented.
   Before every signal the identity is verified again. After a UI restart there is no inherited
   handle: reopen and verify as above. If the identity cannot be verified (permission, missing
   `/proc`, zombie, token mismatch), the UI must not signal; it reports `cannot safely stop` and
   leaves the job running. A hard kill is recorded in the UI's own state as `failed` with reason
   `hard_kill` only after the verified `SIGKILL`/`TerminateProcess` step, together with the warning
   that work since the last checkpoint may be lost (resume is still possible from that checkpoint).
   The UI does not write `status.json`.
5. C never deletes the control file. The UI deletes old control files only when it deletes the job.
   A resume gets a new unique control path, so a stale `stop` from a previous launch cannot stop the
   new process. Rewriting `stop` in the same file is idempotent.

The signal path (`SIGINT`, `SIGTERM`, Windows console events) uses the same save-and-stop route as a
control stop. The fatal path is different: `failed`, exit code 1, no stop report.

## 6. Security

- Bind only to `127.0.0.1` on an ephemeral port. No remote access, no UPnP, no port forwarding.
- Use two tokens. A one-time **bootstrap token** (32 CSPRNG bytes, base64url) is accepted only in the
  initial `?t=...` URL, has a short TTL (60 seconds) and is invalidated on the first successful
  exchange. The server answers with `302` to a clean URL, `Cache-Control: no-store` and
  `Referrer-Policy: no-referrer`, and sets a separate **session token** (32 CSPRNG bytes) in a cookie
  with `HttpOnly; SameSite=Strict; Path=/`. The cookie has no `Secure` flag because the UI is
  loopback HTTP; it is never sent off-host. The bootstrap token is single-use, so a copy left in
  browser history, a terminal scrollback or a proxy log cannot be replayed after the exchange.
  Compare tokens in constant time. Do not persist either token on disk; an instance record stores no
  raw token, and a sidecar restart generates a new bootstrap token and prints a new URL.
- Validate `Host` against `127.0.0.1:<port>` or `localhost:<port>` (anti-DNS-rebinding) and `Origin`
  against the exact loopback origin for every state-changing request. The bootstrap request carries
  the token in the query string; access logs, if any, omit the query string and never contain the
  token.
- UI instance records, logs and any temporary file are owner-only (section 1.1). The UI never
  loosens the permissions C sets on job files. On Windows the owner-only DACL is best effort; if it
  cannot be applied, the UI warns and documents that another local user may read the file. The
  instance record contains no phrase, no search key and no raw token.
- CSP `default-src 'self'`, no inline scripts or `eval`, no CDN, no external fonts, no CORS, no
  telemetry, no auto-update, no accounts, no cloud calls. Assets are embedded in the binary and
  work offline.
- `no-store` on reveal and activation responses. Request bodies are not logged. The phrase is never
  placed in a URL. `Referrer-Policy: no-referrer`.
- The UI activates only through `w5addr activate --phrase -` (stdin), never through argv; the CLI
  keeps its existing `--phrase` option for manual use. The activation endpoint does not return the
  phrase.
- The phrase is never written to `status.json`, `run.lock`, `data/locks/*`, the UI log,
  `ui-job.json`, the instance record, settings, presets, localStorage, sessionStorage, IndexedDB,
  telemetry or headers. `--reveal` prints it to stdout only in a separate process; the UI captures
  that output in memory and does not log it. The UI never calls `--derive`, whose key argument would
  be visible in argv and in the process list.
- Reveal requires an explicit user action, is rate-limited and is never prefetched. The modal drops
  the phrase when closed; the UI does not create new on-disk copies. Existing checkpoints, hit files
  and stop reports remain the only files C writes that can contain a phrase or the search key; the
  UI does not create additional copies.
- QR codes encode only an address or a `ton://transfer/...` request, never a phrase. Clipboard
  actions are explicit; the UI warns that other applications can read the clipboard.
- An unverified hit is shown with a red **DO NOT USE** banner until the independent verifier
  confirms it. Without `verify-go/w5addr`, hits cannot be treated as checked.
- `<app_root>/logs/ui-*.log` contains only what the search process prints to stdout/stderr. The
  search itself does not print the phrase; `--reveal`/`--derive` are separate utility runs and must
  not be wired into the log.
- The UI treats `data/`, `results/`, checkpoints, hit files and stop reports as private. It does
  not upload them, include them in diagnostics, or expose them outside the application root.

## 7. Limitations in v1

- **One installation = one GPU-lock scope.** All processes from the same application root share
  `<app_root>/data/locks/`; within it, each selected device has its own lock file. A second search on
  the same GPU exits with code 1 before creating a job folder. Two independent installations do not
  coordinate, even on the same machine; a machine-wide lock is not implemented. Different OS users
  that can open the same installation's lock file do coordinate through it; if they cannot, the run
  fails closed rather than running unlocked.
- **One job = one GPU.** The UI does not split a job across devices. Different devices use different
  lock files and may run independently. Another application using the GPU is not detected; the OS
  lock coordinates gramvanity processes only.
- **Fallback device identity is not always physical.** UUID and PCI keys are preferred. If a driver
  exposes neither `cl_khr_device_uuid` nor `cl_khr_pci_bus_info`, or returns an all-zero record, the
  key includes the device index. Two identical GPUs without those extensions may swap indices after
  a driver update, reboot with different enumeration or hot-plug; the lock then cannot prove which
  physical card is selected. A key collision is conservative: it serializes the jobs. This is a
  documented limitation, not a guarantee.
- **The application directory must be writable.** `data/`, `data/locks/` and job folders are created
  under the application root. Installing under `Program Files` requires an explicit write ACL; C
  does not fall back to `%LOCALAPPDATA%`, `%PROGRAMDATA%`, `/tmp` or `$XDG_RUNTIME_DIR`.
- **ASCII paths and labels.** On Windows, `main()` rebuilds argv as UTF-8 from `CommandLineToArgvW`,
  but file APIs still use ANSI entry points (`fopen`, `_open`, `CreateFileA`, `MoveFileExA`,
  `GetFileAttributesA`). Every path C opens must therefore be ASCII in v1; the full list and the
  fail-closed rules are in section 7.1. The UI requires ASCII installation, job and user-supplied
  paths and ASCII target labels, and refuses to start before spawning. C is the final enforcement
  point for paths that appear after the UI check, including paths stored in a checkpoint. Pattern
  characters are already limited to the address alphabet (`A-Za-z0-9_-`).
- **The control path must be a local drive-letter path.** `--control` normalizes the path with
  `GetFullPathNameA` and accepts only a local drive (`GetDriveTypeA`: FIXED, REMOVABLE, CDROM,
  RAMDISK) at init; UNC and device-namespace prefixes and mapped-remote drives are rejected
  fail-closed on init, never at poll time. `DRIVE_FIXED` does not prove physically local storage.
  Intermediate reparse points (junctions, mount points, symlinks inside the path components) are
  followed transitively by the OS when the final component is opened - a documented residual risk;
  a DOS-device alias redirect (`DefineDosDevice`) is a further residual risk outside the local
  materials. No absolute absence-of-latency guarantee is claimed for exotic filesystems - that is
  the boundary of the guarantee.
- **No `--random` in the UI.** A random hit contains the phrase but has no checkpoint, so the UI
  cannot offer resume or reveal-by-index. The CLI still supports random mode.
- **No Linux tray.** Windows uses a native tray icon. Linux v1 uses `--background` and a `.desktop`
  entry; SNI is a later, desktop-dependent step. macOS is not a search platform.
- **Windows console subsystem.** The UI is a console application in v1, so the URL and logs are
  visible; `-H windowsgui` with a file log is a later decision.
- **No benchmark profile for `bip39-24` or `gpu=1` yet.** `bip39-12` uses the `tg-wallet` profile
  because the derivation pipeline is identical. Missing profiles are shown as "speed unknown",
  never interpolated.
- **Browser baseline.** ES2017, `fetch`, `EventSource` (with polling fallback), `async/await`,
  `Intl.NumberFormat`, CSS flex/grid, custom properties and `prefers-color-scheme`. No `:has`,
  container queries, `Array.at`, top-level await, external fonts or CDN.

### 7.1. ASCII paths in v1

Every path that C opens or creates must be ASCII in v1 (enforced uniformly on both Windows and
Linux so cross-platform behavior and tests match the Windows ANSI file-API constraint). The
requirement applies to explicit CLI paths as well as to automatic paths, and to paths inside and
outside the application root.

| Path | ASCII in v1 | Checked when |
|---|---|---|
| Executable path and application root | yes | C at startup, before the lock; UI before spawn |
| `data/`, `data/locks/`, `gpu-<hash>.lock` | yes | C before creating or opening; UI before spawn |
| Job folder (`--out` or the default) | yes | C before `mkdir`; UI before spawn |
| Checkpoint (`--checkpoint`, `--resume`, `--checkpoint-info`, `--checkpoint-fix`, `--checkpoint-merge`) | yes | C at open; UI before spawn |
| `--status`, `--control`, `<job>/run.lock` | yes | C before creating; UI before spawn |
| Per-target `--out` and `out` from a checkpoint | yes | C before writing; UI before spawn |
| Verifier executable (`<root>/verify-go/w5addr`) | yes | C when spawning the verifier |
| Log file, instance record, per-job claim | yes | UI before creating |
| Temporary files for atomic replace | yes | C/UI; the temp name is in the target directory |
| Paths read from a checkpoint (`job_dir`, target `out`) | yes | C after load, before `mkdir` or any write |
| User-supplied paths through the UI | yes | UI before spawn |

Fail-closed behavior:

- A non-ASCII path is an error, never a silent remap. C prints the path and exits 1; the UI refuses
  to start before spawning.
- For a GPU run, a non-ASCII root or lock path is a lock error before any job artifact. A non-ASCII
  job, checkpoint, status or control path fails at that step with no partial job, status or
  `run.lock`.
- `--resume` can receive a checkpoint written elsewhere with a non-ASCII `job_dir` or target `out`.
  C validates those values after loading and before creating the job folder; a failure leaves the
  checkpoint unchanged and exits 1. The UI's pre-spawn check cannot cover this case, so C remains
  the enforcement point.
- CPU-only utility modes (`--checkpoint-info`, `--checkpoint-fix`, `--checkpoint-merge`, `--in`,
  `--reveal`, `--derive`) also fail with a clear error on a non-ASCII path; they do not take the GPU
  lock, so this is a file error, not a lock error.
- The UI additionally restricts target labels to ASCII for predictable file names. C itself
  transliterates Cyrillic labels for hit file names; the UI restriction is a v1 policy, not a C
  limitation.

Supporting non-ASCII paths requires a wide-character file layer (`wmain`/UTF-8 or `CreateFileW`) and
is a separate task, not part of PR 1 or PR 2.

## 8. Troubleshooting

| Symptom | Likely cause | Action |
|---|---|---|
| `status.json` does not appear within 30 s | search failed before the first write, initial status write failed, wrong binary path, missing GPU driver/OpenCL, permissions, or the GPU lock is busy | Read the tail of `<app_root>/logs/ui-*.log`; check `run.lock` and whether the process is alive; run `gramvanity --selftest-det` and `--list-devices`; check that `data/locks/` and the job path are writable. Do not kill a live process solely because status is missing. A busy GPU exits before creating a job folder |
| `GPU ... is busy` on stderr | another gramvanity process holds the lock for the selected device | Read the reported pid/run/job as "last recorded owner (may be stale)", or `owner metadata unavailable`; verify it against `status.json` or the process identity before acting. Stop that job, wait for it to exit, or choose another `--device`. Do not delete the lock file |
| `cannot safely stop` | the PID exists but the creation token, boot id, job or `run` does not match | Do not force a signal. Inspect the process and `run.lock`; if it is a foreign or recycled PID, leave it alone. Only a verified process may be stopped |
| Two UI windows show the same job | one sidecar holds the per-job claim; the other is read-only | Use the owning window to stop or resume; closing it releases the claim and the other window can adopt after verifying the process identity |
| Status stays `searching` but the rate is 0 | first measurement window not ready | Wait two intervals; if the process is alive, the OS lock is held, so this is not a competing gramvanity search |
| Status is stale and the process is gone | UI/OS killed the search, or the process crashed | The UI overlays `failed` and its reason; `status.json` may still say `searching` or be absent. Resume from the last checkpoint with `--resume`; a stale `run.lock` is only a diagnostic trace and does not need to be deleted |
| Stop command does not produce `stopped` | search is between batches, checkpoint write is slow, status is disabled, or the process is blocked in the driver | Wait two status intervals; the UI escalates to `SIGTERM`/hard kill after the documented timeout only when the PID identity is verified, and records `hard_kill` in its own state |
| Hit is marked unverified | `verify-go/w5addr` is missing or failed | Build/install the verifier; do not use the phrase until it is verified |
| Status writes fail once and stop updating | antivirus, indexer or an editor holds the file; replace retries are exhausted | Exclude `data/`, `logs/` and the legacy `results/` folder from real-time scanning; the search keeps running without status |
| Cannot create `data/locks` or a job folder | installation directory is not writable (for example `Program Files` without an ACL) | Move the installation to a user-writable directory or grant write access to the application root; C never falls back to a system directory and never runs without the lock |
| "Non-ASCII path" error before start | installation or job path contains non-ASCII characters | Move the installation and job folders to an ASCII path; v1 does not support non-ASCII file paths |
| Browser cannot connect | UI not running, wrong port, firewall/proxy intercepting localhost | Start the UI again; use the URL it prints; allow loopback; do not expose the port |
| Notifications do not appear | permission not granted, tab/browser closed, or Linux without a notification daemon | Grant permission by clicking the UI action; keep the browser open; on Linux check `notify-send` |
| Two searches compete for the GPU | another CLI or UI job is already running under the same installation | The second process should already fail with `GPU ... is busy`; check `data/locks/gpu-*.lock` and the reported owner. Different users with access to the same lock file coordinate; a different installation is outside this lock scope |
| `--reveal` output looks like a phrase | that is the expected secret output of the utility mode | Do not paste it into logs, chat, URLs or bug reports; use the UI's explicit reveal only |

## 9. Performance and baseline

The reference baseline was measured on the owner's machine on 2026-11-20:

| Mode | Power | Duration | Phrases/s | 99% threshold (rounded up) |
|---|---:|---:|---:|---:|
| `tg-wallet` | 100 | 600 s | 647 342 | 640 869 |
| `tg-wallet` | 65 | 600 s | 408 073 | 403 993 |
| `ton-24` | 100 | 300 s | 3 557 | 3 522 |
| `ton-24` | 65 | 300 s | 1 532 | 1 517 |

Conditions: AMD Ryzen 7 7800X3D (8 cores / 16 threads), Windows 11 Pro, NVIDIA GeForce RTX 4070 Ti
SUPER (66 compute units, 16 376 MiB), driver 591.86, OpenCL 3.0 CUDA, `opencl/gramvanity.exe`
515 892 bytes, machine rebooted, all applications except the MSYS2 console closed. The second
device `gfx1036` (1 compute unit, OpenCL 2.0 AMD-APP 3617.0) is not usable for searching. Thresholds
are 99% of the measured median rounded up to the next whole phrase per second.

Rules:

- Compare A/B in one session on one machine, with the same driver, temperature and background.
- `tg-wallet` and `bip39-12` use 600 s; `ton-24` uses 300 s. Run each point three times and compare
  medians. The new median must be at least 99% of the baseline median.
- Do not interpolate between power levels: 65/100 is 0.630 for `tg-wallet` but 0.431 for `ton-24`.
- Do not compare 120-second and 600-second runs: the difference was 3.7% on the same settings.
- `bip39-24` and `gpu=1` profiles are not measured yet; they are a PR 6 task.

`tools/bench-baseline.sh` captures the environment, runs the profiles, computes medians and prints a
Markdown block suitable for the plan's Appendix A. It defaults to three runs and the durations
above. Use `--dry-run` to print the commands without running them, and `--out FILE` to save the
report. The script sets `GRAMVANITY_LANG=en` so that the rate line is parsed consistently; this does
not affect the computation.

```bash
bash tools/bench-baseline.sh --dry-run
bash tools/bench-baseline.sh --runs 3 --out baseline-$(date -u +%Y%m%d).md
```

The two `bench-baseline.sh` fixes that were mandatory PR 1 gate items (owner decision, 2026-11-21)
are implemented and accepted (2026-11-22): an interrupted run (`SIGINT`/`SIGTERM`) sets `FAILED=1`,
so the raw logs of the interrupted measurement are kept in the temporary directory instead of being
removed; and when a run fails and `--out FILE` was given, the partial report is copied to `FILE`
before the script exits.

The A/B performance gate was run by the owner on 2026-11-22: single-run deviation, GATE PASSED
(1.0010 / 0.9968 / 1.0000 / 1.0352).

## 10. Implementation status

Status as of 2026-12-17 (PR 0 accepted; PR 1 Stages 1–13 implemented, independently audited per stage,
and verified with `DEBUG_LOCKS=1`, `--selftest-det`, and full GPU `test_det.sh`: 202 passed, 0 failed;
PR 2 filenames `config/ui-run-<launch_id>.json` and `<job>/ui-job.lock` approved by owner). The
statuses distinguish implemented code, audit results and owner acceptance; they are not
interchangeable.

| PR | Scope | Status |
|---|---|---|
| 0 | Contracts, this document, lock audit, baseline script | ACCEPTED (independently audited, owner approval) |
| 1 | C introspection: mandatory GPU lock, `status.json`, control, `run.lock`, `--pattern-info`, JSON modes | IMPLEMENTED & AUDITED (Stages 1–5 ACCEPTED by owner; Stages 6–13 IMPLEMENTED & AUDIT PASSED; `test_det.sh` 202 passed / 0 failed; owner final A/B bench pending) |
| 2 | Go sidecar: HTTP, spawn, adoption, logs, minimal page | IN PROGRESS (filenames approved; multi-instance CLI semantics defined in §2.2) |
| 3 | Constructor, presets, settings | NOT STARTED |
| 4 | Dashboard, hits, reveal, notifications | NOT STARTED |
| 5 | History, resume, merge | NOT STARTED |
| 6 | Diagnostics: devices, bench, selftest, `--doctor` | NOT STARTED |
| 7 | Activation, QR, clipboard | NOT STARTED |
| 8 | Tray, installers, release packaging | NOT STARTED |

### 10.1. PR 1 stages

The Stage numbering is the working breakdown of PR 1 used by the implementation tasks and reports;
**Stage N corresponds to item N of the original PR 1 plan list** (section "PR 1 — C introspection", 13 items). That item list — not the Stage names — is the
authoritative scope of PR 1. In particular, Stage 3 is `status.c/h` (item 3), and `run.lock` is
item 6 / Stage 6 — not Stage 3. Where part of an item's work already landed with an earlier stage,
the row says so; a stage's status refers to its remaining scope.

| Stage (plan item) | Content | Status | Audit | Acceptance |
|---|---|---|---|---|
| Stage 1 (item 1) | `json.c/h`: `jb_printf`, `jb_string`, the six named escapes, `\u00XX`, UTF-8 as-is | IMPLEMENTED | AUDIT PASSED (CP1) | ACCEPTED by the owner |
| Stage 2 (item 2) | `gpulock.c/h`: context-free `gpu_enumerate()`, the device key (UUID → PCI → fallback), `gpulock_acquire()`/`gpulock_release()`, the OS lock, `data/locks/`, the owner metadata; with the accepted lock/startup integration (the startup reorder of item 8, the `gpu.c` context split of item 9, the `GetModuleFileNameW` path resolution, the Stage 1–2 parts of items 10–11) | IMPLEMENTED | AUDIT PASSED (CP1 + re-audit) | ACCEPTED by the owner |
| CP1 | Acceptance checkpoint after Stage 2 | CLOSED | PASS | ACCEPTED by the owner (2026-11-21) |
| Stage 3 (item 3) | `status.c/h`: `status_init(path, interval_ms)`, `status_set_state()`, `status_tick()`, `status_force()`, `status_finalize()`, the `recent_hits` fields; the correction landed the `det.last_save` publication under `checkpoint_lock -> stat_lock` with `stat_lock`-guarded readers, the main-search-loop-thread-only contract for `status_tick()`/`status_force()`, the retained-snapshot terminal write and the console-handler restriction documented for Stage 7/8; F2 (rule 10 in `docs/architecture.md`) remains open | ACCEPTED | PASS WITH CONDITIONS (independent audit, 2026-11-22); the `status.c`/`status.h` parts touched by the additive `files_path_truncated` field are re-checked in the Stage 4 audit | ACCEPTED by the owner (2026-11-22) |
| Stage 4 (item 4) | the `recent_hits` summary published from `handle_hit` into the `status.c` ring: the `StatusHit` contract gains the additive `files_path_truncated` field (a long path is skipped, not truncated), `write_hit_files` fills the summary out-structure (`n_written`/`n_stored`/`path_truncated`, the basename rule), `status_hit_publish()` is called in the two existing `stat_lock` sections of `handle_hit` (deterministic mode only), `src/status.c` joins `SRC`, selftest block 12 checks the ring and the JSON contract | ACCEPTED | accepted on the owner's A/B evidence (2026-11-22) | ACCEPTED by the owner (2026-11-22) |
| Stage 5 (item 5) | `control.c/h`: `control_init()` (reset-first, GetFullPathNameA normalization to a local drive-letter path, the V1 fail-closed policy: UNC/device-namespace prefixes, non-ASCII, >= 4096 bytes, GetDriveTypeA only at init) and `control_poll()` (one read of at most 64 bytes by the open descriptor/handle: fstat on POSIX, FileAttributeTagInfo/GetFileSizeEx on Windows; the first whitespace-delimited token, case-insensitive `stop`, EOF rule n == size, partial -> ignore; every anomaly is a silent 0); the module is dormant - no production call sites until Stage 8; `src/control.c` joins `SRC`, selftest block 13 covers the token matrix, the relative/drive-relative path forms and the fixture-ownership cleanup | ACCEPTED | PASS (independent audit, 2026-11-22, all blocks) | ACCEPTED by the owner (2026-11-22) |
| Stage 6 (item 6) | `runlock.c/h`: `<job>/run.lock` diagnostic snapshot, ASCII validation, `finish_lock`-serialized removal before `g_finished = 1`, `"control"` field wired in Stage 8 | IMPLEMENTED | PASS (independent audit + re-audit, 2026-12-17) | pending owner review |
| Stage 7 (item 7) | `die()` / `die_reason()` fatal hook -> `status_fatal_hook()` -> `status_finalize(ST_FAILED, ...)`, GPU/self-test `"gpu_error"` tags, `jb_reserve(65536)` preallocation, selftest block 15 | IMPLEMENTED | PASS (independent audit + re-audit, 2026-12-17) | pending owner review |
| Stage 8 (item 8) | `main.c`: `--status`, `--status-interval`, `--control`, `--pattern-info`, `--json`, `--verify`, all 22 forbidden-flag rejections, mode matrix, `--checkpoint-info`/`--reveal`/`--derive` JSON modes, §7.1 ASCII checks incl. resume checkpoint paths, `status_refresh_snapshot()` & `save_all_and_report_status()`, EN/RU `usage()` | IMPLEMENTED | PASS (independent audit + re-audit, 2026-12-17) | pending owner review |
| Stage 9 (item 9) | `gpu_list_json()` for `--list-devices --json` | IMPLEMENTED | PASS (independent audit, 2026-12-17) | pending owner review |
| Stage 10 (item 10) | `lockdbg.h` & `Makefile` `DEBUG_LOCKS=1` (`LOCK_CFLAGS = -DGV_LOCK_DEBUG`), zero-overhead release build | IMPLEMENTED | PASS (independent audit + re-audit, 2026-12-17) | pending owner review |
| Stage 11 (item 11) | selftest blocks 16–18 (concurrent `write_file_replace` writer/reader, `GV_LOCK_DEBUG` matrix + live chains, non-ASCII checkpoint rejection) | IMPLEMENTED | PASS (independent audit + re-audit, 2026-12-17) | pending owner review |
| Stage 12 (item 12) | `opencl/tests/test_det.sh` section T14 (PR 1 GPU integration suite: 202 passed, 0 failed) | IMPLEMENTED | audited (PR 1 control audit) | pending owner review |
| Stage 13 (item 13) | PR 1 documentation updates (`opencl/README`+ru, `architecture`+ru, `ui`+ru, `AGENTS`+ru) | IMPLEMENTED | audited (PR 1 control audit) | pending owner review |

**CP1 acceptance covers Stage 1–2 only and does not complete PR 1.** Verification recorded at CP1:
clean build with 0 warnings; `--selftest-det` 113 ok / 0 FAIL; the golden SHA-256 lock-name vectors
and the lock-metadata checksums re-verified independently of the implementation; two real processes
on one device (the second exits 1 busy with no job folder), lock release after a normal exit and
after `TerminateProcess`, verifier non-inheritance, two devices running independently, fail-closed
on a non-ASCII root and on other OS errors; `--resume --bench` / `--resume --dump` byte-compatible
with `e677198`; buffer-boundary fixes for `gpu_device_key()` and `gpu_enumerate()`.

**Open obligations (not done, never to be assumed done):**

- Linux runtime verification of the GPU lock (`flock`, `O_CLOEXEC`, `pread`) has not been run on a
  Linux host; the Linux paths are code-reviewed and CI-compiled only;
- owner final A/B performance gate (3×600 s at `power 100` and `power 65`) against the completed
  PR 1 build remains for the owner to run on an idle rebooted machine;
- F2 (pre-existing race, open, **not fixed**): the Windows console-close handler thread reads
  `det.next`/`det.s1_next` (through `save_all_and_report` -> `checkpoint_save` -> `capture_view`)
  while the main loop thread writes them; per the C memory model, that access from the handler
  thread is not synchronized, and the cursors have no write-side lock. The delineation:
  `save_all_and_report_status()` skips `status_refresh_snapshot()` when `in_handler != 0`, so
  `status_finalize()` builds the terminal record from the retained snapshot and never reads live
  cursors from the handler thread; `checkpoint_save()` -> `capture_view()` still reads the cursors
  from another thread. Never assume F2 fixed.

Recorded as done (see section 9): the F7a/F7b fixes to `tools/bench-baseline.sh` are implemented and
accepted, and the owner ran the A/B performance gate on 2026-11-22 (single-run deviation, GATE
PASSED).

## 11. References

- [README](../README.md) — user-facing CLI and installation.
- [docs/architecture.md](architecture.md) — modules, ownership of shared state and lock rules.
- [docs/tg-wallet.md](tg-wallet.md) — Telegram Wallet mode and activation.
- [opencl/README.md](../opencl/README.md) — build, modes, benchmark commands.
- [tools/bench-baseline.sh](../tools/bench-baseline.sh) — reproducible baseline capture.
