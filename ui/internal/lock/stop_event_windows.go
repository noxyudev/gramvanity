//go:build windows

package lock

import (
	"runtime"
	"sync"
	"syscall"
	"unsafe"
)

var (
	procCreateEventW        = kernel32.NewProc("CreateEventW")
	procOpenEventW          = kernel32.NewProc("OpenEventW")
	procSetEvent            = kernel32.NewProc("SetEvent")
	procWaitForMultipleObjs = kernel32.NewProc("WaitForMultipleObjects")
)

const eventModifyState = 0x0002

func stopEventName(launchID string) string {
	return `Local\gramvanity-ui-stop-` + launchID
}

// WatchStopEvent creates a per-launch named Windows event that `gramvanity-ui --stop`
// can signal for graceful sidecar shutdown (running srv.Close, sup.Shutdown, tray.Close).
// Returns a channel closed when signaled and an idempotent cleanup function.
func WatchStopEvent(launchID string) (<-chan struct{}, func()) {
	if launchID == "" {
		return nil, func() {}
	}
	namePtr, err := syscall.UTF16PtrFromString(stopEventName(launchID))
	if err != nil {
		return nil, func() {}
	}
	// Manual-reset, initially non-signaled named event.
	stopH, _, _ := procCreateEventW.Call(0, 1, 0, uintptr(unsafe.Pointer(namePtr)))
	runtime.KeepAlive(namePtr)
	if stopH == 0 {
		return nil, func() {}
	}
	// Unnamed local cancel event so cleanup() unblocks the waiter goroutine cleanly.
	cancelH, _, _ := procCreateEventW.Call(0, 1, 0, 0)
	if cancelH == 0 {
		_ = syscall.CloseHandle(syscall.Handle(stopH))
		return nil, func() {}
	}

	ch := make(chan struct{})
	done := make(chan struct{})
	go func() {
		defer close(done)
		handles := [2]syscall.Handle{syscall.Handle(stopH), syscall.Handle(cancelH)}
		r, _, _ := procWaitForMultipleObjs.Call(
			2,
			uintptr(unsafe.Pointer(&handles[0])),
			0, // wait for any
			syscall.INFINITE,
		)
		runtime.KeepAlive(&handles)
		if r == 0 { // WAIT_OBJECT_0 -> stopH signaled
			close(ch)
		}
	}()

	var once sync.Once
	cleanup := func() {
		once.Do(func() {
			_, _, _ = procSetEvent.Call(cancelH)
			<-done
			_ = syscall.CloseHandle(syscall.Handle(stopH))
			_ = syscall.CloseHandle(syscall.Handle(cancelH))
		})
	}
	return ch, cleanup
}

// SignalStopEvent signals the named shutdown event of another live sidecar instance on Windows.
func SignalStopEvent(launchID string) bool {
	if launchID == "" {
		return false
	}
	namePtr, err := syscall.UTF16PtrFromString(stopEventName(launchID))
	if err != nil {
		return false
	}
	h, _, _ := procOpenEventW.Call(eventModifyState, 0, uintptr(unsafe.Pointer(namePtr)))
	runtime.KeepAlive(namePtr)
	if h == 0 {
		return false
	}
	defer func() { _ = syscall.CloseHandle(syscall.Handle(h)) }()
	r, _, _ := procSetEvent.Call(h)
	return r != 0
}
