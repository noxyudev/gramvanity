package lock

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
)

// resolveWithParents resolves symlinks on p if it exists, or on the deepest
// existing ancestor directory and appends the remaining relative tail.
func resolveWithParents(p string) (string, error) {
	abs, err := filepath.Abs(p)
	if err != nil {
		return "", err
	}
	if eval, err := filepath.EvalSymlinks(abs); err == nil {
		return eval, nil
	}
	var tail []string
	cur := abs
	for {
		parent := filepath.Dir(cur)
		if parent == cur {
			return abs, nil
		}
		tail = append([]string{filepath.Base(cur)}, tail...)
		cur = parent
		if eval, err := filepath.EvalSymlinks(cur); err == nil {
			parts := append([]string{eval}, tail...)
			return filepath.Join(parts...), nil
		}
	}
}

// ValidateManagedPath verifies targetPath is absolute, ASCII, and strictly inside
// <appRoot>/data or <appRoot>/results (preventing path traversal and symlink escapes).
// When requireAbs is true, relative targetPath values are rejected outright.
func ValidateManagedPath(appRoot, targetPath string, requireAbs bool) (string, error) {
	if appRoot == "" || targetPath == "" {
		return "", errors.New("empty path")
	}
	if !IsASCII(targetPath) {
		return "", errors.New("non-ASCII path")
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
	allowed := []string{
		filepath.Join(absRoot, "data"),
		filepath.Join(absRoot, "results"),
	}
	for _, base := range allowed {
		rel, err := filepath.Rel(base, absTarget)
		if err == nil && rel != "." && rel != ".." && !strings.HasPrefix(rel, ".."+string(os.PathSeparator)) {
			return absTarget, nil
		}
	}
	return "", fmt.Errorf("path is outside managed data/ and results/ directories: %s", targetPath)
}
