//go:build !windows

package lock

// WatchStopEvent is a no-op on POSIX where SIGTERM handles graceful sidecar stop.
func WatchStopEvent(launchID string) (<-chan struct{}, func()) {
	return nil, func() {}
}

// SignalStopEvent returns false on POSIX so callers use SoftSignalVerified (SIGTERM).
func SignalStopEvent(launchID string) bool {
	return false
}
