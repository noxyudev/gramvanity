package jobs

import (
	"fmt"
	"os"
	"path/filepath"
	"testing"

	"gramvanity/ui/internal/lock"
)

func TestValidateManagedPathBlocksTraversal(t *testing.T) {
	root := t.TempDir()
	good := filepath.Join(root, "data", "jobs", "job-1")
	if err := os.MkdirAll(good, 0o700); err != nil {
		t.Fatal(err)
	}
	if _, err := ValidateManagedPath(root, good); err != nil {
		t.Fatalf("expected valid path inside data/jobs, got %v", err)
	}
	// Traversal outside root must fail.
	bad := filepath.Join(root, "data", "jobs", "..", "..", "..", "etc")
	if _, err := ValidateManagedPath(root, bad); err == nil {
		t.Fatal("expected traversal path to be rejected")
	}
	// Config dir is outside data/ and results/ and must fail.
	cfg := filepath.Join(root, "config", "settings.json")
	if _, err := ValidateManagedPath(root, cfg); err == nil {
		t.Fatal("expected config path to be rejected")
	}
}

func TestScanAndDelete(t *testing.T) {
	root := t.TempDir()
	j1 := filepath.Join(root, "data", "jobs", "job-20261217-010000-a1b2")
	j2 := filepath.Join(root, "results", "job-20261217-000000")
	if err := os.MkdirAll(j1, 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.MkdirAll(j2, 0o700); err != nil {
		t.Fatal(err)
	}
	_ = os.WriteFile(filepath.Join(j1, "ui-job.json"), []byte(`{"v":1,"job_id":"job-1","spec":{"mode":"tg-wallet"}}`), 0o600)
	_ = os.WriteFile(filepath.Join(j2, "job.checkpoint"), []byte("format = gramvanity-checkpoint\n"), 0o600)
	_ = os.WriteFile(filepath.Join(j2, "hit-t1-0.txt"), []byte("HIT\n"), 0o600)

	list, err := Scan(root)
	if err != nil {
		t.Fatalf("Scan: %v", err)
	}
	if len(list) != 2 {
		t.Fatalf("expected 2 jobs, got %d", len(list))
	}
	if err := DeleteJob(root, j1); err != nil {
		t.Fatalf("DeleteJob: %v", err)
	}
	if _, err := os.Stat(j1); !os.IsNotExist(err) {
		t.Fatalf("expected deleted job dir to be gone")
	}
}

func TestScanOverlaysProcessGoneOnDeadNonTerminalStatus(t *testing.T) {
	root := t.TempDir()
	jDead := filepath.Join(root, "data", "jobs", "job-20261230-010000-dead")
	if err := os.MkdirAll(jDead, 0o700); err != nil {
		t.Fatal(err)
	}
	const staleStatus = `{"v":1,"ts":1760000000.1,"run":"20261230T010000Z-abcdef","pid":99999999,"state":"searching","mode":"tg-wallet","phrases":"1000","hits":0}`
	if err := os.WriteFile(filepath.Join(jDead, "status.json"), []byte(staleStatus), 0o600); err != nil {
		t.Fatal(err)
	}

	list, err := Scan(root)
	if err != nil {
		t.Fatalf("Scan: %v", err)
	}
	if len(list) != 1 {
		t.Fatalf("expected 1 job, got %d", len(list))
	}
	got := list[0]
	if got.Live {
		t.Fatalf("expected dead job Live=false")
	}
	if got.State != "failed" || got.Reason == nil || *got.Reason != "process_gone" {
		t.Fatalf("expected dead non-terminal status to overlay failed/process_gone, got state=%q reason=%v", got.State, got.Reason)
	}
	// Disk status.json must never be mutated by Scan.
	raw, err := os.ReadFile(filepath.Join(jDead, "status.json"))
	if err != nil || string(raw) != staleStatus {
		t.Fatalf("Scan must never edit status.json on disk: %q (err=%v)", string(raw), err)
	}
}

func TestDeleteJobRefusesLiveRunningJob(t *testing.T) {
	root := t.TempDir()
	jLive := filepath.Join(root, "data", "jobs", "job-20261230-020000-live")
	if err := os.MkdirAll(jLive, 0o700); err != nil {
		t.Fatal(err)
	}
	tok, err := lock.CurrentProcStart()
	if err != nil {
		t.Fatal(err)
	}
	rl := fmt.Sprintf(`{"v":1,"pid":%d,"proc_start":%q,"run":"20261230T020000Z-123456","mode":"tg-wallet"}`, os.Getpid(), tok)
	if err := os.WriteFile(filepath.Join(jLive, "run.lock"), []byte(rl), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := DeleteJob(root, jLive); err == nil {
		t.Fatal("expected DeleteJob to refuse deleting a live verified job")
	}
	if _, err := os.Stat(jLive); err != nil {
		t.Fatalf("live job directory should still exist: %v", err)
	}
}

func TestDeleteJobFailClosedOnCorruptAndPreparing(t *testing.T) {
	root := t.TempDir()
	// 1. Corrupt run.lock must refuse deletion (fail-closed).
	jCorrupt := filepath.Join(root, "data", "jobs", "job-20261230-030000-corrupt")
	if err := os.MkdirAll(jCorrupt, 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(jCorrupt, "run.lock"), []byte("{not-json"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := DeleteJob(root, jCorrupt); err == nil {
		t.Fatal("expected DeleteJob to fail closed on corrupt run.lock")
	}

	// 2. run.lock with PID > 0 and empty proc_start must refuse deletion.
	jNoStart := filepath.Join(root, "data", "jobs", "job-20261230-030001-nostart")
	if err := os.MkdirAll(jNoStart, 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(jNoStart, "run.lock"), []byte(`{"v":1,"pid":12345,"proc_start":""}`), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := DeleteJob(root, jNoStart); err == nil {
		t.Fatal("expected DeleteJob to fail closed when run.lock has PID without proc_start")
	}

	// 3. Live UI instance owning a preparing job (no run.lock / no ui-job.lock yet) must refuse deletion.
	jPrep := filepath.Join(root, "data", "jobs", "job-20261230-030002-prep")
	if err := os.MkdirAll(jPrep, 0o700); err != nil {
		t.Fatal(err)
	}
	tok, err := lock.CurrentProcStart()
	if err != nil {
		t.Fatal(err)
	}
	lid, err := lock.GenerateLaunchID()
	if err != nil {
		t.Fatal(err)
	}
	rec := &lock.InstanceRecord{
		V:           1,
		LaunchID:    lid,
		UIPID:       os.Getpid(),
		UIProcStart: tok,
		Port:        12345,
		Jobs: []lock.OwnedJobRecord{{
			JobID:  "job-20261230-030002-prep",
			JobDir: jPrep,
			State:  "preparing",
		}},
	}
	if err := lock.SaveInstanceRecord(root, rec); err != nil {
		t.Fatal(err)
	}
	if err := DeleteJob(root, jPrep); err == nil {
		t.Fatal("expected DeleteJob to refuse deleting a job in preparing state owned by a live UI instance")
	}
}
