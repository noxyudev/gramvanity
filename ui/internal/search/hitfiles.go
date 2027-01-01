package search

import (
	"bytes"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"

	"gramvanity/ui/internal/lock"
)

const maxHitFileBytes = 256 * 1024

type cachedHitEntry struct {
	size        int64
	modUnixNano int64
	hit         StatusHit
	ok          bool
}

var (
	hitCacheMu sync.Mutex
	hitCache   = make(map[string]cachedHitEntry)
)

var (
	pfxHitVerified   = []byte("=== HIT (verified)")
	pfxHitUnverified = []byte("=== UNVERIFIED HIT")
	pfxMatchedTarget = []byte("matched target ")
	pfxMatchedForm   = []byte("matched form:")
	pfxCandIndex     = []byte("candidate index:")
	pfxAddrUQ        = []byte("address UQ ")
	pfxAddr0Q        = []byte("address 0Q ")
	pfxAddrEQ        = []byte("address EQ ")
	pfxAddrkQ        = []byte("address kQ ")
	sepLabelOpen     = []byte(" (")
)

// ParseHitFilePublic extracts strictly public, non-secret metadata from a gramvanity hit-*.txt
// file (index, UQ/EQ addresses, matched target labels, verified flag, timestamp, filename).
// It scans data as []byte without converting the full file to a Go string, so secret lines are
// never copied into immutable heap strings or retained by hitCache.
func ParseHitFilePublic(data []byte, basename string, modTime time.Time) (StatusHit, bool) {
	var h StatusHit
	seenTarget := make(map[string]bool)

	rem := data
	for len(rem) > 0 {
		var rawLine []byte
		if nl := bytes.IndexByte(rem, '\n'); nl >= 0 {
			rawLine = rem[:nl]
			rem = rem[nl+1:]
		} else {
			rawLine = rem
			rem = nil
		}
		line := bytes.TrimSpace(rawLine)
		if len(line) == 0 {
			continue
		}
		switch {
		case bytes.HasPrefix(line, pfxHitVerified):
			h.Verified = true
			rest := bytes.TrimSpace(line[len(pfxHitVerified):])
			if len(rest) > 0 {
				h.TS = string(rest)
			}
		case bytes.HasPrefix(line, pfxHitUnverified):
			h.Verified = false
			// Format: "=== UNVERIFIED HIT, DO NOT USE 2026-12-30T11:25:00Z"
			fields := bytes.Fields(line)
			if len(fields) > 0 {
				last := fields[len(fields)-1]
				if bytes.IndexByte(last, 'T') >= 0 && last[len(last)-1] == 'Z' {
					h.TS = string(last)
				}
			}
		case bytes.HasPrefix(line, pfxMatchedTarget):
			rest := line[len(pfxMatchedTarget):]
			if colon := bytes.IndexByte(rest, ':'); colon > 0 {
				nameBytes := bytes.TrimSpace(rest[:colon])
				// C's target_display() formats custom labels as "name (label)", while status.json
				// records just "label". Extract "label" to stay consistent with status.json.
				if len(nameBytes) > 0 && nameBytes[len(nameBytes)-1] == ')' {
					if lp := bytes.LastIndex(nameBytes, sepLabelOpen); lp >= 0 {
						lbl := bytes.TrimSpace(nameBytes[lp+2 : len(nameBytes)-1])
						if len(lbl) > 0 {
							nameBytes = lbl
						}
					}
				}
				if len(nameBytes) > 0 {
					name := string(nameBytes)
					if !seenTarget[name] {
						seenTarget[name] = true
						h.Targets = append(h.Targets, name)
					}
				}
			}
		case bytes.HasPrefix(line, pfxMatchedForm):
			mf := bytes.TrimSpace(line[len(pfxMatchedForm):])
			if len(mf) > 0 {
				h.MatchedForm = string(mf)
			}
		case bytes.HasPrefix(line, pfxCandIndex):
			valBytes := bytes.TrimSpace(line[len(pfxCandIndex):])
			if len(valBytes) > 0 && isAllDigitsBytes(valBytes) {
				h.Index = string(valBytes)
			}
		case bytes.HasPrefix(line, pfxAddrUQ) || bytes.HasPrefix(line, pfxAddr0Q):
			if colon := bytes.IndexByte(line, ':'); colon >= 0 {
				addr := bytes.TrimSpace(line[colon+1:])
				if len(addr) > 0 {
					h.UQ = string(addr)
				}
			}
		case bytes.HasPrefix(line, pfxAddrEQ) || bytes.HasPrefix(line, pfxAddrkQ):
			if colon := bytes.IndexByte(line, ':'); colon >= 0 {
				addr := bytes.TrimSpace(line[colon+1:])
				if len(addr) > 0 {
					h.EQ = string(addr)
				}
			}
		}
	}

	if h.UQ == "" && h.EQ == "" {
		return StatusHit{}, false
	}
	h.Saved = true
	if basename != "" {
		f := basename
		h.File = &f
		h.Files = []string{basename}
	}
	if h.TS == "" && !modTime.IsZero() {
		h.TS = modTime.UTC().Format(time.RFC3339)
	}
	if h.Targets == nil {
		h.Targets = []string{}
	}
	return h, true
}

