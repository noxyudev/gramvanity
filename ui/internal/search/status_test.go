package search

import (
	"fmt"
	"path/filepath"
	"sync/atomic"
	"testing"
	"time"

	"gramvanity/ui/internal/lock"
)

func TestParseStatusToleratesUnknownFieldsAndRejectsTruncated(t *testing.T) {
	raw := []byte(`{
		"v": 1,
		"ts": 1760000000.123,
		"run": "20261120T101500Z-7f3a91",
		"pid": 12345,
		"state": "searching",
		"reason": null,
		"message": "",
		"phrases": "9007199254740995",
		"index": "9007199254740995",
		"confirmed": "9007199254740990",
		"start": "0",
		"end": null,
		"future_additive_field": {"nested": [1, 2, 3]}
	}`)
	st, err := ParseStatus(raw)
	if err != nil {
		t.Fatalf("ParseStatus valid+unknown: %v", err)
	}
	if st.Phrases != "9007199254740995" {
		t.Fatalf("64-bit string lost precision: %q", st.Phrases)
	}
	if st.IsTerminal() {
		t.Fatal("searching should not be terminal")
	}

	// Truncated JSON must return error.
	if _, err := ParseStatus(raw[:len(raw)/2]); err == nil {
		t.Fatal("expected error for truncated JSON")
	}
}

func TestConcurrentStatusReadWrite(t *testing.T) {
	dir := t.TempDir()
	p := filepath.Join(dir, "status.json")
	var done atomic.Bool
	errCh := make(chan error, 1)

	go func() {
		for !done.Load() {
			st, err := ReadStatusFile(p)
			if err != nil {
				continue
			}
			if st.V != 1 || st.State != "searching" {
				errCh <- fmt.Errorf("corrupt status read: %+v", st)
				return
			}
			time.Sleep(time.Millisecond)
		}
		errCh <- nil
	}()

	for i := 0; i < 60; i++ {
		payload := fmt.Sprintf(`{"v":1,"ts":1760000000.%03d,"run":"r1","pid":42,"state":"searching","phrases":"%d"}`, i, i*1000)
		if err := lock.WriteFileAtomic(p, []byte(payload), false); err != nil {
			done.Store(true)
			t.Fatalf("WriteFileAtomic #%d: %v", i, err)
		}
	}
	done.Store(true)
	if err := <-errCh; err != nil {
		t.Fatal(err)
	}
}
