//go:build !windows

package lock

import "os"

// RestrictOwnerOnly enforces 0700 (dir) or 0600 (file) on POSIX systems.
func RestrictOwnerOnly(path string, isDir bool) error {
	if isDir {
		return os.Chmod(path, 0o700)
	}
	return os.Chmod(path, 0o600)
}
