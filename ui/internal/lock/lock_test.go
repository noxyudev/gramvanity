package lock

import (
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"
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
	if killed, err := TerminateVerified(pid, tok+"-wrong"); killed || !errors.Is(err, ErrIdentityMismatch) {
		t.Fatalf("TerminateVerified with wrong token: got killed=%v err=%v, want false / ErrIdentityMismatch", killed, err)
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
		t.Fatalf("expected absolute path inside data/jobs/ to pass: %v", err)
	}
	goodRes := filepath.Join(root, "results", "job-legacy")
	if _, err := ValidateManagedPath(root, goodRes, true); err != nil {
		t.Fatalf("expected absolute path inside results/ to pass: %v", err)
	}
	bad := filepath.Join(root, "data", "..", "config", "secret.json")
	if _, err := ValidateManagedPath(root, bad, true); err == nil {
		t.Fatal("expected traversal outside data/jobs/ to fail")
	}
}

func TestValidateManagedPathBlocksLocksContainersControlsAndADS(t *testing.T) {
	root := t.TempDir()
	rejected := []struct {
		name string
		path string
	}{
		{"data_root", filepath.Join(root, "data")},
		{"data_jobs_container", filepath.Join(root, "data", "jobs")},
		{"data_jobs_dotdot_container", filepath.Join(root, "data", "jobs", "job-1", "..")},
		{"results_container", filepath.Join(root, "results")},
		{"sibling_prefix_jobs", filepath.Join(root, "data", "jobs_other", "job-1")},
		{"sibling_prefix_results", filepath.Join(root, "results_other", "job-1")},
		{"data_locks_dir", filepath.Join(root, "data", "locks")},
		{"data_locks_file", filepath.Join(root, "data", "locks", "gpu-0123456789abcdef0123456789abcdef.lock")},
		{"data_history_file", filepath.Join(root, "data", "history", "index.json")},
		{"control_nul", filepath.Join(root, "data", "jobs", "job\x00bad")},
		{"control_lf", filepath.Join(root, "data", "jobs", "job\nbad")},
		{"control_esc", filepath.Join(root, "data", "jobs", "job\x1bbad")},
		{"control_del", filepath.Join(root, "data", "jobs", "job\x7fbad")},
	}
	for _, tc := range rejected {
		t.Run(tc.name, func(t *testing.T) {
			if got, err := ValidateManagedPath(root, tc.path, true); err == nil {
				t.Fatalf("expected %s (%q) to be rejected, got %q", tc.name, tc.path, got)
			}
		})
	}
	if runtime.GOOS == "windows" {
		ads := filepath.Join(root, "data", "jobs", "job-1", "job.checkpoint:ads")
		if got, err := ValidateManagedPath(root, ads, true); err == nil {
			t.Fatalf("expected Windows ADS path %q to be rejected, got %q", ads, got)
		}
	}
}

