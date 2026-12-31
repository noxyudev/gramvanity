// Package lock implements cross-platform process identity verification,
// per-sidecar instance records (config/ui-run-<launch_id>.json),
// per-job exclusive OS claims (<job>/ui-job.lock), and atomic file writes.
package lock

import (
	"crypto/rand"
	"encoding/hex"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"time"
)

// IsASCII reports whether s is non-empty and contains only 7-bit ASCII bytes (< 0x80).
func IsASCII(s string) bool {
	if s == "" {
		return false
	}
	for i := 0; i < len(s); i++ {
		if s[i] >= 0x80 {
			return false
		}
	}
	return true
}

// HasControlASCII reports whether s contains any ASCII control byte (0x00..0x1F or 0x7F).
func HasControlASCII(s string) bool {
	for i := 0; i < len(s); i++ {
		if s[i] < 0x20 || s[i] == 0x7f {
			return true
		}
	}
	return false
}

// GenerateLaunchID returns a unique UTC launch identifier: YYYYMMDDTHHMMSSZ-<6hex>.
func GenerateLaunchID() (string, error) {
	var b [3]byte
	if _, err := rand.Read(b[:]); err != nil {
		return "", fmt.Errorf("csprng: %w", err)
	}
	return time.Now().UTC().Format("20060102T150405Z") + "-" + hex.EncodeToString(b[:]), nil
}

// GenerateHexToken returns n random bytes encoded as lower-case hex.
func GenerateHexToken(n int) (string, error) {
	b := make([]byte, n)
	if _, err := rand.Read(b); err != nil {
		return "", fmt.Errorf("csprng: %w", err)
	}
	return hex.EncodeToString(b), nil
}

// EnsureDir creates dir (and missing parents) with owner-only permissions (0700 on POSIX,
// best-effort protected owner-only DACL on Windows).
func EnsureDir(dir string, ownerOnly bool) error {
	mode := os.FileMode(0o755)
	if ownerOnly {
		mode = 0o700
	}
	if err := os.MkdirAll(dir, mode); err != nil {
		return err
	}
	if ownerOnly {
		if err := RestrictOwnerOnly(dir, true); err != nil {
			fmt.Fprintf(os.Stderr, "warning: owner-only ACL/chmod on %s failed: %v\n", dir, err)
		}
	}
	return nil
}

// WriteFileAtomic writes data to path atomically via a unique per-process temp file
// in the same directory, syncing before replacing and retrying transient Windows
// sharing violations.
func WriteFileAtomic(path string, data []byte, ownerOnly bool) error {
	if path == "" {
		return errors.New("empty path")
	}
	dir := filepath.Dir(path)
	if dir != "" && dir != "." {
		if err := EnsureDir(dir, ownerOnly); err != nil {
			return err
		}
	}
	var rnd [4]byte
	_, _ = rand.Read(rnd[:])
	tmp := fmt.Sprintf("%s.tmp.%d.%s", path, os.Getpid(), hex.EncodeToString(rnd[:]))

	perm := os.FileMode(0o644)
	if ownerOnly {
		perm = 0o600
	}
	f, err := os.OpenFile(tmp, os.O_WRONLY|os.O_CREATE|os.O_EXCL, perm)
	if err != nil {
		return err
	}
	if ownerOnly && runtime.GOOS != "windows" {
		_ = f.Chmod(0o600)
	}
	if _, err := f.Write(data); err != nil {
		_ = f.Close()
		_ = os.Remove(tmp)
		return err
	}
	if err := f.Sync(); err != nil {
		_ = f.Close()
		_ = os.Remove(tmp)
		return err
	}
	if err := f.Close(); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	if ownerOnly && runtime.GOOS == "windows" {
		if err := RestrictOwnerOnly(tmp, false); err != nil {
			fmt.Fprintf(os.Stderr, "warning: owner-only ACL on %s failed: %v\n", path, err)
		}
	}
	if err := replaceFile(tmp, path); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	return nil
}
