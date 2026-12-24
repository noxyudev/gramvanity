//go:build windows

package tray

import (
	_ "embed"
	"runtime"
	"sync"
	"syscall"
	"unsafe"
)

//go:embed icon_32.png
var trayIconPNG []byte

var (
	user32               = syscall.NewLazyDLL("user32.dll")
	shell32              = syscall.NewLazyDLL("shell32.dll")
	kernel32             = syscall.NewLazyDLL("kernel32.dll")
	procRegisterClassExW = user32.NewProc("RegisterClassExW")
	procCreateWindowExW  = user32.NewProc("CreateWindowExW")
	procDefWindowProcW   = user32.NewProc("DefWindowProcW")
	procGetMessageW      = user32.NewProc("GetMessageW")
	procTranslateMessage = user32.NewProc("TranslateMessage")
	procDispatchMessageW = user32.NewProc("DispatchMessageW")
	procPostMessageW     = user32.NewProc("PostMessageW")
	procPostQuitMessage  = user32.NewProc("PostQuitMessage")
	procDestroyWindow    = user32.NewProc("DestroyWindow")
	procCreatePopupMenu  = user32.NewProc("CreatePopupMenu")
	procAppendMenuW      = user32.NewProc("AppendMenuW")
	procTrackPopupMenu   = user32.NewProc("TrackPopupMenu")
	procDestroyMenu      = user32.NewProc("DestroyMenu")
	procSetForegroundWnd = user32.NewProc("SetForegroundWindow")
	procGetCursorPos     = user32.NewProc("GetCursorPos")
	procLoadIconW        = user32.NewProc("LoadIconW")
	procCreateIconFromResourceEx = user32.NewProc("CreateIconFromResourceEx")
	procDestroyIcon      = user32.NewProc("DestroyIcon")
	procOpenClipboard    = user32.NewProc("OpenClipboard")
	procEmptyClipboard   = user32.NewProc("EmptyClipboard")
	procSetClipboardData = user32.NewProc("SetClipboardData")
	procCloseClipboard   = user32.NewProc("CloseClipboard")
	procGlobalAlloc      = kernel32.NewProc("GlobalAlloc")
	procGlobalLock       = kernel32.NewProc("GlobalLock")
	procGlobalUnlock     = kernel32.NewProc("GlobalUnlock")
	procRtlMoveMemory    = kernel32.NewProc("RtlMoveMemory")
	procGetModuleHandleW = kernel32.NewProc("GetModuleHandleW")
	procShellNotifyIconW = shell32.NewProc("Shell_NotifyIconW")
)

const (
	wmDestroy     = 0x0002
	wmClose       = 0x0010
	wmCommand     = 0x0111
	wmUser        = 0x0400
	wmTrayIcon    = wmUser + 1
	wmLButtonDbl  = 0x0203
	wmRButtonUp   = 0x0205
	nimAdd        = 0x00000000
	nimModify     = 0x00000001
	nimDelete     = 0x00000002
	nifMessage    = 0x00000001
	nifIcon       = 0x00000002
	nifTip        = 0x00000004
	nifInfo       = 0x00000010
	niifInfo      = 0x00000001
	mfString      = 0x00000000
	mfSeparator   = 0x00000800
	tpmBottomAlign = 0x0020
	tpmLeftAlign  = 0x0000
	idiApplication = 32512
	cfUnicodeText = 13
	gmemMoveable  = 0x0002

	idMenuOpen = 1001
	idMenuStop = 1002
	idMenuCopy = 1003
	idMenuQuit = 1004
)

type wndClassExW struct {
	Size       uint32
	Style      uint32
	WndProc    uintptr
	ClsExtra   int32
	WndExtra   int32
	Instance   syscall.Handle
	Icon       syscall.Handle
	Cursor     syscall.Handle
	Background syscall.Handle
	MenuName   *uint16
	ClassName  *uint16
	IconSm     syscall.Handle
}

type point struct {
	X, Y int32
}

type msg struct {
	Hwnd    syscall.Handle
	Message uint32
	WParam  uintptr
	LParam  uintptr
	Time    uint32
	Pt      point
}

type notifyIconDataW struct {
	CbSize           uint32
	Hwnd             syscall.Handle
	UID              uint32
	UFlags           uint32
	UCallbackMessage uint32
	HIcon            syscall.Handle
	SzTip            [128]uint16
	DwState          uint32
	DwStateMask      uint32
	SzInfo           [256]uint16
	UVersion         uint32
	SzInfoTitle      [64]uint16
	DwInfoFlags      uint32
	GuidItem         [16]byte
	HBalloonIcon     syscall.Handle
}

