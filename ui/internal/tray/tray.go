// Package tray provides a native Windows system tray icon (CGO_ENABLED=0 via user32/shell32)
// and a best-effort Linux notify-send notification helper (plan section 11.2).
package tray

// Snapshot is the read-only live state rendered inside the custom OLED tray popup.
type Snapshot struct {
	Active    bool
	ReadOnly  bool
	Rate      float64
	Hits      int
	ElapsedS  int
	Addresses []string
	Lang      string // "en" | "ru"
}

// Callbacks connects tray menu actions to the running Control Center sidecar.
type Callbacks struct {
	OnOpen         func()
	OnStop         func()
	OnCopyLastAddr func()
	OnCopyAddr     func(addr string)
	OnQuit         func()
	GetSnapshot    func() Snapshot
}

// Controller manages the optional tray icon and OS notifications.
type Controller interface {
	Notify(title, body string)
	Close()
}
