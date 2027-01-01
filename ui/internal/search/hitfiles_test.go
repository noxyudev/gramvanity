package search

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestParseHitFilePublicAndMergeDiskHits(t *testing.T) {
	dir := t.TempDir()

	// Sample deterministic hit file with a throwaway secret key that MUST NOT leak.
	const secretKey = "deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef"
	hit1 := `=== HIT (verified) 2026-12-30T10:15:00Z
matched target t1 (MyLabel): ending "YYYY"
candidate index: 12742127
search key (SECRET, also opens every other candidate of this job): ` + secretKey + `
checkpoint: D:\jobs\job-1\job.checkpoint
mode: tg-wallet, 24 words = two BIP39-12 halves (anchor + signing)
address UQ (non-bounceable, shown by wallets): UQDPyybY6eURHIaaaaaaaaaaaaaaaaaaaaaaaaaavao_M_YYYY
address EQ (bounceable): EQDPyybY6eURHIaaaaaaaaaaaaaaaaaaaaaaaaaavao_M_YYYY
independent checks: CPU re-derivation OK, tonutils-go OK
replay the 24 words: ./gramvanity --mode tg-wallet --derive ` + secretKey + ` 12742127
`
	hit2 := `=== UNVERIFIED HIT, DO NOT USE 2026-12-30T10:20:00Z
matched target ZZZZ: ending "ZZZZ"
matched target VIP: prefix "A"
candidate index: 24995509
address UQ (non-bounceable, shown by wallets): UQDdMxlumLDYaaaaaaaaaaaaaaaaaaaaaaaaaaaaXUGGgIZZZZ
address EQ (bounceable): EQDdMxlumLDYaaaaaaaaaaaaaaaaaaaaaaaaaaaaXUGGgIZZZZ
`
	if err := os.WriteFile(filepath.Join(dir, "hit-YYYY-12742127.txt"), []byte(hit1), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "hit-ZZZZ-24995509.txt"), []byte(hit2), 0o600); err != nil {
		t.Fatal(err)
	}
	// Non-hit file must be ignored.
	if err := os.WriteFile(filepath.Join(dir, "stop-20261230.txt"), []byte("stopped\n"), 0o600); err != nil {
		t.Fatal(err)
	}

	// Simulate --resume where status.json has an empty recent_hits ring.
	merged := MergeDiskHits(dir, nil)
	if len(merged) != 2 {
		t.Fatalf("expected 2 merged disk hits, got %d: %+v", len(merged), merged)
	}
	// Zero secret leakage check.
	rawJSON, _ := json.Marshal(merged)
	if strings.Contains(string(rawJSON), secretKey) || strings.Contains(string(rawJSON), "--derive") {
		t.Fatalf("secret leaked into parsed StatusHit JSON: %s", string(rawJSON))
	}
	// Newest first (10:20 before 10:15).
	if merged[0].Index != "24995509" || merged[0].Verified || len(merged[0].Targets) != 2 || merged[0].Targets[0] != "ZZZZ" || merged[0].Targets[1] != "VIP" {
		t.Fatalf("unexpected newest hit: %+v", merged[0])
	}
	// "t1 (MyLabel)" extracts "MyLabel" matching status.json.
	if merged[1].Index != "12742127" || !merged[1].Verified || merged[1].UQ != "UQDPyybY6eURHIaaaaaaaaaaaaaaaaaaaaaaaaaavao_M_YYYY" || len(merged[1].Targets) != 1 || merged[1].Targets[0] != "MyLabel" {
		t.Fatalf("unexpected older hit: %+v", merged[1])
	}

	// Verify ParseHitFilePublic does not alias the caller's []byte after clear(raw).
	rawCopy := []byte(hit1)
	parsedCopy, ok := ParseHitFilePublic(rawCopy, "hit-YYYY-12742127.txt", time.Time{})
	clear(rawCopy)
	if !ok || parsedCopy.UQ != "UQDPyybY6eURHIaaaaaaaaaaaaaaaaaaaaaaaaaavao_M_YYYY" ||
		parsedCopy.EQ != "EQDPyybY6eURHIaaaaaaaaaaaaaaaaaaaaaaaaaavao_M_YYYY" ||
		parsedCopy.Index != "12742127" || parsedCopy.TS != "2026-12-30T10:15:00Z" ||
		len(parsedCopy.Targets) != 1 || parsedCopy.Targets[0] != "MyLabel" {
		t.Fatalf("parsed hit corrupted after clear(raw): %+v", parsedCopy)
	}

	// Deduplication: when status.json already contains hit2 + a brand-new hit3, no duplicates occur.
	f3 := "hit-7777-34805258.txt"
	live := []StatusHit{
		{
			Index:    "34805258",
			UQ:       "UQAxcOWMm_RUBraaaaaaaaaaaaaaaaaaaaaaaaaaZnEOWP7777",
			EQ:       "EQAxcOWMm_RUBraaaaaaaaaaaaaaaaaaaaaaaaaaZnEOWP7777",
			Targets:  []string{"7777"},
			Verified: true,
			Saved:    true,
			File:     &f3,
			TS:       "2026-12-30T10:25:00Z",
		},
		{
			Index:    "24995509",
			UQ:       "UQDdMxlumLDYaaaaaaaaaaaaaaaaaaaaaaaaaaaaXUGGgIZZZZ",
			EQ:       "EQDdMxlumLDYaaaaaaaaaaaaaaaaaaaaaaaaaaaaXUGGgIZZZZ",
			Targets:  []string{"ZZZZ", "VIP"},
			Verified: false,
			Saved:    true,
			TS:       "2026-12-30T10:20:00Z",
		},
	}
	merged2 := MergeDiskHits(dir, live)
	if len(merged2) != 3 {
		t.Fatalf("expected 3 deduped hits, got %d: %+v", len(merged2), merged2)
	}
	if merged2[0].Index != "34805258" || merged2[1].Index != "24995509" || merged2[2].Index != "12742127" {
		t.Fatalf("unexpected order after merge: %+v", merged2)
	}

	// Random-mode dedup: status.json has Index="0" while hit-*.txt has no candidate index line.
	randDir := t.TempDir()
	const throwawayPhrase = "abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about"
	randHit := "=== HIT (verified) 2026-12-30T11:00:00Z\nmatched target RAND: ending \"RAND\"\nphrase (12 words, SECRET): " + throwawayPhrase + "\naddress UQ (non-bounceable): UQrandAddr0000000000000000000000000000000000RAND\naddress EQ (bounceable): EQrandAddr0000000000000000000000000000000000RAND\n"
	if err := os.WriteFile(filepath.Join(randDir, "hit-RAND-20261230.txt"), []byte(randHit), 0o600); err != nil {
		t.Fatal(err)
	}
	randMerged := MergeDiskHits(randDir, []StatusHit{{
		Index: "0", UQ: "UQrandAddr0000000000000000000000000000000000RAND", EQ: "EQrandAddr0000000000000000000000000000000000RAND",
		Targets: []string{"RAND"}, Verified: true, Saved: true, TS: "2026-12-30T11:00:00Z",
	}})
	if len(randMerged) != 1 {
		t.Fatalf("random-mode hit should dedup to 1, got %d", len(randMerged))
	}
	randJSON, _ := json.Marshal(randMerged)
	if strings.Contains(string(randJSON), "abandon") {
		t.Fatalf("random-mode phrase leaked into JSON: %s", string(randJSON))
	}

	// More than 8 hits (no 8-hit ring cap when reading from disk).
	manyDir := t.TempDir()
	for i := 1; i <= 12; i++ {
		body := fmt.Sprintf("=== HIT (verified) 2026-12-30T12:%02d:00Z\nmatched target T%d: ending \"AA\"\ncandidate index: %d\naddress UQ (x): UQmany%040d\n", i, i, i*100, i)
		if err := os.WriteFile(filepath.Join(manyDir, fmt.Sprintf("hit-T%d-%d.txt", i, i*100)), []byte(body), 0o600); err != nil {
			t.Fatal(err)
		}
	}
	if many := MergeDiskHits(manyDir, nil); len(many) != 12 {
		t.Fatalf("expected all 12 disk hits without 8-hit cap, got %d", len(many))
	}

	// Fallback timestamp from modTime when header lacks ISO timestamp.
	parsed, ok := ParseHitFilePublic([]byte("candidate index: 5\naddress UQ (x): UQabc\n"), "hit-x-5.txt", time.Unix(1700000000, 0))
	if !ok || parsed.TS == "" || parsed.UQ != "UQabc" {
		t.Fatalf("unexpected fallback parse: ok=%v %+v", ok, parsed)
	}
}

func TestParseHitFileMatchedFormBackfill(t *testing.T) {
	mfDir := t.TempDir()
	hitTxt := "=== HIT (verified) 2027-01-01T00:00:00Z\n" +
		"matched target WWWW: suffix WWWW\n" +
		"matched form: EQ\n" +
		"candidate index: 42\n" +
		"address UQ (non-bounceable): UQaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa1111\n" +
		"address EQ (bounceable): EQaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaWWWW\n"
	if err := os.WriteFile(filepath.Join(mfDir, "hit-WWWW-42.txt"), []byte(hitTxt), 0o600); err != nil {
		t.Fatalf("write hit file: %v", err)
	}
	statusHits := []StatusHit{{
		Index:    "42",
		UQ:       "UQaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa1111",
		EQ:       "EQaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaWWWW",
		Targets:  []string{"WWWW"},
		Verified: true,
		Saved:    true,
		TS:       "2027-01-01T00:00:00Z",
	}}
	merged := MergeDiskHits(mfDir, statusHits)
	if len(merged) != 1 || merged[0].MatchedForm != "EQ" {
		t.Fatalf("expected backfilled MatchedForm=EQ, got %+v", merged)
	}
}
