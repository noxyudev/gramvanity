//go:build windows

package tray

import (
	_ "embed"
	"fmt"
	"io/fs"
	"math"
	"runtime"
	"sync"
	"syscall"
	"unsafe"

	"gramvanity/ui/web"
)

//go:embed icon_32.png
var trayIconPNG []byte

//go:embed icon_64.png
var trayBalloonPNG []byte

var (
	user32   = syscall.NewLazyDLL("user32.dll")
	shell32  = syscall.NewLazyDLL("shell32.dll")
	kernel32 = syscall.NewLazyDLL("kernel32.dll")
	gdi32    = syscall.NewLazyDLL("gdi32.dll")
	dwmapi   = syscall.NewLazyDLL("dwmapi.dll")
	shcore   = syscall.NewLazyDLL("shcore.dll")

	procRegisterClassExW         = user32.NewProc("RegisterClassExW")
	procRegisterWindowMessageW   = user32.NewProc("RegisterWindowMessageW")
	procCreateWindowExW          = user32.NewProc("CreateWindowExW")
	procDefWindowProcW           = user32.NewProc("DefWindowProcW")
	procGetMessageW              = user32.NewProc("GetMessageW")
	procTranslateMessage         = user32.NewProc("TranslateMessage")
	procDispatchMessageW         = user32.NewProc("DispatchMessageW")
	procPostMessageW             = user32.NewProc("PostMessageW")
	procPostQuitMessage          = user32.NewProc("PostQuitMessage")
	procDestroyWindow            = user32.NewProc("DestroyWindow")
	procShowWindow               = user32.NewProc("ShowWindow")
	procSetWindowPos             = user32.NewProc("SetWindowPos")
	procSetForegroundWnd         = user32.NewProc("SetForegroundWindow")
	procGetCursorPos             = user32.NewProc("GetCursorPos")
	procMonitorFromPoint         = user32.NewProc("MonitorFromPoint")
	procGetMonitorInfoW          = user32.NewProc("GetMonitorInfoW")
	procLoadIconW                = user32.NewProc("LoadIconW")
	procLoadCursorW              = user32.NewProc("LoadCursorW")
	procSetCursor                = user32.NewProc("SetCursor")
	procSetCapture               = user32.NewProc("SetCapture")
	procReleaseCapture           = user32.NewProc("ReleaseCapture")
	procCreateIconFromResourceEx = user32.NewProc("CreateIconFromResourceEx")
	procDestroyIcon              = user32.NewProc("DestroyIcon")
	procBeginPaint               = user32.NewProc("BeginPaint")
	procEndPaint                 = user32.NewProc("EndPaint")
	procInvalidateRect           = user32.NewProc("InvalidateRect")
	procGetClientRect            = user32.NewProc("GetClientRect")
	procGetWindowRect            = user32.NewProc("GetWindowRect")
	procDrawTextW                = user32.NewProc("DrawTextW")
	procTrackMouseEvent          = user32.NewProc("TrackMouseEvent")
	procSetTimer                 = user32.NewProc("SetTimer")
	procKillTimer                = user32.NewProc("KillTimer")
	procGetDpiForWindow          = user32.NewProc("GetDpiForWindow")
	procGetDpiForSystem          = user32.NewProc("GetDpiForSystem")
	procSetDpiAwarenessContext   = user32.NewProc("SetProcessDpiAwarenessContext")
	procSetProcessDPIAware       = user32.NewProc("SetProcessDPIAware")
	procGetKeyState              = user32.NewProc("GetKeyState")
	procGetTickCount64           = kernel32.NewProc("GetTickCount64")
	procOpenClipboard            = user32.NewProc("OpenClipboard")
	procEmptyClipboard           = user32.NewProc("EmptyClipboard")
	procSetClipboardData         = user32.NewProc("SetClipboardData")
	procCloseClipboard           = user32.NewProc("CloseClipboard")

	procSetProcessDpiAwareness = shcore.NewProc("SetProcessDpiAwareness")

	procGlobalAlloc      = kernel32.NewProc("GlobalAlloc")
	procGlobalFree       = kernel32.NewProc("GlobalFree")
	procGlobalLock       = kernel32.NewProc("GlobalLock")
	procGlobalUnlock     = kernel32.NewProc("GlobalUnlock")
	procRtlMoveMemory    = kernel32.NewProc("RtlMoveMemory")
	procGetModuleHandleW = kernel32.NewProc("GetModuleHandleW")
	procShellNotifyIconW = shell32.NewProc("Shell_NotifyIconW")

	procCreateCompatibleDC   = gdi32.NewProc("CreateCompatibleDC")
	procCreateDIBSection     = gdi32.NewProc("CreateDIBSection")
	procSelectObject         = gdi32.NewProc("SelectObject")
	procDeleteObject         = gdi32.NewProc("DeleteObject")
	procDeleteDC             = gdi32.NewProc("DeleteDC")
	procBitBlt               = gdi32.NewProc("BitBlt")
	procGdiFlush             = gdi32.NewProc("GdiFlush")
	procCreateFontW          = gdi32.NewProc("CreateFontW")
	procSetBkMode            = gdi32.NewProc("SetBkMode")
	procSetTextColor         = gdi32.NewProc("SetTextColor")
	procAddFontMemResourceEx = gdi32.NewProc("AddFontMemResourceEx")

	procDwmSetWindowAttribute = dwmapi.NewProc("DwmSetWindowAttribute")
)

const (
	wmNull        = 0x0000
	wmDestroy     = 0x0002
	wmActivate    = 0x0006
	wmPaint       = 0x000F
	wmClose       = 0x0010
	wmEraseBkgnd  = 0x0014
	wmCancelMode  = 0x001F
	wmSetCursor   = 0x0020
	wmKeyDown     = 0x0100
	wmTimer       = 0x0113
	wmMouseMove   = 0x0200
	wmLButtonDown = 0x0201
	wmLButtonUp   = 0x0202
	wmLButtonDbl  = 0x0203
	wmRButtonUp   = 0x0205
	wmMouseWheel  = 0x020A
	wmCaptureChg  = 0x0215
	wmMouseLeave  = 0x02A3
	wmDpiChanged  = 0x02E0
	wmUser        = 0x0400

	wmTrayIcon          = wmUser + 1
	wmCopyResult        = wmUser + 2
	ninBalloonUserClick = wmUser + 5

	nimAdd        = 0x00000000
	nimModify     = 0x00000001
	nimDelete     = 0x00000002
	nifMessage    = 0x00000001
	nifIcon       = 0x00000002
	nifTip        = 0x00000004
	nifInfo       = 0x00000010
	niifUser      = 0x00000004
	niifLargeIcon = 0x00000020

	wsPopup          = 0x80000000
	wsClipSiblings   = 0x04000000
	wsExTopmost      = 0x00000008
	wsExToolWindow   = 0x00000080
	swHide           = 0
	hwndTopmost      = ^uintptr(0) // (HWND)-1
	swpNoActivate    = 0x0010
	swpShowWindow    = 0x0040
	monitorNearest   = 0x00000002
	idiApplication   = 32512
	idcArrow         = 32512
	idcHand          = 32649
	cfUnicodeText    = 13
	gmemMoveable     = 0x0002
	vkReturn         = 0x0D
	vkShift          = 0x10
	vkEscape         = 0x1B
	vkSpace          = 0x20
	vkTab            = 0x09
	vkLeft           = 0x25
	vkRight          = 0x27
	tmeLeave         = 0x00000002
	srccopy          = 0x00CC0020
	transparentBk    = 1
	dtLeft           = 0x00000000
	dtCenter         = 0x00000001
	dtRight          = 0x00000002
	dtVCenter        = 0x00000004
	dtSingleLine     = 0x00000020
	dtEndEllipsis    = 0x00008000
	dtCalcRect       = 0x00000400
	dtNoPrefix       = 0x00000800
	cleartypeQuality = 5
	biRGB            = 0
	dibRGBColors     = 0

	dwmwaCornerPref  = 33
	dwmwcpRound      = 2
	dwmwaBorderColor = 34

	dpiAwarePerMonV2 = ^uintptr(3) // (DPI_AWARENESS_CONTEXT)-4

	timerPopupRefresh = 1
	timerCopyFlash    = 2

	// Logical dimensions (96 DPI baseline)
	popupLogicalW        = 280
	popupLogicalHNoAddr  = 198
	popupLogicalHAddrs   = 242
	popupEdgeMargin      = 10
)