func isAllDigitsBytes(b []byte) bool {
	if len(b) == 0 {
		return false
	}
	for i := 0; i < len(b); i++ {
		if b[i] < '0' || b[i] > '9' {
			return false
		}
	}
	return true
}

// ReadDiskHits reads all public hit metadata from hit-*.txt files inside jobDir, newest first.
// Results are cached by (path, size, mtime) so repeated SSE ticks avoid redundant disk reads.
func ReadDiskHits(jobDir string) []StatusHit {
	if jobDir == "" {
		return nil
	}
	entries, err := os.ReadDir(jobDir)
	if err != nil {
		return nil
	}
	var out []StatusHit
	for _, e := range entries {
		if e.IsDir() {
			continue
		}
		name := e.Name()
		if !strings.HasPrefix(name, "hit-") || !strings.HasSuffix(name, ".txt") {
			continue
		}
		fi, err := e.Info()
		if err != nil || fi.Size() <= 0 || fi.Size() > maxHitFileBytes {
			continue
		}
		fullPath := filepath.Join(jobDir, name)
		sz := fi.Size()
		mt := fi.ModTime().UnixNano()

		hitCacheMu.Lock()
		cached, hitOK := hitCache[fullPath]
		hitCacheMu.Unlock()

		if hitOK && cached.size == sz && cached.modUnixNano == mt {
			if cached.ok {
				out = append(out, cloneStatusHit(cached.hit))
			}
			continue
		}

		raw, err := lock.ReadFileShared(fullPath)
		if err != nil {
			clear(raw)
			continue
		}
		parsed, ok := ParseHitFilePublic(raw, name, fi.ModTime())
		clear(raw)

		hitCacheMu.Lock()
		if len(hitCache) > 2048 {
			hitCache = make(map[string]cachedHitEntry)
		}
		hitCache[fullPath] = cachedHitEntry{size: sz, modUnixNano: mt, hit: parsed, ok: ok}
		hitCacheMu.Unlock()

		if ok {
			out = append(out, cloneStatusHit(parsed))
		}
	}
	sortStatusHitsNewestFirst(out)
	return out
}

func cloneStatusHit(h StatusHit) StatusHit {
	cp := h
	if h.File != nil {
		f := *h.File
		cp.File = &f
	}
	if len(h.Targets) > 0 {
		cp.Targets = append([]string(nil), h.Targets...)
	}
	if len(h.Files) > 0 {
		cp.Files = append([]string(nil), h.Files...)
	}
	return cp
}

func statusHitKey(h StatusHit) string {
	if h.UQ != "" || h.EQ != "" {
		return "addr:" + h.UQ + "|" + h.EQ
	}
	if h.Index != "" && h.Index != "0" {
		return "idx:" + h.Index
	}
	if h.File != nil {
		return "file:" + *h.File
	}
	return ""
}

func compareDecStringsDesc(a, b string) int {
	if len(a) != len(b) {
		if len(a) > len(b) {
			return -1
		}
		return 1
	}
	if a > b {
		return -1
	}
	if a < b {
		return 1
	}
	return 0
}

func sortStatusHitsNewestFirst(hits []StatusHit) {
	sort.SliceStable(hits, func(i, j int) bool {
		if hits[i].TS != hits[j].TS {
			return hits[i].TS > hits[j].TS
		}
		if hits[i].Index != hits[j].Index {
			return compareDecStringsDesc(hits[i].Index, hits[j].Index) < 0
		}
		fi, fj := "", ""
		if hits[i].File != nil {
			fi = *hits[i].File
		}
		if hits[j].File != nil {
			fj = *hits[j].File
		}
		return fi > fj
	})
}

// MergeDiskHits combines live status.json recent_hits with saved hit-*.txt files in jobDir.
// This ensures resumed jobs retain previously found addresses (C resets its in-memory ring on
// --resume) and jobs with >8 hits display all saved addresses in Search and History.
func MergeDiskHits(jobDir string, statusHits []StatusHit) []StatusHit {
	diskHits := ReadDiskHits(jobDir)
	if len(diskHits) == 0 {
		if len(statusHits) == 0 {
			return statusHits
		}
		out := make([]StatusHit, len(statusHits))
		for i := range statusHits {
			out[i] = cloneStatusHit(statusHits[i])
		}
		return out
	}

	seenIdx := make(map[string]int, len(statusHits)+len(diskHits))
	merged := make([]StatusHit, 0, len(statusHits)+len(diskHits))
	for _, h := range statusHits {
		k := statusHitKey(h)
		if k != "" {
			seenIdx[k] = len(merged)
		}
		merged = append(merged, cloneStatusHit(h))
	}
	for _, h := range diskHits {
		k := statusHitKey(h)
		if k != "" {
			if idx, exists := seenIdx[k]; exists {
				if merged[idx].MatchedForm == "" && h.MatchedForm != "" {
					merged[idx].MatchedForm = h.MatchedForm
				}
				continue
			}
			seenIdx[k] = len(merged)
		}
		merged = append(merged, h)
	}
	sortStatusHitsNewestFirst(merged)
	return merged
}