func TestValidateManagedPathRejectsDanglingSymlinkOrJunction(t *testing.T) {
	root := t.TempDir()
	outside := t.TempDir()
	jobsDir := filepath.Join(root, "data", "jobs")
	if err := os.MkdirAll(jobsDir, 0o700); err != nil {
		t.Fatal(err)
	}

	// 1. Dangling symlink pointing outside root (directly and as parent dir).
	checkedAny := false
	danglingTarget := filepath.Join(outside, "does-not-exist")
	danglingLink := filepath.Join(jobsDir, "dangling-link")
	if err := os.Symlink(danglingTarget, danglingLink); err == nil {
		checkedAny = true
		if got, err := ValidateManagedPath(root, danglingLink, true); err == nil {
			t.Fatalf("expected dangling symlink %q to be rejected, got %q", danglingLink, got)
		}
		nested := filepath.Join(danglingLink, "job.checkpoint")
		if got, err := ValidateManagedPath(root, nested, true); err == nil {
			t.Fatalf("expected path under dangling symlink %q to be rejected, got %q", nested, got)
		}

		// Cyclic symlinks (a -> b, b -> a) must fail closed both directly and nested.
		cycA := filepath.Join(jobsDir, "cyc-a")
		cycB := filepath.Join(jobsDir, "cyc-b")
		if err := os.Symlink(cycB, cycA); err != nil {
			t.Fatalf("os.Symlink cycA: %v", err)
		}
		if err := os.Symlink(cycA, cycB); err != nil {
			t.Fatalf("os.Symlink cycB: %v", err)
		}
		if got, err := ValidateManagedPath(root, cycA, true); err == nil {
			t.Fatalf("expected cyclic symlink %q to be rejected, got %q", cycA, got)
		}
		if got, err := ValidateManagedPath(root, filepath.Join(cycA, "job.checkpoint"), true); err == nil {
			t.Fatalf("expected nested path under cyclic symlink to be rejected, got %q", got)
		}
	} else if runtime.GOOS != "windows" {
		t.Fatalf("os.Symlink: %v", err)
	}

	// On POSIX non-root, an unsearchable directory (EACCES) must fail closed.
	if runtime.GOOS != "windows" && os.Geteuid() != 0 {
		noAccess := filepath.Join(jobsDir, "no-access")
		if err := os.MkdirAll(noAccess, 0o700); err != nil {
			t.Fatal(err)
		}
		if err := os.Chmod(noAccess, 0o000); err != nil {
			t.Fatal(err)
		}
		defer func() { _ = os.Chmod(noAccess, 0o700) }()
		if got, err := ValidateManagedPath(root, filepath.Join(noAccess, "job.checkpoint"), true); err == nil {
			t.Fatalf("expected EACCES path to fail closed, got %q", got)
		}
	}

	// 2. On Windows, verify both live and dangling NTFS directory junctions.
	if runtime.GOOS == "windows" {
		juncTarget := filepath.Join(outside, "junc-target")
		if err := os.MkdirAll(juncTarget, 0o700); err != nil {
			t.Fatal(err)
		}
		juncLink := filepath.Join(jobsDir, "test-junction")
		if out, err := exec.Command("cmd", "/c", "mklink", "/J", juncLink, juncTarget).CombinedOutput(); err != nil {
			if !checkedAny {
				t.Skipf("symlink and NTFS junction creation restricted in this environment: %v (%s)", err, strings.TrimSpace(string(out)))
			}
			return
		}
		checkedAny = true
		// Live junction pointing outside root must be rejected (Go 1.23+ EvalSymlinks skips junctions!).
		if got, err := ValidateManagedPath(root, juncLink, true); err == nil {
			t.Fatalf("expected live NTFS junction %q to be rejected, got %q", juncLink, got)
		}
		nestedLive := filepath.Join(juncLink, "job.checkpoint")
		if got, err := ValidateManagedPath(root, nestedLive, true); err == nil {
			t.Fatalf("expected path under live NTFS junction %q to be rejected, got %q", nestedLive, got)
		}
		// Remove target so the junction becomes dangling, and verify it is still rejected.
		if err := os.Remove(juncTarget); err != nil {
			t.Fatal(err)
		}
		if got, err := ValidateManagedPath(root, juncLink, true); err == nil {
			t.Fatalf("expected dangling NTFS junction %q to be rejected, got %q", juncLink, got)
		}
		nestedDangling := filepath.Join(juncLink, "job.checkpoint")
		if got, err := ValidateManagedPath(root, nestedDangling, true); err == nil {
			t.Fatalf("expected path under dangling NTFS junction %q to be rejected, got %q", nestedDangling, got)
		}
	}
	if !checkedAny {
		t.Skip("no symlink/junction mechanism available in this environment")
	}
}

