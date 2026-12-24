package tray

import (
	"testing"
)

func TestTrayStartAndCloseCleanly(t *testing.T) {
	ctrl := Start(Callbacks{})
	if ctrl == nil {
		t.Fatal("Start returned nil controller")
	}
	// Must not panic or hang on Notify and Close (including double Close).
	ctrl.Close()
	ctrl.Close()
}
