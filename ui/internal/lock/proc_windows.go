//go:build windows

package lock

import (
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strconv"
	"syscall"
	"time"
	"unsafe"
)

var (
	kernel32                 = syscall.NewLazyDLL("kernel32.dll")
	procMoveFileExW          = kernel32.NewProc("MoveFileExW")
	procLockFileEx           = kernel32.NewProc("LockFileEx")
	procGetExitCodeProcess   = kernel32.NewProc("GetExitCodeProcess")
	procSetHandleInformation = kernel32.NewProc("SetHandleInformation")
)

const (
	movefileReplaceExisting          = 0x1
	movefileWriteThrough             = 0x8
	lockfileFailImmediately          = 0x1
	lockfileExclusiveLock            = 0x2
	processQueryLimitedInformation   = 0x1000
	processTerminate                 = 0x0001
	stillActive                      = 259
	handleFlagInherit                = 0x00000001
	errAccessDenied                  = syscall.Errno(5)
	errSharingViolation              = syscall.Errno(32)
	errLockViolation                 = syscall.Errno(33)
	fileShareDelete                  = 0x00000004
)

// ReadFileShared opens path on Windows with FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE
// so concurrent MoveFileEx atomic replacements by C or Go are never blocked by this reader.
func ReadFileShared(path string) ([]byte, error) {
	p16, err := syscall.UTF16PtrFromString(path)
	if err != nil {
		return nil, err
	}
	h, err := syscall.CreateFile(
		p16,
		syscall.GENERIC_READ,
		syscall.FILE_SHARE_READ|syscall.FILE_SHARE_WRITE|fileShareDelete,
		nil,
		syscall.OPEN_EXISTING,
		syscall.FILE_ATTRIBUTE_NORMAL,
		0,
	)
	if err != nil {
		return nil, &os.PathError{Op: "open", Path: path, Err: err}
	}
	f := os.NewFile(uintptr(h), path)
	defer func() { _ = f.Close() }()
	return io.ReadAll(f)
}

