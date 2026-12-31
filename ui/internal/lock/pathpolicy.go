package lock

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strings"
)

// resolveWithParents resolves symlinks on p if it exists, or on the deepest
// existing ancestor directory and appends the remaining relative tail.
// Fails closed if any traversed entry exists on disk (e.g. a dangling/cyclic
// symlink or junction) or cannot be inspected (e.g. EACCES) when EvalSymlinks fails.
func resolveWithParents(p string) (string, error) {
	abs, err := filepath.Abs(p)
	if err != nil {
		return "", err
	}
	var tail []string
	cur := abs
	for {
		eval, evalErr := filepath.EvalSymlinks(cur)
		if evalErr == nil {
			if len(tail) == 0 {
				return eval, nil
			}
			parts := append([]string{eval}, tail...)
			return filepath.Join(parts...), nil
		}
		_, lerr := os.Lstat(cur)
		if lerr == nil {
			// Entry exists on disk (e.g. dangling/cyclic symlink or junction)
			// yet EvalSymlinks failed: fail closed instead of bypassing it.
			return "", fmt.Errorf("cannot resolve symlink or entry %s: %w", cur, evalErr)
		}
		if !errors.Is(lerr, os.ErrNotExist) {
			return "", fmt.Errorf("cannot inspect path %s: %w", cur, lerr)
		}
		parent := filepath.Dir(cur)
		if parent == cur {
			return "", fmt.Errorf("cannot resolve path %s: %w", p, evalErr)
		}
		tail = append([]string{filepath.Base(cur)}, tail...)
		cur = parent
	}
}

func hasWindowsADSColon(p string) bool {
	if runtime.GOOS != "windows" {
		return false
	}
	vol := filepath.VolumeName(p)
	return strings.ContainsRune(p[len(vol):], ':')
}

// rejectReparsePointsUnder walks each existing path component strictly beneath
// absRoot up to absTarget and rejects symlinks or non-regular reparse points
// (such as Windows NTFS junctions / mount points, which Go 1.23+ reports with
// os.ModeIrregular rather than os.ModeSymlink and filepath.EvalSymlinks skips).
func rejectReparsePointsUnder(absRoot, absTarget string) error {
	rel, err := filepath.Rel(absRoot, absTarget)
	if err != nil || rel == "." || rel == ".." || strings.HasPrefix(rel, ".."+string(os.PathSeparator)) {
		return fmt.Errorf("path is outside application root: %s", absTarget)
	}
	cur := absRoot
	for _, part := range strings.Split(rel, string(os.PathSeparator)) {
		if part == "" || part == "." {
			continue
		}
		cur = filepath.Join(cur, part)
		fi, err := os.Lstat(cur)
		if errors.Is(err, os.ErrNotExist) {
			return nil
		}
		if err != nil {
			return fmt.Errorf("cannot inspect path component %s: %w", cur, err)
		}
		if fi.Mode()&(os.ModeSymlink|os.ModeIrregular) != 0 {
			return fmt.Errorf("symlink or reparse point is not allowed inside managed directories: %s", cur)
		}
	}
	return nil
}

// ValidateManagedPath verifies targetPath is ASCII without control characters or
// Windows NTFS Alternate Data Streams, absolute when requireAbs is true, and
// strictly inside <appRoot>/data/jobs or <appRoot>/results (preventing path
// traversal, symlink/junction escapes, and writes into data/locks or data/history).
func ValidateManagedPath(appRoot, targetPath string, requireAbs bool) (string, error) {
	if appRoot == "" || targetPath == "" {
		return "", errors.New("empty path")
	}
	if !IsASCII(targetPath) {
		return "", errors.New("non-ASCII path")
	}
	if HasControlASCII(targetPath) {
		return "", errors.New("path contains control characters")
	}
	if hasWindowsADSColon(targetPath) {
		return "", fmt.Errorf("path contains forbidden colon (ADS): %s", targetPath)
	}
	if requireAbs && !filepath.IsAbs(targetPath) {
		return "", fmt.Errorf("path must be absolute: %s", targetPath)
	}
	absRoot, err := resolveWithParents(appRoot)
	if err != nil {
		return "", err
	}
	absTarget, err := resolveWithParents(targetPath)
	if err != nil {
		return "", err
	}
	if hasWindowsADSColon(absTarget) {
		return "", fmt.Errorf("path contains forbidden colon (ADS): %s", targetPath)
	}
	allowed := []string{
		filepath.Join(absRoot, "data", "jobs"),
		filepath.Join(absRoot, "results"),
	}
	for _, base := range allowed {
		rel, err := filepath.Rel(base, absTarget)
		if err == nil && rel != "." && rel != ".." && !strings.HasPrefix(rel, ".."+string(os.PathSeparator)) {
			if err := rejectReparsePointsUnder(absRoot, absTarget); err != nil {
				return "", err
			}
			return absTarget, nil
		}
	}
	return "", fmt.Errorf("path is outside managed data/jobs/ and results/ directories: %s", targetPath)
}