const (
	hitNone = iota
	hitPrev
	hitNext
	hitAddr
	hitCopy
	hitOpen
	hitStop
	hitQuit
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

type rect struct {
	Left, Top, Right, Bottom int32
}

type monitorInfo struct {
	CbSize    uint32
	RcMonitor rect
	RcWork    rect
	DwFlags   uint32
}

type paintStruct struct {
	HDC        syscall.Handle
	FErase     int32
	RcPaint    rect
	FRestore   int32
	FIncUpdate int32
	RgbRes     [32]byte
}

type trackMouseEventStruct struct {
	CbSize      uint32
	DwFlags     uint32
	HwndTrack   syscall.Handle
	DwHoverTime uint32
}

type bitmapInfoHeader struct {
	BiSize          uint32
	BiWidth         int32
	BiHeight        int32
	BiPlanes        uint16
	BiBitCount      uint16
	BiCompression   uint32
	BiSizeImage     uint32
	BiXPelsPerMeter int32
	BiYPelsPerMeter int32
	BiClrUsed       uint32
	BiClrImportant  uint32
}

type bitmapInfo struct {
	BmiHeader bitmapInfoHeader
	BmiColors [1]uint32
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

type popupLayout struct {
	rcPrev rect
	rcNext rect
	rcAddr rect
	rcCopy rect
	rcOpen rect
	rcStop rect
	rcQuit rect
}

type winTray struct {
	cb          Callbacks
	mu          sync.Mutex
	hwnd        syscall.Handle
	popupHwnd   syscall.Handle
	icon        syscall.Handle
	balloonIcon syscall.Handle
	cursorArrow syscall.Handle
	cursorHand  syscall.Handle
	taskbarMsg  uint32
	dwmRounded  bool
	done        chan struct{}
	closed      bool

	// Popup UI state (accessed strictly on the dedicated Win32 message-loop thread)
	popupVisible   bool
	lastHideTick   uint64
	snap           Snapshot
	addrIdx        int
	selectedAddr   string
	hoverZone      int
	pressedZone    int
	focusZone      int
	tracking       bool
	copyFlashed    bool
	copyFailed     bool
	copySeq        uintptr
	layout         popupLayout
}

var (
	activeTrayMu sync.Mutex
	activeTray   *winTray

	dpiOnce      sync.Once
	fontOnce     sync.Once
	classOnce    sync.Once
	trayCB       uintptr
	popupCB      uintptr
	fontDataKeep []byte
	hasDisplayFont bool
)

func enablePerMonitorDPI() {
	dpiOnce.Do(func() {
		if procSetDpiAwarenessContext.Find() == nil {
			if ok, _, _ := procSetDpiAwarenessContext.Call(dpiAwarePerMonV2); ok != 0 {
				return
			}
		}
		if procSetProcessDpiAwareness.Find() == nil {
			// PROCESS_PER_MONITOR_DPI_AWARE = 2
			if hr, _, _ := procSetProcessDpiAwareness.Call(2); hr == 0 {
				return
			}
		}
		if procSetProcessDPIAware.Find() == nil {
			procSetProcessDPIAware.Call()
		}
	})
}

func loadEmbeddedFonts() {
	fontOnce.Do(func() {
		b, err := fs.ReadFile(web.FS(), "fonts/Geist-Variable.ttf")
		if err != nil || len(b) == 0 {
			return
		}
		if procAddFontMemResourceEx.Find() != nil {
			return
		}
		var count uint32
		h, _, _ := procAddFontMemResourceEx.Call(
			uintptr(unsafe.Pointer(&b[0])),
			uintptr(len(b)),
			0,
			uintptr(unsafe.Pointer(&count)),
		)
		runtime.KeepAlive(b)
		if h != 0 && count > 0 {
			fontDataKeep = b
			hasDisplayFont = true
		}
	})
}

func rgb(r, g, b byte) uintptr {
	return uintptr(uint32(r) | uint32(g)<<8 | uint32(b)<<16)
}

func ptInRect(rc rect, x, y int32) bool {
	return rc.Right > rc.Left && rc.Bottom > rc.Top &&
		x >= rc.Left && x < rc.Right && y >= rc.Top && y < rc.Bottom
}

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
	return copyClipboardWithOwner(0, text)
}

func copyClipboardWithOwner(owner syscall.Handle, text string) error {
	if text == "" {
		return nil
	}
	u, err := syscall.UTF16FromString(text)
	if err != nil {
		return err
	}
	sz := uintptr(len(u) * 2)
	r1, _, e1 := procOpenClipboard.Call(uintptr(owner))
	if r1 == 0 {
		return e1
	}
	defer procCloseClipboard.Call()
	procEmptyClipboard.Call()

	hMem, _, e2 := procGlobalAlloc.Call(gmemMoveable, sz)
	if hMem == 0 {
		return e2
	}
	ptr, _, e3 := procGlobalLock.Call(hMem)
	if ptr == 0 {
		procGlobalFree.Call(hMem)
		return e3
	}
	procRtlMoveMemory.Call(ptr, uintptr(unsafe.Pointer(&u[0])), sz)
	runtime.KeepAlive(u)
	procGlobalUnlock.Call(hMem)

	if r2, _, e4 := procSetClipboardData.Call(cfUnicodeText, hMem); r2 == 0 {
		procGlobalFree.Call(hMem)
		return e4
	}
	return nil
}

func tickCount64() uint64 {
	if procGetTickCount64.Find() == nil {
		r, _, _ := procGetTickCount64.Call()
		return uint64(r)
	}
	return 0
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

func loadPNGIcon(data []byte, sz int32) uintptr {
	if len(data) == 0 {
		return 0
	}
	ic, _, _ := procCreateIconFromResourceEx.Call(
		uintptr(unsafe.Pointer(&data[0])),
		uintptr(len(data)),
		1,          // fIcon = TRUE
		0x00030000, // dwVer = 3.0
		uintptr(sz), uintptr(sz),
		0,
	)
	runtime.KeepAlive(data)
	return ic
}

func addTrayIcon(hwnd, icon syscall.Handle) {
	var nid notifyIconDataW
	nid.CbSize = uint32(unsafe.Sizeof(nid))
	nid.Hwnd = hwnd
	nid.UID = 1
	nid.UFlags = nifMessage | nifIcon | nifTip
	nid.UCallbackMessage = wmTrayIcon
	nid.HIcon = icon
	copyUTF16(nid.SzTip[:], "gramvanity")
	procShellNotifyIconW.Call(nimAdd, uintptr(unsafe.Pointer(&nid)))
}

func trayWndProc(hwnd syscall.Handle, message uint32, wParam, lParam uintptr) uintptr {
	activeTrayMu.Lock()
	t := activeTray
	activeTrayMu.Unlock()

	if t != nil && t.taskbarMsg != 0 && message == t.taskbarMsg {
		t.hidePopup()
		addTrayIcon(hwnd, t.icon)
		return 0
	}

	switch message {
	case wmTrayIcon:
		if t != nil {
			switch uint32(lParam) {
			case wmLButtonDbl, ninBalloonUserClick:
				t.hidePopup()
				if t.cb.OnOpen != nil {
					go t.cb.OnOpen()
				}
			case wmRButtonUp:
				if t.popupVisible {
					t.hidePopup()
				} else if now := tickCount64(); now == 0 || now-t.lastHideTick > 250 {
					t.showPopup()
				}
			}
		}
		return 0
	case wmClose:
		var nid notifyIconDataW
		nid.CbSize = uint32(unsafe.Sizeof(nid))
		nid.Hwnd = hwnd
		nid.UID = 1
		procShellNotifyIconW.Call(nimDelete, uintptr(unsafe.Pointer(&nid)))
		var pHwnd syscall.Handle
		if t != nil {
			t.mu.Lock()
			t.closed = true
			pHwnd = t.popupHwnd
			t.popupHwnd = 0
			t.mu.Unlock()
		}
		if pHwnd != 0 {
			procDestroyWindow.Call(uintptr(pHwnd))
		}
		procDestroyWindow.Call(uintptr(hwnd))
		return 0
	case wmDestroy:
		procPostQuitMessage.Call(0)
		return 0
	}
	r, _, _ := procDefWindowProcW.Call(uintptr(hwnd), uintptr(message), wParam, lParam)
	return r
}

func (t *winTray) getDPI() int32 {
	if t.popupHwnd != 0 && procGetDpiForWindow.Find() == nil {
		if d, _, _ := procGetDpiForWindow.Call(uintptr(t.popupHwnd)); d >= 96 {
			return int32(d)
		}
	}
	if procGetDpiForSystem.Find() == nil {
		if d, _, _ := procGetDpiForSystem.Call(); d >= 96 {
			return int32(d)
		}
	}
	return 96
}

func scalePx(px int32, dpi int32) int32 {
	return (px*dpi + 48) / 96
}

func scaleF(px float64, dpi int32) float64 {
	return px * float64(dpi) / 96.0
}

func (t *winTray) applySnapshot(next Snapshot) {
	prevAddr := t.selectedAddr
	t.snap = next
	if len(t.snap.Addresses) == 0 {
		t.addrIdx = 0
		t.selectedAddr = ""
		t.copyFlashed = false
		t.copyFailed = false
	} else {
		found := -1
		if prevAddr != "" {
			for i, a := range t.snap.Addresses {
				if a == prevAddr {
					found = i
					break
				}
			}
		}
		if found >= 0 {
			t.addrIdx = found
		} else {
			if t.addrIdx >= len(t.snap.Addresses) || t.addrIdx < 0 {
				t.addrIdx = 0
			}
			t.selectedAddr = t.snap.Addresses[t.addrIdx]
			if prevAddr != "" && prevAddr != t.selectedAddr {
				t.copyFlashed = false
				t.copyFailed = false
			}
		}
	}
	if t.focusZone != hitNone {
		valid := false
		for _, z := range t.focusOrder() {
			if z == t.focusZone {
				valid = true
				break
			}
		}
		if !valid {
			t.focusZone = hitNone
		}
	}
}

func (t *winTray) refreshSnap() {
	var next Snapshot
	if t.cb.GetSnapshot != nil {
		next = t.cb.GetSnapshot()
	} else {
		next = Snapshot{Lang: "en"}
	}
	t.applySnapshot(next)
}

func (t *winTray) clearCopyFeedback(hwnd syscall.Handle) {
	if t.copyFlashed || t.copyFailed {
		t.copyFlashed = false
		t.copyFailed = false
		if hwnd != 0 {
			procKillTimer.Call(uintptr(hwnd), timerCopyFlash)
		}
	}
}

func popupSizeForDPI(snap Snapshot, dpi int32) (int32, int32) {
	hBase := int32(popupLogicalHNoAddr)
	if len(snap.Addresses) > 0 {
		hBase = popupLogicalHAddrs
	}
	return scalePx(popupLogicalW, dpi), scalePx(hBase, dpi)
}

func clampToMonitor(x, y, w, h, anchorX, anchorY, margin int32) (int32, int32) {
	hMon, _, _ := procMonitorFromPoint.Call(
		uintptr(uint32(anchorX))|(uintptr(uint32(anchorY))<<32),
		monitorNearest,
	)
	if hMon != 0 {
		var mi monitorInfo
		mi.CbSize = uint32(unsafe.Sizeof(mi))
		if ok, _, _ := procGetMonitorInfoW.Call(hMon, uintptr(unsafe.Pointer(&mi))); ok != 0 {
			if x+w > mi.RcWork.Right-margin {
				x = mi.RcWork.Right - w - margin
			}
			if x < mi.RcWork.Left+margin {
				x = mi.RcWork.Left + margin
			}
			if y+h > mi.RcWork.Bottom-margin {
				y = mi.RcWork.Bottom - h - margin
			}
			if y < mi.RcWork.Top+margin {
				y = mi.RcWork.Top + margin
			}
		}
	}
	return x, y
}

func (t *winTray) showPopup() {
	if t.popupHwnd == 0 {
		return
	}
	t.refreshSnap()
	t.hoverZone = hitNone
	t.pressedZone = hitNone
	t.focusZone = hitNone
	t.copyFlashed = false
	t.copyFailed = false

	dpi := t.getDPI()
	w, h := popupSizeForDPI(t.snap, dpi)
	var pt point
	procGetCursorPos.Call(uintptr(unsafe.Pointer(&pt)))

	x := pt.X - w/2
	y := pt.Y - h - scalePx(popupEdgeMargin, dpi)
	x, y = clampToMonitor(x, y, w, h, pt.X, pt.Y, scalePx(popupEdgeMargin, dpi))

	t.popupVisible = true
	procSetWindowPos.Call(uintptr(t.popupHwnd), hwndTopmost, uintptr(x), uintptr(y), uintptr(w), uintptr(h), swpShowWindow)
	// Standard Win32 tray-popup focus sequence so outside clicks always dismiss reliably.
	procSetForegroundWnd.Call(uintptr(t.popupHwnd))
	procPostMessageW.Call(uintptr(t.popupHwnd), wmNull, 0, 0)
	procSetTimer.Call(uintptr(t.popupHwnd), timerPopupRefresh, 1000, 0)
	procInvalidateRect.Call(uintptr(t.popupHwnd), 0, 0)
}

func (t *winTray) resizePopupInPlace() {
	if t.popupHwnd == 0 || !t.popupVisible {
		return
	}
	var cur rect
	if ok, _, _ := procGetWindowRect.Call(uintptr(t.popupHwnd), uintptr(unsafe.Pointer(&cur))); ok == 0 {
		return
	}
	dpi := t.getDPI()
	w, h := popupSizeForDPI(t.snap, dpi)
	x := cur.Left
	y := cur.Bottom - h
	cx := (cur.Left + cur.Right) / 2
	cy := (cur.Top + cur.Bottom) / 2
	x, y = clampToMonitor(x, y, w, h, cx, cy, scalePx(popupEdgeMargin, dpi))
	procSetWindowPos.Call(uintptr(t.popupHwnd), hwndTopmost, uintptr(x), uintptr(y), uintptr(w), uintptr(h), swpNoActivate)
	procInvalidateRect.Call(uintptr(t.popupHwnd), 0, 0)
}

func (t *winTray) hidePopup() {
	if t.popupHwnd == 0 || !t.popupVisible {
		return
	}
	t.popupVisible = false
	t.lastHideTick = tickCount64()
	t.hoverZone = hitNone
	t.pressedZone = hitNone
	t.focusZone = hitNone
	t.copyFlashed = false
	t.copyFailed = false
	t.tracking = false
	procReleaseCapture.Call()
	procKillTimer.Call(uintptr(t.popupHwnd), timerPopupRefresh)
	procKillTimer.Call(uintptr(t.popupHwnd), timerCopyFlash)
	procShowWindow.Call(uintptr(t.popupHwnd), swHide)
}

func (t *winTray) canStop() bool {
	return t.snap.Active && !t.snap.ReadOnly
}

func (t *winTray) isClickable(zone int) bool {
	switch zone {
	case hitPrev, hitNext:
		return len(t.snap.Addresses) > 1
	case hitAddr, hitCopy:
		return len(t.snap.Addresses) > 0
	case hitOpen, hitQuit:
		return true
	case hitStop:
		return t.canStop()
	default:
		return false
	}
}

func (t *winTray) hitTest(x, y int32) int {
	if len(t.snap.Addresses) > 1 {
		if ptInRect(t.layout.rcPrev, x, y) {
			return hitPrev
		}
		if ptInRect(t.layout.rcNext, x, y) {
			return hitNext
		}
	}
	if len(t.snap.Addresses) > 0 {
		if ptInRect(t.layout.rcCopy, x, y) {
			return hitCopy
		}
		if ptInRect(t.layout.rcAddr, x, y) {
			return hitAddr
		}
	}
	if ptInRect(t.layout.rcOpen, x, y) {
		return hitOpen
	}
	if ptInRect(t.layout.rcStop, x, y) {
		return hitStop
	}
	if ptInRect(t.layout.rcQuit, x, y) {
		return hitQuit
	}
	return hitNone
}

func (t *winTray) focusOrder() []int {
	order := make([]int, 0, 5)
	if len(t.snap.Addresses) > 0 {
		order = append(order, hitCopy)
	}
	order = append(order, hitOpen)
	if t.canStop() {
		order = append(order, hitStop)
	}
	order = append(order, hitQuit)
	return order
}

func (t *winTray) cycleFocus(back bool) {
	order := t.focusOrder()
	if len(order) == 0 {
		return
	}
	idx := -1
	for i, z := range order {
		if z == t.focusZone {
			idx = i
			break
		}
	}
	if idx < 0 {
		if back {
			t.focusZone = order[len(order)-1]
		} else {
			t.focusZone = order[0]
		}
		return
	}
	if back {
		t.focusZone = order[(idx-1+len(order))%len(order)]
	} else {
		t.focusZone = order[(idx+1)%len(order)]
	}
}

func (t *winTray) activateZone(hwnd syscall.Handle, zone int) {
	switch zone {
	case hitPrev:
		if len(t.snap.Addresses) > 1 {
			t.clearCopyFeedback(hwnd)
			t.addrIdx = (t.addrIdx - 1 + len(t.snap.Addresses)) % len(t.snap.Addresses)
			t.selectedAddr = t.snap.Addresses[t.addrIdx]
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		}
	case hitNext:
		if len(t.snap.Addresses) > 1 {
			t.clearCopyFeedback(hwnd)
			t.addrIdx = (t.addrIdx + 1) % len(t.snap.Addresses)
			t.selectedAddr = t.snap.Addresses[t.addrIdx]
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		}
	case hitAddr, hitCopy:
		if len(t.snap.Addresses) > 0 && t.addrIdx < len(t.snap.Addresses) {
			addr := t.snap.Addresses[t.addrIdx]
			t.selectedAddr = addr
			t.copySeq++
			seq := t.copySeq
			if t.cb.OnCopyAddr != nil {
				go t.cb.OnCopyAddr(addr)
				t.copyFailed = false
				t.copyFlashed = true
				procSetTimer.Call(uintptr(hwnd), timerCopyFlash, 1200, 0)
				procInvalidateRect.Call(uintptr(hwnd), 0, 0)
			} else {
				go func() {
					var ok uintptr
					t.mu.Lock()
					stillOpen := !t.closed && t.popupHwnd == hwnd
					t.mu.Unlock()
					if !stillOpen {
						return
					}
					if copyClipboardWithOwner(hwnd, addr) == nil {
						ok = 1
					}
					t.mu.Lock()
					stillOpen = !t.closed && t.popupHwnd == hwnd
					t.mu.Unlock()
					if stillOpen {
						procPostMessageW.Call(uintptr(hwnd), wmCopyResult, ok, seq)
					}
				}()
			}
		}
	case hitOpen:
		t.hidePopup()
		if t.cb.OnOpen != nil {
			go t.cb.OnOpen()
		}
	case hitStop:
		if t.canStop() {
			t.hidePopup()
			if t.cb.OnStop != nil {
				go t.cb.OnStop()
			}
		}
	case hitQuit:
		t.hidePopup()
		if t.cb.OnQuit != nil {
			go t.cb.OnQuit()
		}
	}
}

// formatCompactInt formats integers using a narrow non-breaking space (\u202F),
// matching ui/AGENTS.md numeric formatting invariants.
func formatCompactInt(n int64) string {
	s := fmt.Sprintf("%d", n)
	if len(s) <= 3 {
		return s
	}
	var out []byte
	rem := len(s) % 3
	if rem > 0 {
		out = append(out, s[:rem]...)
	}
	for i := rem; i < len(s); i += 3 {
		if len(out) > 0 {
			out = append(out, '\xe2', '\x80', '\xaf') // UTF-8 U+202F narrow NBSP
		}
		out = append(out, s[i:i+3]...)
	}
	return string(out)
}

func formatClock(sec int) string {
	if sec < 0 {
		sec = 0
	}
	h := sec / 3600
	m := (sec % 3600) / 60
	s := sec % 60
	return fmt.Sprintf("%02d:%02d:%02d", h, m, s)
}

func shortenAddr(addr string) string {
	r := []rune(addr)
	if len(r) <= 16 {
		return addr
	}
	return string(r[:6]) + "…" + string(r[len(r)-6:])
}

// fitMiddleEllipsis dynamically fits as much prefix and suffix of addr as maxW allows.
func fitMiddleEllipsis(hdc syscall.Handle, font syscall.Handle, addr string, maxW int32) string {
	if addr == "" || maxW <= 0 {
		return ""
	}
	if measureTextWidth(hdc, font, addr) <= maxW {
		return addr
	}
	r := []rune(addr)
	if len(r) <= 12 {
		return addr
	}
	best := shortenAddr(addr)
	// Binary search total visible characters (split evenly between prefix and suffix).
	lo, hi := 10, len(r)-1
	for lo <= hi {
		mid := (lo + hi) / 2
		tail := mid / 2
		head := mid - tail
		cand := string(r[:head]) + "…" + string(r[len(r)-tail:])
		if measureTextWidth(hdc, font, cand) <= maxW {
			best = cand
			lo = mid + 1
		} else {
			hi = mid - 1
		}
	}
	return best
}

func makeFont(height int32, weight int32, face string) syscall.Handle {
	f, _ := syscall.UTF16PtrFromString(face)
	negH := -height
	h, _, _ := procCreateFontW.Call(
		uintptr(uint32(negH)), 0, 0, 0,
		uintptr(weight), 0, 0, 0,
		1, 0, 0, cleartypeQuality, 0,
		uintptr(unsafe.Pointer(f)),
	)
	runtime.KeepAlive(f)
	return syscall.Handle(h)
}

func measureTextWidth(hdc syscall.Handle, font syscall.Handle, text string) int32 {
	if text == "" {
		return 0
	}
	u, err := syscall.UTF16FromString(text)
	if err != nil || len(u) <= 1 {
		return 0
	}
	oldFont, _, _ := procSelectObject.Call(uintptr(hdc), uintptr(font))
	var rc rect
	procDrawTextW.Call(uintptr(hdc), uintptr(unsafe.Pointer(&u[0])), ^uintptr(0), uintptr(unsafe.Pointer(&rc)), dtCalcRect|dtSingleLine|dtNoPrefix)
	runtime.KeepAlive(u)
	procSelectObject.Call(uintptr(hdc), oldFont)
	return rc.Right - rc.Left
}

func drawTextAt(hdc syscall.Handle, font syscall.Handle, col rgbaColor, rc rect, text string, flags uintptr) {
	if text == "" || rc.Right <= rc.Left || rc.Bottom <= rc.Top {
		return
	}
	u, err := syscall.UTF16FromString(text)
	if err != nil || len(u) == 0 {
		return
	}
	oldFont, _, _ := procSelectObject.Call(uintptr(hdc), uintptr(font))
	procSetTextColor.Call(uintptr(hdc), rgb(col.R, col.G, col.B))
	procDrawTextW.Call(uintptr(hdc), uintptr(unsafe.Pointer(&u[0])), ^uintptr(0), uintptr(unsafe.Pointer(&rc)), flags|dtNoPrefix)
	runtime.KeepAlive(u)
	procSelectObject.Call(uintptr(hdc), oldFont)
}

func hintTextForState(snap Snapshot, zone int, copyFlashed bool, copyFailed bool) (string, rgbaColor) {
	isRu := snap.Lang == "ru"
	colMuted := rgbC(0x94, 0x94, 0x9f)
	colOk := rgbC(0x66, 0xd9, 0x97)
	colDanger := rgbC(0xf0, 0x7a, 0x80)
	colSecondary := rgbC(0xb4, 0xb4, 0xbe)

	if copyFailed && (zone == hitCopy || zone == hitAddr || zone == hitNone) {
		if isRu {
			return "Не удалось скопировать", colDanger
		}
		return "Copy failed", colDanger
	}
	if copyFlashed && (zone == hitCopy || zone == hitAddr || zone == hitNone) {
		if isRu {
			return "Адрес скопирован", colOk
		}
		return "Address copied", colOk
	}

	switch zone {
	case hitOpen:
		if isRu {
			return "Открыть gramvanity в браузере", colSecondary
		}
		return "Open gramvanity in browser", colSecondary
	case hitStop:
		if snap.Active && !snap.ReadOnly {
			if isRu {
				return "Остановить активный поиск", colSecondary
			}
			return "Stop active search", colSecondary
		}
		if snap.Active && snap.ReadOnly {
			if isRu {
				return "Управляется другим окном", colMuted
			}
			return "Managed by another window", colMuted
		}
		if isRu {
			return "Нет активного поиска", colMuted
		}
		return "No active search", colMuted
	case hitQuit:
		if isRu {
			return "Выйти из трея · поиск продолжится", colDanger
		}
		return "Quit tray · search keeps running", colDanger
	case hitCopy, hitAddr:
		if isRu {
			return "Нажмите, чтобы скопировать адрес", colSecondary
		}
		return "Click to copy address", colSecondary
	case hitPrev, hitNext:
		if isRu {
			return "Колёсико или ← → для прокрутки", colMuted
		}
		return "Scroll wheel or ← → to browse", colMuted
	}

	if snap.Hits > len(snap.Addresses) && len(snap.Addresses) > 0 {
		if isRu {
			return fmt.Sprintf("Показаны последние %d из %d", len(snap.Addresses), snap.Hits), colMuted
		}
		return fmt.Sprintf("Showing latest %d of %d", len(snap.Addresses), snap.Hits), colMuted
	}
	return "", colMuted
}

type popupRenderParams struct {
	snap        Snapshot
	addrIdx     int
	hoverZone   int
	pressedZone int
	focusZone   int
	copyFlashed bool
	copyFailed  bool
	dpi         int32
	drawBorder  bool // draw outer SDF border on Windows 10 (no DWM border color)
}

func renderPopupToDC(hdc syscall.Handle, w, h int32, p popupRenderParams) ([]byte, popupLayout) {
	if w <= 0 || h <= 0 {
		return nil, popupLayout{}
	}
	loadEmbeddedFonts()

	var bi bitmapInfo
	bi.BmiHeader.BiSize = uint32(unsafe.Sizeof(bi.BmiHeader))
	bi.BmiHeader.BiWidth = w
	bi.BmiHeader.BiHeight = -h // top-down DIB
	bi.BmiHeader.BiPlanes = 1
	bi.BmiHeader.BiBitCount = 32
	bi.BmiHeader.BiCompression = biRGB

	var bits unsafe.Pointer
	memDC, _, _ := procCreateCompatibleDC.Call(uintptr(hdc))
	bmp, _, _ := procCreateDIBSection.Call(memDC, uintptr(unsafe.Pointer(&bi)), dibRGBColors, uintptr(unsafe.Pointer(&bits)), 0, 0)
	if memDC == 0 || bmp == 0 || bits == nil {
		if bmp != 0 {
			procDeleteObject.Call(bmp)
		}
		if memDC != 0 {
			procDeleteDC.Call(memDC)
		}
		return nil, popupLayout{}
	}
	oldBmp, _, _ := procSelectObject.Call(memDC, bmp)
	dc := syscall.Handle(memDC)
	procSetBkMode.Call(memDC, transparentBk)

	pix := unsafe.Slice((*byte)(bits), int(w)*int(h)*4)
	cv := newDIBCanvas(pix, int(w), int(h))

	// OLED Dark + Coral design tokens (matching ui/web/app.css 1:1)
	colDeep := rgbC(0x04, 0x04, 0x05)      // --bg
	colCard := rgbC(0x0e, 0x0e, 0x11)      // --surface-1
	colSurf2 := rgbC(0x15, 0x15, 0x1a)     // --surface-2
	colBtnIdle := rgbC(0x1b, 0x1b, 0x22)   // elevated borderless ref-4.png circle
	colBtnHover := rgbC(0x27, 0x27, 0x31)  // --surface-hover / elevated
	colBtnPress := rgbC(0x16, 0x16, 0x1c)  // pressed tactile dip
	colBtnOff := rgbC(0x0f, 0x0f, 0x13)    // clearly disabled Stop button
	colPrimary := rgbC(0xf4, 0xf4, 0xf6)   // --text-primary
	colSecondary := rgbC(0xb4, 0xb4, 0xbe) // --text-secondary
	colMuted := rgbC(0x94, 0x94, 0x9f)     // --text-muted (>= 5.5:1 on #0e0e11)
	colOffText := lerpColor(colCard, colPrimary, 0.34)
	colAccent := rgbC(0xeb, 0x8e, 0x7c)    // --accent
	colAccentHov := rgbC(0xf2, 0xa0, 0x90) // --accent-hover
	colAccentPrs := rgbC(0xd9, 0x7c, 0x6b)
	colAccentFg := rgbC(0x14, 0x09, 0x07)  // --accent-fg
	colOk := rgbC(0x66, 0xd9, 0x97)
	colOkBg := rgbC(0x10, 0x23, 0x19)
	colOkBorder := rgbaC(0x66, 0xd9, 0x97, 88)
	colDanger := rgbC(0xf0, 0x7a, 0x80)    // --danger
	colDangerBg := rgbC(0x29, 0x14, 0x17)  // --danger-soft blended over #040405
	colBorderSub := rgbaC(255, 255, 255, 18)
	colBorderMid := rgbaC(255, 255, 255, 28)
	colBorderCoral := rgbaC(0xeb, 0x8e, 0x7c, 102)
	colRim := rgbaC(255, 255, 255, 22)

	cv.clear(colCard)
	if p.drawBorder {
		// Win10 fallback without DWM rounded-corner clipping: crisp rectangular hairline
		// so no dark square pixels poke outside rounded corners.
		cv.drawRoundBox(rect{Left: 0, Top: 0, Right: w, Bottom: h}, 0, rgbaColor{}, rgbaC(255, 255, 255, 38), 1.0, 0)
	}
	cv.drawTopRimLine(1, int(w)-1, 0, colRim)

	// Typography: real embedded Geist (base family + lfWeight for Win10/11 compatibility)
	// + Segoe UI for labels + Consolas for addresses/timer.
	displayFace := "Segoe UI"
	if hasDisplayFont {
		displayFace = "Geist"
	}
	fBrand := makeFont(scalePx(13, p.dpi), 700, displayFace)
	fSpeed := makeFont(scalePx(20, p.dpi), 600, displayFace)
	fUnit := makeFont(scalePx(12, p.dpi), 400, "Segoe UI")
	fSmall := makeFont(scalePx(11, p.dpi), 500, "Segoe UI")
	fLabel := makeFont(scalePx(11, p.dpi), 500, "Segoe UI")
	fHint := makeFont(scalePx(10, p.dpi), 400, "Segoe UI")
	fMono := makeFont(scalePx(11, p.dpi), 500, "Consolas")
	fClock := makeFont(scalePx(11, p.dpi), 500, "Consolas")
	var fSpeedAlt syscall.Handle
	defer procDeleteObject.Call(uintptr(fBrand))
	defer procDeleteObject.Call(uintptr(fSpeed))
	defer func() {
		if fSpeedAlt != 0 {
			procDeleteObject.Call(uintptr(fSpeedAlt))
		}
	}()
	defer procDeleteObject.Call(uintptr(fUnit))
	defer procDeleteObject.Call(uintptr(fSmall))
	defer procDeleteObject.Call(uintptr(fLabel))
	defer procDeleteObject.Call(uintptr(fHint))
	defer procDeleteObject.Call(uintptr(fMono))
	defer procDeleteObject.Call(uintptr(fClock))

	pad := scalePx(14, p.dpi)
	isRu := p.snap.Lang == "ru"
	var lay popupLayout

	// --- 1. Header: address-tail brand mark (••▮) + "gramvanity" left, timer / Idle right ---
	y := pad
	hdrH := scalePx(20, p.dpi)
	markW := scaleF(19.0, p.dpi)
	markH := scaleF(15.2, p.dpi)
	markY := float64(y) + (float64(hdrH)-markH)*0.5
	cv.drawBrandMark(float64(pad), markY, markW, markH, colPrimary, colAccent)

	brandLeft := pad + scalePx(26, p.dpi)
	timeText := "Idle"
	if isRu {
		timeText = "Не запущен"
	}
	timeFont := fSmall
	timeCol := colMuted
	if p.snap.Active {
		timeText = formatClock(p.snap.ElapsedS)
		timeFont = fClock
		timeCol = colSecondary
	}
	timeW := measureTextWidth(dc, timeFont, timeText)
	timeRight := w - pad
	timeLeft := timeRight - timeW - scalePx(2, p.dpi)
	brandRight := timeLeft - scalePx(8, p.dpi)

	// --- 2. Telemetry row: Geist speed + muted /s left, dynamic Found pill right ---
	yHud := y + hdrH + scalePx(10, p.dpi)
	hudH := scalePx(26, p.dpi)

	foundLabel := fmt.Sprintf("Found: %d", p.snap.Hits)
	if isRu {
		foundLabel = fmt.Sprintf("Найдено: %d", p.snap.Hits)
	}
	pillTextW := measureTextWidth(dc, fSmall, foundLabel)
	pillPadX := scalePx(9, p.dpi)
	pillW := pillTextW + pillPadX*2
	minPillW := scalePx(68, p.dpi)
	if pillW < minPillW {
		pillW = minPillW
	}
	pillH := scalePx(22, p.dpi)
	pillTop := yHud + (hudH-pillH)/2
	pillRc := rect{Left: w - pad - pillW, Top: pillTop, Right: w - pad, Bottom: pillTop + pillH}
	if p.snap.Hits > 0 {
		cv.drawRoundBox(pillRc, float64(pillH)*0.5, colOkBg, colOkBorder, 1.0, 12)
	} else {
		cv.drawRoundBox(pillRc, float64(pillH)*0.5, colSurf2, colBorderSub, 1.0, 12)
	}

	unitText := "/s"
	if isRu {
		unitText = "/с"
	}
	speedNum := "0"
	speedCol := colMuted
	if p.snap.Active && p.snap.Rate > 0 {
		speedNum = formatCompactInt(int64(math.Round(p.snap.Rate)))
		speedCol = colPrimary
	} else if p.snap.Active {
		speedCol = colPrimary
	}
	speedUseFont := fSpeed
	unitW := measureTextWidth(dc, fUnit, unitText)
	maxSpeedW := pillRc.Left - pad - unitW - scalePx(12, p.dpi)
	speedNumW := measureTextWidth(dc, speedUseFont, speedNum)
	if maxSpeedW > 0 && speedNumW > maxSpeedW {
		for _, pt := range []int32{16, 14, 13} {
			cand := makeFont(scalePx(pt, p.dpi), 600, displayFace)
			cw := measureTextWidth(dc, cand, speedNum)
			if fSpeedAlt != 0 {
				procDeleteObject.Call(uintptr(fSpeedAlt))
			}
			fSpeedAlt = cand
			speedUseFont = cand
			speedNumW = cw
			if cw <= maxSpeedW {
				break
			}
		}
		if speedNumW > maxSpeedW {
			speedNumW = maxSpeedW
		}
	}
	speedRc := rect{Left: pad, Top: yHud - scalePx(1, p.dpi), Right: pad + speedNumW + scalePx(2, p.dpi), Bottom: yHud + hudH}
	unitRc := rect{Left: speedRc.Right + scalePx(2, p.dpi), Top: yHud + scalePx(5, p.dpi), Right: pillRc.Left - scalePx(6, p.dpi), Bottom: yHud + hudH}

	// --- 3. Address strip (only when hits exist) ---
	yNext := yHud + hudH + scalePx(12, p.dpi)
	var addrText string
	var countText string
	var cntRc rect
	if len(p.snap.Addresses) > 0 {
		stripH := scalePx(34, p.dpi)
		stripRc := rect{Left: pad, Top: yNext, Right: w - pad, Bottom: yNext + stripH}

		stripBorder := colBorderSub
		if p.hoverZone == hitAddr || p.hoverZone == hitCopy || p.focusZone == hitCopy {
			stripBorder = colBorderCoral
		}
		if p.copyFlashed {
			stripBorder = colOkBorder
		} else if p.copyFailed {
			stripBorder = colDanger
		}
		cv.drawRoundBox(stripRc, scaleF(10, p.dpi), colDeep, stripBorder, 1.0, 10)

		innerPad := scalePx(5, p.dpi)
		copySz := scalePx(24, p.dpi)
		copyTop := stripRc.Top + (stripH-copySz)/2
		if len(p.snap.Addresses) > 1 {
			navW := scalePx(22, p.dpi)
			navTop := stripRc.Top + (stripH-copySz)/2
			lay.rcPrev = rect{Left: stripRc.Left + innerPad, Top: navTop, Right: stripRc.Left + innerPad + navW, Bottom: navTop + copySz}
			lay.rcNext = rect{Left: stripRc.Right - innerPad - navW, Top: navTop, Right: stripRc.Right - innerPad, Bottom: navTop + copySz}

			prevCol := colSecondary
			if p.hoverZone == hitPrev {
				fill := colBtnHover
				if p.pressedZone == hitPrev {
					fill = colBtnPress
				}
				cv.drawRoundBox(lay.rcPrev, scaleF(6, p.dpi), fill, rgbaColor{}, 0, 0)
				prevCol = colPrimary
			}
			nextCol := colSecondary
			if p.hoverZone == hitNext {
				fill := colBtnHover
				if p.pressedZone == hitNext {
					fill = colBtnPress
				}
				cv.drawRoundBox(lay.rcNext, scaleF(6, p.dpi), fill, rgbaColor{}, 0, 0)
				nextCol = colPrimary
			}
			chevSz := scaleF(12, p.dpi)
			cv.drawIconChevron(float64(lay.rcPrev.Left+lay.rcPrev.Right)*0.5, float64(lay.rcPrev.Top+lay.rcPrev.Bottom)*0.5, chevSz, prevCol, false)
			cv.drawIconChevron(float64(lay.rcNext.Left+lay.rcNext.Right)*0.5, float64(lay.rcNext.Top+lay.rcNext.Bottom)*0.5, chevSz, nextCol, true)

			lay.rcCopy = rect{Left: lay.rcNext.Left - scalePx(4, p.dpi) - copySz, Top: copyTop, Right: lay.rcNext.Left - scalePx(4, p.dpi), Bottom: copyTop + copySz}
			countText = fmt.Sprintf("%d/%d", p.addrIdx+1, len(p.snap.Addresses))
		} else {
			lay.rcCopy = rect{Left: stripRc.Right - innerPad - copySz, Top: copyTop, Right: stripRc.Right - innerPad, Bottom: copyTop + copySz}
		}

		copyFill := colSurf2
		copyBorder := colBorderSub
		copyFg := colSecondary
		if p.copyFlashed {
			copyFill = colOkBg
			copyBorder = colOkBorder
			copyFg = colOk
		} else if p.hoverZone == hitCopy || p.hoverZone == hitAddr {
			copyFill = colBtnHover
			copyBorder = colBorderMid
			copyFg = colPrimary
		}
		if p.pressedZone == hitCopy {
			copyFill = colBtnPress
		}
		cv.drawRoundBox(lay.rcCopy, scaleF(6, p.dpi), copyFill, copyBorder, 1.0, 14)
		if p.focusZone == hitCopy {
			cv.drawRoundBox(rect{Left: lay.rcCopy.Left - 2, Top: lay.rcCopy.Top - 2, Right: lay.rcCopy.Right + 2, Bottom: lay.rcCopy.Bottom + 2}, scaleF(8, p.dpi), rgbaColor{}, colAccent, 1.5, 0)
		}
		copyCx := float64(lay.rcCopy.Left+lay.rcCopy.Right) * 0.5
		copyCy := float64(lay.rcCopy.Top+lay.rcCopy.Bottom) * 0.5
		if p.copyFlashed {
			cv.drawIconCheck(copyCx, copyCy, scaleF(13.5, p.dpi), copyFg)
		} else {
			cv.drawIconCopy(copyCx, copyCy, scaleF(13.5, p.dpi), copyFg)
		}

		addrLeft := stripRc.Left + scalePx(10, p.dpi)
		if len(p.snap.Addresses) > 1 {
			addrLeft = lay.rcPrev.Right + scalePx(5, p.dpi)
		}
		addrRight := lay.rcCopy.Left - scalePx(6, p.dpi)
		if countText != "" {
			cntW := measureTextWidth(dc, fSmall, countText)
			cntRc = rect{Left: addrRight - cntW, Top: stripRc.Top, Right: addrRight, Bottom: stripRc.Bottom}
			addrRight = cntRc.Left - scalePx(6, p.dpi)
		}
		lay.rcAddr = rect{Left: addrLeft, Top: stripRc.Top, Right: addrRight, Bottom: stripRc.Bottom}
		idx := p.addrIdx
		if idx < 0 || idx >= len(p.snap.Addresses) {
			idx = 0
		}
		addrText = fitMiddleEllipsis(dc, fMono, p.snap.Addresses[idx], lay.rcAddr.Right-lay.rcAddr.Left)
		yNext += stripH + scalePx(10, p.dpi)
	}

	// --- 4. Recessed OLED dock with 3 borderless ref-4.png circular action buttons ---
	dockH := scalePx(85, p.dpi)
	dockRc := rect{Left: pad, Top: yNext, Right: w - pad, Bottom: yNext + dockH}
	cv.drawRoundBox(dockRc, scaleF(14, p.dpi), colDeep, colBorderSub, 1.0, 10)

	btnD := scalePx(44, p.dpi)
	btnR := float64(btnD) * 0.5
	dockW := dockRc.Right - dockRc.Left
	colW := dockW / 3
	btnTop := dockRc.Top + scalePx(11, p.dpi)
	lblTop := btnTop + btnD + scalePx(6, p.dpi)
	lblBot := lblTop + scalePx(14, p.dpi)
	icSz := scaleF(20.0, p.dpi) // generous ~45% icon-to-circle ratio matching ref-4.png

	lblOpen, lblStop, lblQuit := "Open", "Stop", "Quit"
	if isRu {
		lblOpen, lblStop, lblQuit = "Открыть", "Стоп", "Выйти"
	}

	// Helper to render one circular dock button with crisp hover / press / focus feedback
	drawDockBtn := func(colIdx, zone int, fill, iconCol rgbaColor, rim uint8, enabled bool) (float64, float64, rect) {
		cx := float64(dockRc.Left) + float64(colW)*(float64(colIdx)+0.5)
		btnRc := rect{
			Left:   int32(math.Round(cx - btnR)),
			Top:    btnTop,
			Right:  int32(math.Round(cx + btnR)),
			Bottom: btnTop + btnD,
		}
		cy := float64(btnTop) + btnR
		if enabled {
			if p.pressedZone == zone {
				cy += scaleF(1.0, p.dpi)
			} else if p.hoverZone == zone {
				cy -= scaleF(1.0, p.dpi)
			}
		}
		if p.focusZone == zone && enabled {
			cv.drawCircleFocusRing(cx, cy, btnR+scaleF(2.5, p.dpi), colAccent, scaleF(1.6, p.dpi))
		}
		cv.drawCircle(cx, cy, btnR, fill, rgbaColor{}, 0, rim)
		return cx, cy, btnRc
	}

	// Button 1: Open
	openFill, openIc, openLbl := colBtnIdle, colPrimary, colSecondary
	var openRim uint8 = 24
	if p.hoverZone == hitOpen {
		openFill, openLbl, openRim = colBtnHover, colPrimary, 36
	}
	if p.pressedZone == hitOpen {
		openFill, openRim = colBtnPress, 10
	}
	ox, oy, oRc := drawDockBtn(0, hitOpen, openFill, openIc, openRim, true)
	lay.rcOpen = oRc
	cv.drawIconOpen(ox, oy, icSz, openIc)

	// Button 2: Stop (solid coral when active & controllable; clearly disabled otherwise)
	canStop := p.snap.Active && !p.snap.ReadOnly
	stopFill, stopIc, stopLbl := colBtnOff, colOffText, colOffText
	var stopRim uint8
	if canStop {
		stopFill, stopIc, stopLbl, stopRim = colAccent, colAccentFg, colPrimary, 46
		if p.hoverZone == hitStop {
			stopFill = colAccentHov
		}
		if p.pressedZone == hitStop {
			stopFill, stopRim = colAccentPrs, 18
		}
	}
	sx, sy, sRc := drawDockBtn(1, hitStop, stopFill, stopIc, stopRim, canStop)
	lay.rcStop = sRc
	cv.drawIconStop(sx, sy, icSz, stopIc)

	// Button 3: Quit (soft danger tint on hover)
	quitFill, quitIc, quitLbl := colBtnIdle, colPrimary, colSecondary
	var quitRim uint8 = 24
	if p.hoverZone == hitQuit {
		quitFill, quitIc, quitLbl, quitRim = colDangerBg, colDanger, colDanger, 18
	}
	if p.pressedZone == hitQuit {
		quitFill, quitRim = rgbC(0x20, 0x0f, 0x12), 10
	}
	qx, qy, qRc := drawDockBtn(2, hitQuit, quitFill, quitIc, quitRim, true)
	lay.rcQuit = qRc
	cv.drawIconQuit(qx, qy, icSz, quitIc)

	// --- 5. Flush SDF pixel writes before GDI ClearType text overlay ---
	procGdiFlush.Call()

	drawTextAt(dc, fBrand, colPrimary, rect{Left: brandLeft, Top: y - scalePx(1, p.dpi), Right: brandRight, Bottom: y + hdrH}, "gramvanity", dtLeft|dtVCenter|dtSingleLine|dtEndEllipsis)
	drawTextAt(dc, timeFont, timeCol, rect{Left: timeLeft, Top: y, Right: timeRight, Bottom: y + hdrH}, timeText, dtRight|dtVCenter|dtSingleLine)

	drawTextAt(dc, speedUseFont, speedCol, speedRc, speedNum, dtLeft|dtVCenter|dtSingleLine|dtEndEllipsis)
	drawTextAt(dc, fUnit, colMuted, unitRc, unitText, dtLeft|dtVCenter|dtSingleLine)
	if p.snap.Hits > 0 {
		drawTextAt(dc, fSmall, colOk, pillRc, foundLabel, dtCenter|dtVCenter|dtSingleLine)
	} else {
		drawTextAt(dc, fSmall, colMuted, pillRc, foundLabel, dtCenter|dtVCenter|dtSingleLine)
	}

	if len(p.snap.Addresses) > 0 && addrText != "" {
		addrCol := colPrimary
		if p.copyFlashed {
			addrCol = colOk
		} else if p.copyFailed {
			addrCol = colDanger
		}
		drawTextAt(dc, fMono, addrCol, lay.rcAddr, addrText, dtLeft|dtVCenter|dtSingleLine|dtEndEllipsis)
		if countText != "" {
			drawTextAt(dc, fSmall, colMuted, cntRc, countText, dtRight|dtVCenter|dtSingleLine)
		}
	}

	drawTextAt(dc, fLabel, openLbl, rect{Left: dockRc.Left, Top: lblTop, Right: dockRc.Left + colW, Bottom: lblBot}, lblOpen, dtCenter|dtVCenter|dtSingleLine)
	drawTextAt(dc, fLabel, stopLbl, rect{Left: dockRc.Left + colW, Top: lblTop, Right: dockRc.Left + 2*colW, Bottom: lblBot}, lblStop, dtCenter|dtVCenter|dtSingleLine)
	drawTextAt(dc, fLabel, quitLbl, rect{Left: dockRc.Left + 2*colW, Top: lblTop, Right: dockRc.Right, Bottom: lblBot}, lblQuit, dtCenter|dtVCenter|dtSingleLine)

	// Reserved 1-line hover/focus hint slot (zero layout shift!)
	hintZone := p.hoverZone
	if hintZone == hitNone {
		hintZone = p.focusZone
	}
	hint, hintCol := hintTextForState(p.snap, hintZone, p.copyFlashed, p.copyFailed)
	if hint != "" {
		hintTop := dockRc.Bottom + scalePx(5, p.dpi)
		hintRc := rect{Left: pad, Top: hintTop, Right: w - pad, Bottom: h - scalePx(5, p.dpi)}
		drawTextAt(dc, fHint, hintCol, hintRc, hint, dtCenter|dtVCenter|dtSingleLine|dtEndEllipsis)
	}

	// Copy pixels out only when requested for tests/debug; otherwise BitBlt directly.
	procGdiFlush.Call()
	var copyOut []byte
	if hdc == 0 {
		copyOut = make([]byte, len(pix))
		copy(copyOut, pix)
	} else {
		procBitBlt.Call(uintptr(hdc), 0, 0, uintptr(w), uintptr(h), memDC, 0, 0, srccopy)
	}

	procSelectObject.Call(memDC, oldBmp)
	procDeleteObject.Call(bmp)
	procDeleteDC.Call(memDC)
	return copyOut, lay
}

func (t *winTray) paintPopup(hwnd syscall.Handle) {
	var ps paintStruct
	hdcRaw, _, _ := procBeginPaint.Call(uintptr(hwnd), uintptr(unsafe.Pointer(&ps)))
	if hdcRaw == 0 {
		return
	}
	defer procEndPaint.Call(uintptr(hwnd), uintptr(unsafe.Pointer(&ps)))

	var client rect
	procGetClientRect.Call(uintptr(hwnd), uintptr(unsafe.Pointer(&client)))
	w := client.Right - client.Left
	h := client.Bottom - client.Top
	if w <= 0 || h <= 0 {
		return
	}

	_, lay := renderPopupToDC(syscall.Handle(hdcRaw), w, h, popupRenderParams{
		snap:        t.snap,
		addrIdx:     t.addrIdx,
		hoverZone:   t.hoverZone,
		pressedZone: t.pressedZone,
		focusZone:   t.focusZone,
		copyFlashed: t.copyFlashed,
		copyFailed:  t.copyFailed,
		dpi:         t.getDPI(),
		drawBorder:  !t.dwmRounded,
	})
	t.layout = lay
}

func popupWndProc(hwnd syscall.Handle, message uint32, wParam, lParam uintptr) uintptr {
	activeTrayMu.Lock()
	t := activeTray
	activeTrayMu.Unlock()
	if t == nil {
		r, _, _ := procDefWindowProcW.Call(uintptr(hwnd), uintptr(message), wParam, lParam)
		return r
	}

	switch message {
	case wmEraseBkgnd:
		return 1
	case wmPaint:
		t.paintPopup(hwnd)
		return 0
	case wmSetCursor:
		if (lParam & 0xFFFF) == 1 { // HTCLIENT
			if t.isClickable(t.hoverZone) && t.cursorHand != 0 {
				procSetCursor.Call(uintptr(t.cursorHand))
			} else if t.cursorArrow != 0 {
				procSetCursor.Call(uintptr(t.cursorArrow))
			}
			return 1
		}
	case wmActivate:
		if (wParam & 0xFFFF) == 0 {
			t.hidePopup()
		}
		return 0
	case wmCancelMode, wmCaptureChg:
		if t.pressedZone != hitNone {
			t.pressedZone = hitNone
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		}
		return 0
	case wmCopyResult:
		if lParam == t.copySeq {
			if wParam != 0 {
				t.copyFlashed = true
				t.copyFailed = false
			} else {
				t.copyFlashed = false
				t.copyFailed = true
			}
			procSetTimer.Call(uintptr(hwnd), timerCopyFlash, 1200, 0)
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		}
		return 0
	case wmDpiChanged:
		if t.popupVisible && lParam != 0 {
			var suggested rect
			procRtlMoveMemory.Call(uintptr(unsafe.Pointer(&suggested)), lParam, unsafe.Sizeof(suggested))
			dpi := int32(wParam & 0xFFFF)
			if dpi < 96 {
				dpi = t.getDPI()
			}
			w, h := popupSizeForDPI(t.snap, dpi)
			procSetWindowPos.Call(uintptr(hwnd), hwndTopmost, uintptr(suggested.Left), uintptr(suggested.Top), uintptr(w), uintptr(h), swpNoActivate)
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		} else if t.popupVisible {
			t.resizePopupInPlace()
		}
		return 0
	case wmKeyDown:
		switch wParam {
		case vkEscape:
			t.hidePopup()
		case vkLeft:
			t.activateZone(hwnd, hitPrev)
		case vkRight:
			t.activateZone(hwnd, hitNext)
		case vkTab:
			shift, _, _ := procGetKeyState.Call(vkShift)
			t.cycleFocus((int16(shift) < 0))
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		case vkReturn, vkSpace:
			if t.focusZone != hitNone {
				t.activateZone(hwnd, t.focusZone)
			}
		}
		return 0
	case wmTimer:
		if wParam == timerPopupRefresh && t.popupVisible {
			prevCount := len(t.snap.Addresses)
			t.refreshSnap()
			if (prevCount == 0) != (len(t.snap.Addresses) == 0) {
				t.resizePopupInPlace()
			} else {
				procInvalidateRect.Call(uintptr(hwnd), 0, 0)
			}
		} else if wParam == timerCopyFlash {
			t.copyFlashed = false
			t.copyFailed = false
			procKillTimer.Call(uintptr(hwnd), timerCopyFlash)
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		}
		return 0
	case wmMouseMove:
		if !t.tracking {
			var tme trackMouseEventStruct
			tme.CbSize = uint32(unsafe.Sizeof(tme))
			tme.DwFlags = tmeLeave
			tme.HwndTrack = hwnd
			procTrackMouseEvent.Call(uintptr(unsafe.Pointer(&tme)))
			t.tracking = true
		}
		x := int32(int16(lParam & 0xFFFF))
		y := int32(int16((lParam >> 16) & 0xFFFF))
		hz := t.hitTest(x, y)
		if hz != t.hoverZone {
			t.hoverZone = hz
			if t.isClickable(hz) && t.cursorHand != 0 {
				procSetCursor.Call(uintptr(t.cursorHand))
			} else if t.cursorArrow != 0 {
				procSetCursor.Call(uintptr(t.cursorArrow))
			}
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		}
		return 0
	case wmMouseLeave:
		t.tracking = false
		if t.hoverZone != hitNone {
			t.hoverZone = hitNone
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		}
		return 0
	case wmMouseWheel:
		if len(t.snap.Addresses) > 1 {
			t.clearCopyFeedback(hwnd)
			delta := int16((wParam >> 16) & 0xFFFF)
			if delta < 0 {
				t.addrIdx = (t.addrIdx + 1) % len(t.snap.Addresses)
			} else if delta > 0 {
				t.addrIdx = (t.addrIdx - 1 + len(t.snap.Addresses)) % len(t.snap.Addresses)
			}
			t.selectedAddr = t.snap.Addresses[t.addrIdx]
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		}
		return 0
	case wmLButtonDown:
		x := int32(int16(lParam & 0xFFFF))
		y := int32(int16((lParam >> 16) & 0xFFFF))
		z := t.hitTest(x, y)
		if t.isClickable(z) {
			t.pressedZone = z
			procSetCapture.Call(uintptr(hwnd))
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
		} else {
			t.pressedZone = hitNone
		}
		return 0
	case wmLButtonUp:
		x := int32(int16(lParam & 0xFFFF))
		y := int32(int16((lParam >> 16) & 0xFFFF))
		pressed := t.pressedZone
		if pressed != hitNone {
			t.pressedZone = hitNone
			procReleaseCapture.Call()
			procInvalidateRect.Call(uintptr(hwnd), 0, 0)
			if t.hitTest(x, y) == pressed {
				t.activateZone(hwnd, pressed)
			}
		}
		return 0
	}

	r, _, _ := procDefWindowProcW.Call(uintptr(hwnd), uintptr(message), wParam, lParam)
	return r
}

func (t *winTray) run(ready chan struct{}) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	defer close(t.done)

	enablePerMonitorDPI()
	loadEmbeddedFonts()

	hInst, _, _ := procGetModuleHandleW.Call(0)
	className, _ := syscall.UTF16PtrFromString("GramvanityTrayClass")
	popupClassName, _ := syscall.UTF16PtrFromString("GramvanityTrayPopupClass")
	taskbarMsgName, _ := syscall.UTF16PtrFromString("TaskbarCreated")
	taskbarMsg, _, _ := procRegisterWindowMessageW.Call(uintptr(unsafe.Pointer(taskbarMsgName)))

	icon := loadPNGIcon(trayIconPNG, 32)
	customIcon := icon != 0
	if icon == 0 {
		icon, _, _ = procLoadIconW.Call(0, idiApplication)
	}
	if customIcon {
		defer procDestroyIcon.Call(icon)
	}

	balloonIcon := loadPNGIcon(trayBalloonPNG, 64)
	if balloonIcon != 0 {
		defer procDestroyIcon.Call(balloonIcon)
	} else {
		balloonIcon = icon
	}

	cursorArrow, _, _ := procLoadCursorW.Call(0, idcArrow)
	cursorHand, _, _ := procLoadCursorW.Call(0, idcHand)

	classOnce.Do(func() {
		trayCB = syscall.NewCallback(trayWndProc)
		popupCB = syscall.NewCallback(popupWndProc)
		defIcon, _, _ := procLoadIconW.Call(0, idiApplication)
		wc := wndClassExW{
			Size:      uint32(unsafe.Sizeof(wndClassExW{})),
			WndProc:   trayCB,
			Instance:  syscall.Handle(hInst),
			Icon:      syscall.Handle(defIcon),
			ClassName: className,
		}
		procRegisterClassExW.Call(uintptr(unsafe.Pointer(&wc)))

		pwc := wndClassExW{
			Size:      uint32(unsafe.Sizeof(wndClassExW{})),
			WndProc:   popupCB,
			Instance:  syscall.Handle(hInst),
			Cursor:    syscall.Handle(cursorArrow),
			ClassName: popupClassName,
		}
		procRegisterClassExW.Call(uintptr(unsafe.Pointer(&pwc)))
	})

	hwndRaw, _, _ := procCreateWindowExW.Call(
		0,
		uintptr(unsafe.Pointer(className)),
		uintptr(unsafe.Pointer(className)),
		0, 0, 0, 0, 0, 0, 0, hInst, 0,
	)
	hwnd := syscall.Handle(hwndRaw)
	if hwnd == 0 {
		runtime.KeepAlive(className)
		runtime.KeepAlive(popupClassName)
		runtime.KeepAlive(taskbarMsgName)
		close(ready)
		return
	}

	dpi := int32(96)
	if procGetDpiForSystem.Find() == nil {
		if d, _, _ := procGetDpiForSystem.Call(); d >= 96 {
			dpi = int32(d)
		}
	}
	initW, initH := popupSizeForDPI(Snapshot{}, dpi)

	popupRaw, _, _ := procCreateWindowExW.Call(
		wsExToolWindow|wsExTopmost,
		uintptr(unsafe.Pointer(popupClassName)),
		uintptr(unsafe.Pointer(popupClassName)),
		wsPopup|wsClipSiblings,
		0, 0, uintptr(initW), uintptr(initH),
		uintptr(hwnd), 0, hInst, 0,
	)
	runtime.KeepAlive(className)
	runtime.KeepAlive(popupClassName)
	runtime.KeepAlive(taskbarMsgName)
	popupHwnd := syscall.Handle(popupRaw)
	dwmRounded := false
	if popupHwnd != 0 && procDwmSetWindowAttribute.Find() == nil {
		pref := uint32(dwmwcpRound)
		if hr, _, _ := procDwmSetWindowAttribute.Call(uintptr(popupHwnd), dwmwaCornerPref, uintptr(unsafe.Pointer(&pref)), unsafe.Sizeof(pref)); hr == 0 {
			dwmRounded = true
		}
		border := uint32(rgb(0x2d, 0x2d, 0x36))
		procDwmSetWindowAttribute.Call(uintptr(popupHwnd), dwmwaBorderColor, uintptr(unsafe.Pointer(&border)), unsafe.Sizeof(border))
	}

	t.mu.Lock()
	t.hwnd = hwnd
	t.popupHwnd = popupHwnd
	t.icon = syscall.Handle(icon)
	t.balloonIcon = syscall.Handle(balloonIcon)
	t.cursorArrow = syscall.Handle(cursorArrow)
	t.cursorHand = syscall.Handle(cursorHand)
	t.taskbarMsg = uint32(taskbarMsg)
	t.dwmRounded = dwmRounded
	t.mu.Unlock()

	addTrayIcon(hwnd, syscall.Handle(icon))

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

	var nid notifyIconDataW
	nid.CbSize = uint32(unsafe.Sizeof(nid))
	nid.Hwnd = hwnd
	nid.UID = 1
	procShellNotifyIconW.Call(nimDelete, uintptr(unsafe.Pointer(&nid)))
}

// Notify shows a Windows tray toast notification with the real transparent gramvanity icon.
func (t *winTray) Notify(title, body string) {
	t.mu.Lock()
	defer t.mu.Unlock()
	if t.closed || t.hwnd == 0 {
		return
	}
	bIcon := t.balloonIcon
	if bIcon == 0 {
		bIcon = t.icon
	}
	var nid notifyIconDataW
	nid.CbSize = uint32(unsafe.Sizeof(nid))
	nid.Hwnd = t.hwnd
	nid.UID = 1
	nid.UFlags = nifInfo | nifIcon
	nid.HIcon = t.icon
	nid.HBalloonIcon = bIcon
	nid.DwInfoFlags = niifUser | niifLargeIcon
	copyUTF16(nid.SzInfoTitle[:], title)
	copyUTF16(nid.SzInfo[:], body)
	procShellNotifyIconW.Call(nimModify, uintptr(unsafe.Pointer(&nid)))
}

// Close removes the tray icon and terminates the Win32 message loop cleanly.
func (t *winTray) Close() {
	t.mu.Lock()
	alreadyClosed := t.closed
	t.closed = true
	hwnd := t.hwnd
	t.mu.Unlock()

	if !alreadyClosed && hwnd != 0 {
		procPostMessageW.Call(uintptr(hwnd), wmClose, 0, 0)
	}
	<-t.done

	activeTrayMu.Lock()
	if activeTray == t {
		activeTray = nil
	}
	activeTrayMu.Unlock()
}
