//go:build !windows

package tray

import "os/exec"

type unixTray struct{}

// CopyClipboardText is a no-op on non-Windows tray stubs (clipboard is handled in browser).
func CopyClipboardText(text string) error {
	_ = text
	return nil
}

// Start returns a lightweight notification controller on Linux/Unix.
// Native SNI tray icons are intentionally not promised in v1 (GNOME requires an extension);
// see docs/ui.md and plan section 11.2.
func Start(cb Callbacks) Controller {
	_ = cb
	return &unixTray{}
}

// Notify dispatches a best-effort desktop notification via notify-send when available.
func (u *unixTray) Notify(title, body string) {
	path, err := exec.LookPath("notify-send")
	if err != nil || path == "" {
		return
	}
	cmd := exec.Command(path, "--", title, body)
	if err := cmd.Start(); err == nil {
		go func() { _ = cmd.Wait() }()
	}
}

// Close is a no-op on Unix.
func (u *unixTray) Close() {}
