package lock

import (
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestProcStartAndVerifySelf(t *testing.T) {
	tok, err := CurrentProcStart()
	if err != nil {
		t.Fatalf("CurrentProcStart: %v", err)
	}
	if tok == "" || tok == "0" {
		t.Fatalf("unexpected empty/zero proc_start: %q", tok)
	}
	pid := os.Getpid()
	alive, verified, err := VerifyProcess(pid, tok)
	if err != nil {
		t.Fatalf("VerifyProcess self: %v", err)
	}
	if !alive || !verified {
		t.Fatalf("expected self alive=true verified=true, got alive=%v verified=%v", alive, verified)
	}
	// Recycled/wrong creation token must fail verification and refuse termination.
	alive2, verified2, err := VerifyProcess(pid, tok+"-wrong")
	if err != nil {
		t.Fatalf("VerifyProcess wrong token: %v", err)
	}
	if !alive2 || verified2 {
		t.Fatalf("expected alive=true verified=false for mismatched token, got alive=%v verified=%v", alive2, verified2)
	}
	if err := TerminateVerified(pid, tok+"-wrong"); !errors.Is(err, ErrIdentityMismatch) {
		t.Fatalf("TerminateVerified with wrong token: got %v, want ErrIdentityMismatch", err)
	}
}

func TestJobClaimExclusiveAndNoDelete(t *testing.T) {
	dir := t.TempDir()
	c1, err := AcquireJobClaim(dir)
	if err != nil {
		t.Fatalf("AcquireJobClaim #1: %v", err)
	}
	// Contending claim must return ErrBusy.
	if _, err := AcquireJobClaim(dir); !errors.Is(err, ErrBusy) {
		_ = c1.Release()
		t.Fatalf("AcquireJobClaim #2 while held: got %v, want ErrBusy", err)
	}
	if err := c1.Release(); err != nil {
		t.Fatalf("Release: %v", err)
	}
	// Lock file must remain on disk (never deleted).
	if _, err := os.Stat(filepath.Join(dir, "ui-job.lock")); err != nil {
		t.Fatalf("ui-job.lock should not be deleted on Release: %v", err)
	}
	// Immediate re-acquire must succeed.
	c2, err := AcquireJobClaim(dir)
	if err != nil {
		t.Fatalf("AcquireJobClaim after Release: %v", err)
	}
	_ = c2.Release()
}

func TestInstanceRecordRoundTripAndNoTokens(t *testing.T) {
	root := t.TempDir()
	lid, err := GenerateLaunchID()
	if err != nil {
		t.Fatalf("GenerateLaunchID: %v", err)
	}
	tok, err := CurrentProcStart()
	if err != nil {
		t.Fatalf("CurrentProcStart: %v", err)
	}
	rec := &InstanceRecord{
		V:           1,
		LaunchID:    lid,
		UIPID:       os.Getpid(),
		UIProcStart: tok,
		Port:        12345,
		Jobs: []OwnedJobRecord{{
			JobID:  "job-test",
			JobDir: filepath.Join(root, "data", "jobs", "job-test"),
			State:  "preparing",
		}},
	}
	if err := SaveInstanceRecord(root, rec); err != nil {
		t.Fatalf("SaveInstanceRecord: %v", err)
	}
	raw, err := os.ReadFile(InstanceRecordPath(root, lid))
	if err != nil {
		t.Fatalf("read instance record: %v", err)
	}
	if strings.Contains(string(raw), "token") || strings.Contains(string(raw), "phrase") {
		t.Fatalf("instance record must never contain token or phrase: %s", string(raw))
	}
	live, err := ListLiveInstances(root)
	if err != nil {
		t.Fatalf("ListLiveInstances: %v", err)
	}
	if len(live) != 1 || live[0].LaunchID != lid || live[0].Port != 12345 {
		t.Fatalf("unexpected live instances: %+v", live)
	}
	if err := RemoveInstanceRecord(root, lid); err != nil {
		t.Fatalf("RemoveInstanceRecord: %v", err)
	}
	live2, err := ListLiveInstances(root)
	if err != nil {
		t.Fatalf("ListLiveInstances after remove: %v", err)
	}
	if len(live2) != 0 {
		t.Fatalf("expected 0 live instances after remove, got %d", len(live2))
	}
}

func TestParseProcStat(t *testing.T) {
	// Normal process name with spaces and nested parentheses.
	raw := "12345 (gram (vanity) v1) S 1 12345 12345 0 -1 4194304 100 0 0 0 10 2 0 0 20 0 4 0 987654321 10000 50"
	st, start, pgid, ok := ParseProcStat(raw)
	if !ok || st != 'S' || start != "987654321" || pgid != 12345 {
		t.Fatalf("ParseProcStat nested parens: got (%c, %q, %d, %v)", st, start, pgid, ok)
	}
	// Zombie process state.
	rawZ := "99 (dead proc) Z 1 99 99 0 -1 0 0 0 0 0 0 0 0 0 20 0 1 0 44444 0 0"
	stZ, startZ, _, okZ := ParseProcStat(rawZ)
	if !okZ || stZ != 'Z' || startZ != "44444" {
		t.Fatalf("ParseProcStat zombie: got (%c, %q, %v)", stZ, startZ, okZ)
	}
	// Truncated/malformed line rejected.
	if _, _, _, ok := ParseProcStat("123 (bad) S 1 2"); ok {
		t.Fatal("expected malformed /proc/stat line to fail")
	}
}

func TestValidateManagedPathRequireAbs(t *testing.T) {
	root := t.TempDir()
	if _, err := ValidateManagedPath(root, "data/jobs/rel", true); err == nil {
		t.Fatal("expected relative path to be rejected when requireAbs=true")
	}
	good := filepath.Join(root, "data", "jobs", "job-new")
	if _, err := ValidateManagedPath(root, good, true); err != nil {
		t.Fatalf("expected absolute path inside data/ to pass: %v", err)
	}
	bad := filepath.Join(root, "data", "..", "config", "secret.json")
	if _, err := ValidateManagedPath(root, bad, true); err == nil {
		t.Fatal("expected traversal outside data/ to fail")
	}
}
