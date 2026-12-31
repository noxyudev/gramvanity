//go:build windows

package tray

import (
	"strings"
	"testing"
)

func TestFormatCompactIntUsesNarrowNBSP(t *testing.T) {
	if got := formatCompactInt(42); got != "42" {
		t.Fatalf("got %q, want 42", got)
	}
	if got := formatCompactInt(405120); got != "405\u202f120" {
		t.Fatalf("got %q, want 405\\u202f120", got)
	}
	if got := formatCompactInt(1428500); got != "1\u202f428\u202f500" {
		t.Fatalf("got %q, want 1\\u202f428\\u202f500", got)
	}
}

func TestShortenAddr(t *testing.T) {
	short := "UQAb7K123456"
	if got := shortenAddr(short); got != short {
		t.Fatalf("short addr changed: %q", got)
	}
	full := "UQAb7K3mP9xQ2rT8vW4nY6zL1cE5fH2jK8mN0pQ4rVIBE"
	got := shortenAddr(full)
	if !strings.HasPrefix(got, "UQAb7K") || !strings.HasSuffix(got, "4rVIBE") || !strings.Contains(got, "…") {
		t.Fatalf("unexpected shortened addr: %q", got)
	}
}

func TestPopupSizeScalesWithDPI(t *testing.T) {
	w96, h96 := popupSizeForDPI(Snapshot{}, 96)
	w144, h144 := popupSizeForDPI(Snapshot{}, 144)
	if w144 != w96*3/2 || h144 != h96*3/2 {
		t.Fatalf("unexpected DPI scaling: 96=%dx%d 144=%dx%d", w96, h96, w144, h144)
	}
	_, hAddr := popupSizeForDPI(Snapshot{Addresses: []string{"UQ1"}}, 96)
	if hAddr <= h96 {
		t.Fatalf("expected taller popup with addresses: noAddr=%d addr=%d", h96, hAddr)
	}
}

func TestApplySnapshotPreservesSelectedAddrAcrossPrepend(t *testing.T) {
	tr := &winTray{}
	tr.applySnapshot(Snapshot{
		Active:    true,
		Addresses: []string{"ADDR_2", "ADDR_1"},
	})
	tr.addrIdx = 0
	tr.selectedAddr = "ADDR_2"
	tr.copyFlashed = true
	tr.focusZone = hitStop

	// A new hit arrives at index 0; ADDR_2 shifts to index 1.
	tr.applySnapshot(Snapshot{
		Active:    true,
		Addresses: []string{"ADDR_3", "ADDR_2", "ADDR_1"},
	})
	if tr.addrIdx != 1 || tr.selectedAddr != "ADDR_2" {
		t.Fatalf("selected address drifted: idx=%d addr=%q", tr.addrIdx, tr.selectedAddr)
	}
	if !tr.copyFlashed {
		t.Fatalf("expected copyFlashed to remain while same address is selected")
	}

	// Search stops & addresses disappear: focusZone and copyFlashed must clear.
	tr.applySnapshot(Snapshot{Active: false})
	if tr.focusZone != hitNone || tr.copyFlashed || tr.selectedAddr != "" {
		t.Fatalf("expected stale state cleared: focus=%d flashed=%v sel=%q", tr.focusZone, tr.copyFlashed, tr.selectedAddr)
	}
}

func TestClearCopyFeedbackOnNavigation(t *testing.T) {
	tr := &winTray{
		snap:         Snapshot{Addresses: []string{"A1", "A2"}},
		addrIdx:      0,
		selectedAddr: "A1",
		copyFlashed:  true,
		copyFailed:   true,
	}
	tr.activateZone(0, hitNext)
	if tr.addrIdx != 1 || tr.selectedAddr != "A2" || tr.copyFlashed || tr.copyFailed {
		t.Fatalf("expected navigation to advance and clear copy state: idx=%d sel=%q flashed=%v failed=%v",
			tr.addrIdx, tr.selectedAddr, tr.copyFlashed, tr.copyFailed)
	}
}

func TestRenderPopupToDCProducesLayoutAndPixels(t *testing.T) {
	if pix, _ := renderPopupToDC(0, 0, 100, popupRenderParams{}); pix != nil {
		t.Fatal("expected nil pixels for zero width")
	}
	snap := Snapshot{
		Active:    true,
		Rate:      12450000,
		Hits:      123,
		ElapsedS:  4462,
		Addresses: []string{"UQAb7K3mP9xQ2rT8vW4nY6zL1cE5fH2jK8mN0pQ4rVIBE", "UQCd9X2kR5tY7uI1oP3aS6dF8gH0jK2lZ4xC6vB8nTON1"},
		Lang:      "ru",
	}
	w, h := popupSizeForDPI(snap, 96)
	pix, lay := renderPopupToDC(0, w, h, popupRenderParams{
		snap:       snap,
		addrIdx:    0,
		dpi:        96,
		drawBorder: true,
	})
	if len(pix) != int(w)*int(h)*4 {
		t.Fatalf("unexpected pixel buffer len: got %d want %d", len(pix), int(w)*int(h)*4)
	}
	if lay.rcOpen.Right <= lay.rcOpen.Left || lay.rcStop.Right <= lay.rcStop.Left || lay.rcQuit.Right <= lay.rcQuit.Left {
		t.Fatalf("empty dock button rect: %+v", lay)
	}
	if lay.rcCopy.Right <= lay.rcCopy.Left || lay.rcAddr.Right <= lay.rcAddr.Left {
		t.Fatalf("empty address strip rect: %+v", lay)
	}
	if lay.rcPrev.Right <= lay.rcPrev.Left || lay.rcNext.Right <= lay.rcNext.Left {
		t.Fatalf("empty nav button rect: %+v", lay)
	}
}

func TestHintTextQuitAndCopyFailed(t *testing.T) {
	ru, _ := hintTextForState(Snapshot{Active: true, Lang: "ru"}, hitQuit, false, false)
	if !strings.Contains(ru, "поиск продолжится") {
		t.Fatalf("RU quit hint missing continuation note: %q", ru)
	}
	en, _ := hintTextForState(Snapshot{Active: true, Lang: "en"}, hitQuit, false, false)
	if !strings.Contains(en, "search keeps running") {
		t.Fatalf("EN quit hint missing continuation note: %q", en)
	}
	ruFail, _ := hintTextForState(Snapshot{Active: true, Lang: "ru"}, hitCopy, false, true)
	if !strings.Contains(ruFail, "Не удалось") {
		t.Fatalf("RU copy fail hint missing: %q", ruFail)
	}
	enFail, _ := hintTextForState(Snapshot{Active: true, Lang: "en"}, hitCopy, false, true)
	if !strings.Contains(enFail, "Copy failed") {
		t.Fatalf("EN copy fail hint missing: %q", enFail)
	}
}