type winTray struct {
	cb    Callbacks
	mu    sync.Mutex
	hwnd  syscall.Handle
	icon  syscall.Handle
	done  chan struct{}
	closed bool
}

var (
	activeTrayMu sync.Mutex
	activeTray   *winTray
)

func copyUTF16(dst []uint16, src string) {
	u, err := syscall.UTF16FromString(src)
	if err != nil {
		return
	}
	n := len(u)
	if n > len(dst) {
		n = len(dst)
		u[n-1] = 0
	}
	copy(dst[:n], u[:n])
}

// CopyClipboardText copies a non-secret string (such as a TON address) to the Windows clipboard.
func CopyClipboardText(text string) error {
	if text == "" {
		return nil
	}
	u, err := syscall.UTF16FromString(text)
	if err != nil {
		return err
	}
	size := uintptr(len(u) * 2)
	r1, _, e1 := procOpenClipboard.Call(0)
	if r1 == 0 {
		return e1
	}
	defer procCloseClipboard.Call()
	procEmptyClipboard.Call()

	hMem, _, e2 := procGlobalAlloc.Call(gmemMoveable, size)
	if hMem == 0 {
		return e2
	}
	ptr, _, e3 := procGlobalLock.Call(hMem)
	if ptr == 0 {
		return e3
	}
	procRtlMoveMemory.Call(ptr, uintptr(unsafe.Pointer(&u[0])), size)
	runtime.KeepAlive(u)
	procGlobalUnlock.Call(hMem)

	if r2, _, e4 := procSetClipboardData.Call(cfUnicodeText, hMem); r2 == 0 {
		return e4
	}
	return nil
}

// Start launches the native Windows system tray icon on a dedicated OS-locked thread.
func Start(cb Callbacks) Controller {
	t := &winTray{
		cb:   cb,
		done: make(chan struct{}),
	}
	activeTrayMu.Lock()
	activeTray = t
	activeTrayMu.Unlock()

	ready := make(chan struct{})
	go t.run(ready)
	<-ready
	return t
}

func trayWndProc(hwnd syscall.Handle, message uint32, wParam, lParam uintptr) uintptr {
	activeTrayMu.Lock()
	t := activeTray
	activeTrayMu.Unlock()

	switch message {
	case wmTrayIcon:
		if t != nil {
			switch uint32(lParam) {
			case wmLButtonDbl:
				if t.cb.OnOpen != nil {
					go t.cb.OnOpen()
				}
			case wmRButtonUp:
				t.showMenu(hwnd)
			}
		}
		return 0
	case wmCommand:
		if t != nil {
			switch uint32(wParam & 0xFFFF) {
			case idMenuOpen:
				if t.cb.OnOpen != nil {
					go t.cb.OnOpen()
				}
			case idMenuStop:
				if t.cb.OnStop != nil {
					go t.cb.OnStop()
				}
			case idMenuCopy:
				if t.cb.OnCopyLastAddr != nil {
					go t.cb.OnCopyLastAddr()
				}
			case idMenuQuit:
				if t.cb.OnQuit != nil {
					go t.cb.OnQuit()
				}
			}
		}
		return 0
	case wmClose:
		procDestroyWindow.Call(uintptr(hwnd))
		return 0
	case wmDestroy:
		procPostQuitMessage.Call(0)
		return 0
	}
	r, _, _ := procDefWindowProcW.Call(uintptr(hwnd), uintptr(message), wParam, lParam)
	return r
}

func (t *winTray) showMenu(hwnd syscall.Handle) {
	menu, _, _ := procCreatePopupMenu.Call()
	if menu == 0 {
		return
	}
	defer procDestroyMenu.Call(menu)

	addItem := func(id uintptr, label string) {
		u, err := syscall.UTF16PtrFromString(label)
		if err != nil {
			return
		}
		procAppendMenuW.Call(menu, mfString, id, uintptr(unsafe.Pointer(u)))
	}
	addItem(idMenuOpen, "Open gramvanity")
	addItem(idMenuStop, "Stop Active Search")
	addItem(idMenuCopy, "Copy Last Address")
	procAppendMenuW.Call(menu, mfSeparator, 0, 0)
	addItem(idMenuQuit, "Quit gramvanity")

	var pt point
	procGetCursorPos.Call(uintptr(unsafe.Pointer(&pt)))
	procSetForegroundWnd.Call(uintptr(hwnd))
	procTrackPopupMenu.Call(menu, tpmLeftAlign|tpmBottomAlign, uintptr(pt.X), uintptr(pt.Y), 0, uintptr(hwnd), 0)
}