func TestPruneStaleInstanceRecords(t *testing.T) {
	root := t.TempDir()
	tok, err := CurrentProcStart()
	if err != nil {
		t.Fatal(err)
	}
	// 1. Live self record must NOT be pruned.
	liveID := "20261230T000000Z-live01"
	if err := SaveInstanceRecord(root, &InstanceRecord{
		V: 1, LaunchID: liveID, UIPID: os.Getpid(), UIProcStart: tok, Port: 10001,
	}); err != nil {
		t.Fatal(err)
	}
	// 2. Dead UI with dead job (impossible high PID) MUST be pruned.
	deadID := "20261230T000000Z-dead01"
	if err := SaveInstanceRecord(root, &InstanceRecord{
		V: 1, LaunchID: deadID, UIPID: 99999991, UIProcStart: "12345", Port: 10002,
		Jobs: []OwnedJobRecord{{JobID: "j-dead", PID: 99999992, ProcStart: "12345", State: "running"}},
	}); err != nil {
		t.Fatal(err)
	}
	// 3. Dead UI with LIVE job (using self PID+tok) must NOT be pruned.
	orphanID := "20261230T000000Z-orph01"
	if err := SaveInstanceRecord(root, &InstanceRecord{
		V: 1, LaunchID: orphanID, UIPID: 99999993, UIProcStart: "12345", Port: 10003,
		Jobs: []OwnedJobRecord{{JobID: "j-live", PID: os.Getpid(), ProcStart: tok, State: "running"}},
	}); err != nil {
		t.Fatal(err)
	}

	pruned := PruneStaleInstanceRecords(root, "exclude-me")
	if pruned != 1 {
		t.Fatalf("PruneStaleInstanceRecords = %d, want 1", pruned)
	}
	if _, err := os.Stat(InstanceRecordPath(root, deadID)); !os.IsNotExist(err) {
		t.Fatalf("expected dead record to be pruned")
	}
	if _, err := os.Stat(InstanceRecordPath(root, liveID)); err != nil {
		t.Fatalf("expected live UI record to remain: %v", err)
	}
	if _, err := os.Stat(InstanceRecordPath(root, orphanID)); err != nil {
		t.Fatalf("expected live-job orphan record to remain: %v", err)
	}

	// Recycled PID (live self PID with wrong proc_start) MUST be pruned as dead.
	recycledID := "20261230T000000Z-recy01"
	if err := SaveInstanceRecord(root, &InstanceRecord{
		V: 1, LaunchID: recycledID, UIPID: os.Getpid(), UIProcStart: tok + "-stale", Port: 10004,
	}); err != nil {
		t.Fatal(err)
	}
	if p := PruneStaleInstanceRecords(root, "exclude-me"); p != 1 {
		t.Fatalf("expected recycled-PID record to be pruned (got %d, want 1)", p)
	}

	// Mismatched LaunchID inside JSON filename must be ignored by LoadAllInstanceRecords.
	mismatchPath := filepath.Join(root, "config", "ui-run-filename-id.json")
	if err := os.WriteFile(mismatchPath, []byte(`{"v":1,"launch_id":"../other","ui_pid":99999999,"ui_proc_start":"1"}`), 0o600); err != nil {
		t.Fatal(err)
	}
	recs, err := LoadAllInstanceRecords(root)
	if err != nil {
		t.Fatal(err)
	}
	for _, r := range recs {
		if r.LaunchID == "../other" {
			t.Fatal("LoadAllInstanceRecords must reject mismatched filename/LaunchID")
		}
	}

	// TerminateVerified on a non-existent PID returns (false, nil).
	if killed, err := TerminateVerified(99999999, "12345"); killed || err != nil {
		t.Fatalf("TerminateVerified(dead pid) = (%v, %v), want (false, nil)", killed, err)
	}
	// TerminateVerified on self with wrong proc_start returns ErrIdentityMismatch.
	if killed, err := TerminateVerified(os.Getpid(), tok+"-mismatch"); killed || !errors.Is(err, ErrIdentityMismatch) {
		t.Fatalf("TerminateVerified(wrong start) = (%v, %v), want (false, ErrIdentityMismatch)", killed, err)
	}
}

func TestStopEventRoundTrip(t *testing.T) {
	lid, err := GenerateLaunchID()
	if err != nil {
		t.Fatal(err)
	}
	ch, cleanup := WatchStopEvent(lid)
	defer cleanup()
	if runtime.GOOS != "windows" {
		if SignalStopEvent(lid) {
			t.Fatal("expected SignalStopEvent false on non-Windows")
		}
		return
	}
	if !SignalStopEvent(lid) {
		t.Fatal("expected SignalStopEvent true on Windows")
	}
	select {
	case <-ch:
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for stop event")
	}
}
