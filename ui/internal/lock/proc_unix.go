//go:build !windows

package lock

import (
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"syscall"
)

// ErrBusy is returned when an exclusive OS lock is already held by another process.
var ErrBusy = errors.New("lock is held by another process")

// ErrIdentityMismatch is returned when a PID's creation token does not match.
var ErrIdentityMismatch = errors.New("process identity mismatch (recycled or foreign PID)")

// Linux syscall numbers for pidfd_open and pidfd_send_signal (uniform across amd64 and arm64).
const (
	sysPidfdSendSignal = 424
	sysPidfdOpen       = 434
)

func replaceFile(tmp, dst string) error {
	return os.Rename(tmp, dst)
}

// ReadFileShared reads path without blocking concurrent atomic renames.
func ReadFileShared(path string) ([]byte, error) {
	return os.ReadFile(path)
}

// ReadFileTailShared reads up to the trailing maxBytes of path. Returns (data, truncated, err).
func ReadFileTailShared(path string, maxBytes int64) ([]byte, bool, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, false, err
	}
	defer func() { _ = f.Close() }()
	fi, err := f.Stat()
	if err != nil {
		return nil, false, err
	}
	size := fi.Size()
	truncated := false
	if maxBytes > 0 && size > maxBytes {
		if _, err := f.Seek(size-maxBytes, io.SeekStart); err != nil {
			return nil, false, err
		}
		truncated = true
	}
	var r io.Reader = f
	if maxBytes > 0 {
		r = io.LimitReader(f, maxBytes)
	}
	data, err := io.ReadAll(r)
	return data, truncated, err
}

func readBootID() (string, error) {
	b, err := os.ReadFile("/proc/sys/kernel/random/boot_id")
	if err != nil {
		return "", fmt.Errorf("read boot_id: %w", err)
	}
	id := strings.TrimSpace(string(b))
	if id == "" {
		return "", errors.New("empty boot_id")
	}
	return id, nil
}

func readProcIdentity(pid int) (state byte, token string, pgid int, exists bool, err error) {
	b, rerr := os.ReadFile(fmt.Sprintf("/proc/%d/stat", pid))
	if rerr != nil {
		if os.IsNotExist(rerr) || errors.Is(rerr, syscall.ESRCH) {
			return 0, "", 0, false, nil
		}
		return 0, "", 0, false, rerr
	}
	st, start, pg, ok := ParseProcStat(string(b))
	if !ok {
		return 0, "", 0, true, errors.New("malformed /proc/pid/stat")
	}
	boot, berr := readBootID()
	if berr != nil {
		return 0, "", 0, true, berr
	}
	return st, boot + ":" + start, pg, true, nil
}

// CurrentProcStart returns "<boot_id>:<starttime>" matching C's proc_start_token() on Linux.
func CurrentProcStart() (string, error) {
	return ProcStartForPID(os.Getpid())
}

// ProcStartForPID returns "<boot_id>:<starttime>" for a live PID on Linux.
func ProcStartForPID(pid int) (string, error) {
	if pid <= 0 {
		return "", errors.New("invalid pid")
	}
	st, tok, _, exists, err := readProcIdentity(pid)
	if err != nil {
		return "", err
	}
	if !exists || st == 'Z' {
		return "", os.ErrNotExist
	}
	return tok, nil
}

// VerifyProcess checks whether pid is alive, non-zombie, and matches expectedStart.
func VerifyProcess(pid int, expectedStart string) (bool, bool, error) {
	if pid <= 0 || expectedStart == "" {
		return false, false, nil
	}
	st, tok, _, exists, err := readProcIdentity(pid)
	if err != nil {
		return false, false, err
	}
	if !exists || st == 'Z' {
		return false, false, nil
	}
	return true, tok == expectedStart, nil
}

// SoftSignalVerified re-verifies pid + boot_id:starttime and sends SIGTERM.
func SoftSignalVerified(pid int, expectedStart string) (bool, error) {
	return signalVerified(pid, expectedStart, syscall.SIGTERM)
}

// TerminateVerified re-verifies pid + boot_id:starttime and sends SIGKILL.
// Returns (true, nil) if SIGKILL was delivered, (false, nil) if the process was already dead.
func TerminateVerified(pid int, expectedStart string) (bool, error) {
	return signalVerified(pid, expectedStart, syscall.SIGKILL)
}

func signalVerified(pid int, expectedStart string, sig syscall.Signal) (bool, error) {
	if pid <= 0 || expectedStart == "" {
		return false, ErrIdentityMismatch
	}
	// On Linux, prefer pidfd_open + re-verify /proc/<pid>/stat + pidfd_send_signal (docs/ui.md 2.1).
	if runtime.GOOS == "linux" {
		r1, _, e1 := syscall.Syscall(sysPidfdOpen, uintptr(pid), 0, 0)
		if e1 == 0 {
			pidfd := int(r1)
			defer func() { _ = syscall.Close(pidfd) }()
			alive, verified, err := VerifyProcess(pid, expectedStart)
			if err != nil {
				return false, err
			}
			if !alive {
				return false, nil
			}
			if !verified {
				return false, ErrIdentityMismatch
			}
			_, _, e2 := syscall.Syscall6(sysPidfdSendSignal, uintptr(pidfd), uintptr(sig), 0, 0, 0, 0)
			if e2 == 0 {
				return true, nil
			}
			if errors.Is(e2, syscall.ESRCH) {
				return false, nil
			}
			if !errors.Is(e2, syscall.ENOSYS) && !errors.Is(e2, syscall.EPERM) {
				return false, e2
			}
		} else if errors.Is(e1, syscall.ESRCH) {
			return false, nil
		}
		// Fall through if pidfd_open is unavailable (ENOSYS/EPERM/EINVAL).
	}

	alive, verified, err := VerifyProcess(pid, expectedStart)
	if err != nil {
		return false, err
	}
	if !alive {
		return false, nil
	}
	if !verified {
		return false, ErrIdentityMismatch
	}
	if err := syscall.Kill(pid, sig); err != nil {
		if errors.Is(err, syscall.ESRCH) {
			return false, nil
		}
		return false, err
	}
	return true, nil
}

// JobClaim holds an exclusive non-blocking flock on <job>/ui-job.lock.
// The lock file is never deleted; releasing closes the fd.
type JobClaim struct {
	Path string
	fd   int
}

// AcquireJobClaim opens <jobDir>/ui-job.lock with O_CLOEXEC and takes LOCK_EX|LOCK_NB.
// Caller must ensure jobDir already exists (C creates jobDir).
func AcquireJobClaim(jobDir string) (*JobClaim, error) {
	if !IsASCII(jobDir) {
		return nil, fmt.Errorf("non-ASCII job directory: %s", jobDir)
	}
	p := filepath.Join(jobDir, "ui-job.lock")
	fd, err := syscall.Open(p, syscall.O_RDWR|syscall.O_CREAT|syscall.O_CLOEXEC, 0o600)
	if err != nil {
		return nil, err
	}
	if err := syscall.Flock(fd, syscall.LOCK_EX|syscall.LOCK_NB); err != nil {
		_ = syscall.Close(fd)
		if errors.Is(err, syscall.EWOULDBLOCK) || errors.Is(err, syscall.EAGAIN) {
			return nil, ErrBusy
		}
		return nil, err
	}
	return &JobClaim{Path: p, fd: fd}, nil
}

// Release releases the OS flock by closing the file descriptor (never deletes the file).
func (c *JobClaim) Release() error {
	if c == nil || c.fd < 0 {
		return nil
	}
	err := syscall.Close(c.fd)
	c.fd = -1
	return err
}