func (t *winTray) run(ready chan struct{}) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	defer close(t.done)

	hInst, _, _ := procGetModuleHandleW.Call(0)
	className, _ := syscall.UTF16PtrFromString("GramvanityTrayClass")
	var icon uintptr
	customIcon := false
	if len(trayIconPNG) > 0 {
		icon, _, _ = procCreateIconFromResourceEx.Call(
			uintptr(unsafe.Pointer(&trayIconPNG[0])),
			uintptr(len(trayIconPNG)),
			1,          // fIcon = TRUE
			0x00030000, // dwVer = 3.0
			32, 32,     // cxDesired, cyDesired
			0,
		)
		runtime.KeepAlive(trayIconPNG)
		if icon != 0 {
			customIcon = true
		}
	}
	if icon == 0 {
		icon, _, _ = procLoadIconW.Call(0, idiApplication)
	}
	if customIcon {
		defer procDestroyIcon.Call(icon)
	}

	wc := wndClassExW{
		Size:      uint32(unsafe.Sizeof(wndClassExW{})),
		WndProc:   syscall.NewCallback(trayWndProc),
		Instance:  syscall.Handle(hInst),
		Icon:      syscall.Handle(icon),
		ClassName: className,
	}
	procRegisterClassExW.Call(uintptr(unsafe.Pointer(&wc)))

	hwndRaw, _, _ := procCreateWindowExW.Call(
		0,
		uintptr(unsafe.Pointer(className)),
		uintptr(unsafe.Pointer(className)),
		0, 0, 0, 0, 0, 0, 0, hInst, 0,
	)
	hwnd := syscall.Handle(hwndRaw)
	if hwnd == 0 {
		close(ready)
		return
	}

	t.mu.Lock()
	t.hwnd = hwnd
	t.icon = syscall.Handle(icon)
	t.mu.Unlock()

	var nid notifyIconDataW
	nid.CbSize = uint32(unsafe.Sizeof(nid))
	nid.Hwnd = hwnd
	nid.UID = 1
	nid.UFlags = nifMessage | nifIcon | nifTip
	nid.UCallbackMessage = wmTrayIcon
	nid.HIcon = syscall.Handle(icon)
	copyUTF16(nid.SzTip[:], "gramvanity")
	procShellNotifyIconW.Call(nimAdd, uintptr(unsafe.Pointer(&nid)))

	close(ready)

	var m msg
	for {
		r, _, _ := procGetMessageW.Call(uintptr(unsafe.Pointer(&m)), 0, 0, 0)
		if int32(r) <= 0 {
			break
		}
		procTranslateMessage.Call(uintptr(unsafe.Pointer(&m)))
		procDispatchMessageW.Call(uintptr(unsafe.Pointer(&m)))
	}

	procShellNotifyIconW.Call(nimDelete, uintptr(unsafe.Pointer(&nid)))
}

// Notify shows a Windows tray balloon notification (works even when the browser is closed).
func (t *winTray) Notify(title, body string) {
	t.mu.Lock()
	hwnd := t.hwnd
	icon := t.icon
	closed := t.closed
	t.mu.Unlock()
	if closed || hwnd == 0 {
		return
	}
	var nid notifyIconDataW
	nid.CbSize = uint32(unsafe.Sizeof(nid))
	nid.Hwnd = hwnd
	nid.UID = 1
	nid.UFlags = nifInfo | nifIcon
	nid.HIcon = icon
	nid.DwInfoFlags = niifInfo
	copyUTF16(nid.SzInfoTitle[:], title)
	copyUTF16(nid.SzInfo[:], body)
	procShellNotifyIconW.Call(nimModify, uintptr(unsafe.Pointer(&nid)))
}

// Close removes the tray icon and terminates the Win32 message loop cleanly.
func (t *winTray) Close() {
	t.mu.Lock()
	if t.closed {
		t.mu.Unlock()
		return
	}
	t.closed = true
	hwnd := t.hwnd
	t.mu.Unlock()

	if hwnd != 0 {
		procPostMessageW.Call(uintptr(hwnd), wmClose, 0, 0)
	}
	<-t.done

	activeTrayMu.Lock()
	if activeTray == t {
		activeTray = nil
	}
	activeTrayMu.Unlock()
}
