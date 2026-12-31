package app

import (
	"os"
	"path/filepath"
	"runtime"
	"testing"
	"time"

	"gramvanity/ui/internal/i18n"
	"gramvanity/ui/internal/lock"
)

func TestListInstancesAndStopEventShutdown(t *testing.T) {
	root := t.TempDir()
	// Empty root reports no live instances without error.
	if err := Run(Options{
		AppRoot:       root,
		ListInstances: true,
		Lang:          i18n.EN,
	}); err != nil {
		t.Fatalf("ListInstances empty root: %v", err)
	}

	// Start a real sidecar in background (with tray disabled via settings.json so no taskbar icon appears).
	if err := os.MkdirAll(filepath.Join(root, "config"), 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(root, "config", "settings.json"),
		[]byte(`{"v":1,"lang":"en","theme":"auto","tray_enabled":false,"default_power":65,"default_verify":true}`), 0o600); err != nil {
		t.Fatal(err)
	}

	if runtime.GOOS != "windows" {
		// On POSIX, verify --stop on empty root succeeds cleanly.
		if err := Run(Options{AppRoot: root, StopInstances: true, Lang: i18n.EN}); err != nil {
			t.Fatalf("StopInstances empty root: %v", err)
		}
		return
	}

	errCh := make(chan error, 1)
	go func() {
		errCh <- Run(Options{
			AppRoot:      root,
			NoOpen:       true,
			Background:   true,
			OpenExisting: false,
			Lang:         i18n.EN,
		})
	}()

	// Wait for the sidecar to write its config/ui-run-<launch_id>.json instance record.
	var live []lock.InstanceRecord
	dl := time.Now().Add(5 * time.Second)
	for time.Now().Before(dl) {
		var err error
		live, err = lock.ListLiveInstances(root)
		if err == nil && len(live) == 1 {
			break
		}
		time.Sleep(30 * time.Millisecond)
	}
	if len(live) != 1 {
		t.Fatalf("expected 1 live sidecar instance, got %d", len(live))
	}

	// Signal graceful shutdown via the Windows named stop event (same mechanism used by --stop).
	if !lock.SignalStopEvent(live[0].LaunchID) {
		t.Fatalf("SignalStopEvent(%q) returned false", live[0].LaunchID)
	}

	select {
	case err := <-errCh:
		if err != nil {
			t.Fatalf("sidecar Run returned error on stop event: %v", err)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("sidecar did not shut down cleanly after SignalStopEvent")
	}

	// Idle sidecar clean shutdown must remove its instance record.
	after, err := lock.ListLiveInstances(root)
	if err != nil || len(after) != 0 {
		t.Fatalf("expected 0 live instances after clean shutdown, got %+v err=%v", after, err)
	}
}