// ReadFileTailShared reads up to the trailing maxBytes of path with shared read/write/delete
// access so concurrent log writes or replacements are never blocked. Returns (data, truncated, err).
func ReadFileTailShared(path string, maxBytes int64) ([]byte, bool, error) {
	p16, err := syscall.UTF16PtrFromString(path)
	if err != nil {
		return nil, false, err
	}
	h, err := syscall.CreateFile(
		p16,
		syscall.GENERIC_READ,
		syscall.FILE_SHARE_READ|syscall.FILE_SHARE_WRITE|fileShareDelete,
		nil,
		syscall.OPEN_EXISTING,
		syscall.FILE_ATTRIBUTE_NORMAL,
		0,
	)
	if err != nil {
		return nil, false, &os.PathError{Op: "open", Path: path, Err: err}
	}
	f := os.NewFile(uintptr(h), path)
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

// ErrBusy is returned when an exclusive OS lock is already held by another process.
var ErrBusy = errors.New("lock is held by another process")

// ErrIdentityMismatch is returned when a PID's creation token does not match.
var ErrIdentityMismatch = errors.New("process identity mismatch (recycled or foreign PID)")

func replaceFile(tmp, dst string) error {
	srcPtr, err := syscall.UTF16PtrFromString(tmp)
	if err != nil {
		return err
	}
	dstPtr, err := syscall.UTF16PtrFromString(dst)
	if err != nil {
		return err
	}
	delays := []time.Duration{
		5 * time.Millisecond,
		10 * time.Millisecond,
		20 * time.Millisecond,
		40 * time.Millisecond,
		80 * time.Millisecond,
		160 * time.Millisecond,
		250 * time.Millisecond,
		400 * time.Millisecond,
	}
	var lastErr error
	for attempt := 0; attempt <= len(delays); attempt++ {
		r1, _, e1 := procMoveFileExW.Call(
			uintptr(unsafe.Pointer(srcPtr)),
			uintptr(unsafe.Pointer(dstPtr)),
			uintptr(movefileReplaceExisting|movefileWriteThrough),
		)
		if r1 != 0 {
			return nil
		}
		lastErr = e1
		if e1 != errAccessDenied && e1 != errSharingViolation {
			return lastErr
		}
		if attempt < len(delays) {
			time.Sleep(delays[attempt])
		}
	}
	return lastErr
}

func filetimeToToken(ft syscall.Filetime) string {
	v := (uint64(ft.HighDateTime) << 32) | uint64(ft.LowDateTime)
	return strconv.FormatUint(v, 10)
}

func processTimesToken(h syscall.Handle) (string, error) {
	var create, exit, kernel, user syscall.Filetime
	if err := syscall.GetProcessTimes(h, &create, &exit, &kernel, &user); err != nil {
		return "", err
	}
	return filetimeToToken(create), nil
}

func handleIsAlive(h syscall.Handle) (bool, error) {
	var code uint32
	r1, _, e1 := procGetExitCodeProcess.Call(uintptr(h), uintptr(unsafe.Pointer(&code)))
	if r1 == 0 {
		return false, e1
	}
	return code == stillActive, nil
}

// CurrentProcStart returns the creation FILETIME token of the current process,
// matching C's proc_start_token() on Windows.
func CurrentProcStart() (string, error) {
	h, err := syscall.GetCurrentProcess()
	if err != nil {
		return "", err
	}
	return processTimesToken(h)
}

// ProcStartForPID queries the OS process-creation token for a live PID.
func ProcStartForPID(pid int) (string, error) {
	if pid <= 0 {
		return "", errors.New("invalid pid")
	}
	h, err := syscall.OpenProcess(processQueryLimitedInformation, false, uint32(pid))
	if err != nil {
		return "", err
	}
	defer syscall.CloseHandle(h)
	return processTimesToken(h)
}

// VerifyProcess checks whether pid is alive AND has a creation token matching expectedStart.
// Returns (alive, verified, err). If the PID does not exist, returns (false, false, nil).
func VerifyProcess(pid int, expectedStart string) (bool, bool, error) {
	if pid <= 0 || expectedStart == "" {
		return false, false, nil
	}
	h, err := syscall.OpenProcess(processQueryLimitedInformation, false, uint32(pid))
	if err != nil {
		if errors.Is(err, syscall.Errno(87)) { // ERROR_INVALID_PARAMETER (PID does not exist)
			return false, false, nil
		}
		return false, false, err
	}
	defer syscall.CloseHandle(h)
	alive, err := handleIsAlive(h)
	if err != nil {
		return false, false, err
	}
	if !alive {
		return false, false, nil
	}
	tok, err := processTimesToken(h)
	if err != nil {
		return true, false, err
	}
	return true, tok == expectedStart, nil
}

// TerminateVerified pins the process object with OpenProcess, verifies both liveness
// and the creation FILETIME on that handle, and terminates it via TerminateProcess.
// Returns (true, nil) if the process was terminated, (false, nil) if it was already dead,
// or (false, err) on identity mismatch or OS error. Never signals a recycled or unverified PID.
func TerminateVerified(pid int, expectedStart string) (bool, error) {
	if pid <= 0 || expectedStart == "" {
		return false, ErrIdentityMismatch
	}
	// Step 1: Query and pin the process with minimal privilege first so a recycled
	// foreign/service PID returns ErrIdentityMismatch instead of Access Denied on PROCESS_TERMINATE.
	hq, err := syscall.OpenProcess(processQueryLimitedInformation, false, uint32(pid))
	if err != nil {
		if errors.Is(err, syscall.Errno(87)) { // ERROR_INVALID_PARAMETER (PID already gone)
			return false, nil
		}
		if errors.Is(err, errAccessDenied) {
			return false, ErrIdentityMismatch
		}
		return false, err
	}
	defer syscall.CloseHandle(hq)
	alive, err := handleIsAlive(hq)
	if err != nil {
		return false, err
	}
	if !alive {
		return false, nil
	}
	tok, err := processTimesToken(hq)
	if err != nil {
		return false, err
	}
	if tok != expectedStart {
		return false, ErrIdentityMismatch
	}
	// Step 2: While hq keeps the process object alive (preventing PID reuse), open with PROCESS_TERMINATE.
	ht, err := syscall.OpenProcess(processQueryLimitedInformation|processTerminate, false, uint32(pid))
	if err != nil {
		if errors.Is(err, syscall.Errno(87)) {
			return false, nil
		}
		if stillAlive, aerr := handleIsAlive(hq); aerr == nil && !stillAlive {
			return false, nil
		}
		return false, err
	}
	defer syscall.CloseHandle(ht)
	if tok2, err := processTimesToken(ht); err != nil {
		return false, err
	} else if tok2 != expectedStart {
		return false, ErrIdentityMismatch
	}
	alive2, err := handleIsAlive(ht)
	if err != nil {
		return false, err
	}
	if !alive2 {
		return false, nil
	}
	if err := syscall.TerminateProcess(ht, 1); err != nil {
		if stillAlive, aerr := handleIsAlive(ht); aerr == nil && !stillAlive {
			return false, nil
		}
		return false, err
	}
	return true, nil
}

// SoftSignalVerified is not supported as a POSIX SIGTERM on Windows; returns false
// so the supervisor falls back to control-file stop and then TerminateVerified.
func SoftSignalVerified(pid int, expectedStart string) (bool, error) {
	return false, nil
}

// JobClaim holds an exclusive non-blocking OS lock on <job>/ui-job.lock.
// The lock file is never deleted; releasing closes the OS handle.
type JobClaim struct {
	Path   string
	handle syscall.Handle
}

// AcquireJobClaim opens <jobDir>/ui-job.lock non-inheritably and takes an exclusive
// non-blocking LockFileEx on byte 0. Caller must ensure jobDir already exists (C creates jobDir).
func AcquireJobClaim(jobDir string) (*JobClaim, error) {
	if !IsASCII(jobDir) {
		return nil, fmt.Errorf("non-ASCII job directory: %s", jobDir)
	}
	p := filepath.Join(jobDir, "ui-job.lock")
	p16, err := syscall.UTF16PtrFromString(p)
	if err != nil {
		return nil, err
	}
	h, err := syscall.CreateFile(
		p16,
		syscall.GENERIC_READ|syscall.GENERIC_WRITE,
		syscall.FILE_SHARE_READ|syscall.FILE_SHARE_WRITE, // deliberately no FILE_SHARE_DELETE
		nil, // non-inheritable
		syscall.OPEN_ALWAYS,
		syscall.FILE_ATTRIBUTE_NORMAL,
		0,
	)
	if err != nil {
		return nil, err
	}
	_, _, _ = procSetHandleInformation.Call(uintptr(h), uintptr(handleFlagInherit), 0)

	var ov syscall.Overlapped
	r1, _, e1 := procLockFileEx.Call(
		uintptr(h),
		uintptr(lockfileExclusiveLock|lockfileFailImmediately),
		0,
		1, // lock byte 0
		0,
		uintptr(unsafe.Pointer(&ov)),
	)
	if r1 == 0 {
		_ = syscall.CloseHandle(h)
		if e1 == errLockViolation || e1 == errSharingViolation {
			return nil, ErrBusy
		}
		return nil, e1
	}
	return &JobClaim{Path: p, handle: h}, nil
}

// Release releases the OS lock by closing the handle (never deletes the file).
func (c *JobClaim) Release() error {
	if c == nil || c.handle == 0 || c.handle == syscall.InvalidHandle {
		return nil
	}
	err := syscall.CloseHandle(c.handle)
	c.handle = syscall.InvalidHandle
	return err
}
