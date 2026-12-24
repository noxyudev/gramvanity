package jobs

import (
	"os"
	"path/filepath"
	"testing"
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
