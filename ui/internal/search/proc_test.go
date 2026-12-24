package search

import (
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"testing"
	"time"

	"gramvanity/ui/internal/lock"
)

func buildFakeSearch(t *testing.T) string {
	t.Helper()
	exe := filepath.Join(t.TempDir(), "fakesearch")
	if runtime.GOOS == "windows" {
		exe += ".exe"
	}
	cmd := exec.Command("go", "build", "-o", exe, "../../testdata/fakesearch")
	if out, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("build fakesearch: %v\n%s", err, string(out))
	}
	return exe
}

func TestSupervisorStartStopAndAdopt(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()

	lid1, _ := lock.GenerateLaunchID()
	sup1, err := NewSupervisor(root, fakeBin, lid1, 18080)
	if err != nil {
		t.Fatalf("NewSupervisor 1: %v", err)
	}
	sup1.SetTimeouts(5*time.Second, 2*time.Second)
	sup1.StartBackground()

	v, err := sup1.Start(SearchSpec{
		Mode:    "tg-wallet",
		Form:    "uq",
		Net:     "mainnet",
		Power:   65,
		Device:  0,
		Verify:  true,
		Targets: []TargetSpec{{Label: "HELLO", Suffixes: []string{"HELLO"}, Count: 1}},
	})
	if err != nil {
		sup1.Shutdown()
		t.Fatalf("Start: %v", err)
	}
	if v.PID <= 0 || v.ProcStart == "" {
		sup1.Shutdown()
		t.Fatalf("expected pid and proc_start after spawn, got %+v", v)
	}

	// Wait until searching status and run.lock appear.
	deadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(deadline) {
		cur := sup1.View()
		if cur.Status != nil && cur.Status.State == "searching" && cur.Run != "" {
			v = cur
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if v.Status == nil || v.Status.State != "searching" {
		sup1.Shutdown()
		t.Fatalf("fakesearch did not reach searching state: %+v", v)
	}

	// Simulate sidecar shutdown/crash: Shutdown releases claim WITHOUT killing C!
	sup1.Shutdown()
	alive, verified, err := lock.VerifyProcess(v.PID, v.ProcStart)
	if err != nil || !alive || !verified {
		t.Fatalf("C search must survive sidecar exit! alive=%v verified=%v err=%v", alive, verified, err)
	}

	// Start a second sidecar instance and verify it adopts the live search!
	lid2, _ := lock.GenerateLaunchID()
	sup2, err := NewSupervisor(root, fakeBin, lid2, 18081)
	if err != nil {
		t.Fatalf("NewSupervisor 2: %v", err)
	}
	sup2.SetTimeouts(5*time.Second, 2*time.Second)
	adopted, err := sup2.Adopt()
	if err != nil || !adopted {
		sup2.Shutdown()
		t.Fatalf("expected second sidecar to adopt live job, adopted=%v err=%v", adopted, err)
	}
	sup2.StartBackground()
	defer sup2.Shutdown()

	av := sup2.View()
	if !av.Adopted || av.ReadOnly || av.PID != v.PID || av.Run != v.Run {
		t.Fatalf("unexpected adopted view: %+v", av)
	}

	// Stop the adopted job cleanly via control file.
	if _, err := sup2.Stop(); err != nil {
		t.Fatalf("Stop adopted job: %v", err)
	}
	stopDeadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(stopDeadline) {
		cur := sup2.View()
		if !cur.Active && cur.Status != nil && cur.Status.State == "stopped" {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	final := sup2.View()
	if final.Active || final.Status == nil || final.Status.State != "stopped" {
		t.Fatalf("expected stopped terminal state, got %+v", final)
	}
	// Log file must exist and contain fakesearch output.
	lines, err := TailLog(v.LogPath, 50)
	if err != nil || len(lines) == 0 {
		t.Fatalf("expected non-empty log file at %s, got lines=%v err=%v", v.LogPath, lines, err)
	}
	if _, err := os.Stat(filepath.Join(v.JobDir, "ui-job.json")); err != nil {
		t.Fatalf("expected ui-job.json in job dir: %v", err)
	}
}

func TestSupervisorReadOnlySecondSidecar(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()

	lid1, _ := lock.GenerateLaunchID()
	sup1, err := NewSupervisor(root, fakeBin, lid1, 18082)
	if err != nil {
		t.Fatalf("NewSupervisor 1: %v", err)
	}
	sup1.SetTimeouts(3*time.Second, 1*time.Second)
	sup1.StartBackground()
	defer sup1.Shutdown()

	v, err := sup1.Start(SearchSpec{
		Mode:    "tg-wallet",
		Form:    "uq",
		Net:     "mainnet",
		Power:   65,
		Device:  0,
		Verify:  true,
		Targets: []TargetSpec{{Label: "RO", Suffixes: []string{"RO"}, Count: 1}},
	})
	if err != nil {
		t.Fatalf("Start: %v", err)
	}

	// Wait until sup1 acquires ui-job.lock and enters running state.
	deadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(deadline) {
		cur := sup1.View()
		if cur.Status != nil && cur.Status.State == "searching" {
			sup1.mu.Lock()
			hasClaim := sup1.active != nil && sup1.active.claim != nil
			sup1.mu.Unlock()
			if hasClaim {
				v = cur
				break
			}
		}
		time.Sleep(50 * time.Millisecond)
	}

	// Second sidecar runs simultaneously and adopts the job -> MUST be read-only!
	lid2, _ := lock.GenerateLaunchID()
	sup2, err := NewSupervisor(root, fakeBin, lid2, 18083)
	if err != nil {
		t.Fatalf("NewSupervisor 2: %v", err)
	}
	adopted, err := sup2.Adopt()
	if err != nil || !adopted {
		t.Fatalf("expected sup2 to adopt live job, adopted=%v err=%v", adopted, err)
	}
	defer sup2.Shutdown()

	if !sup2.View().ReadOnly {
		t.Fatalf("expected second sidecar to be read-only while first holds ui-job.lock")
	}
	if _, err := sup2.Stop(); err == nil {
		t.Fatalf("expected read-only sidecar to refuse Stop()")
	}

	// B1 regression: second sidecar observing Job A read-only MUST still be able to start Job B!
	sup2.StartBackground()
	v2, err := sup2.Start(SearchSpec{
		Mode:    "tg-wallet",
		Form:    "uq",
		Net:     "mainnet",
		Power:   65,
		Device:  1,
		Verify:  true,
		Targets: []TargetSpec{{Label: "JOBB", Suffixes: []string{"JOBB"}, Count: 1}},
	})
	if err != nil {
		t.Fatalf("second sidecar should be able to start Job B while Job A is owned by sup1: %v", err)
	}
	defer func() {
		_, _ = sup2.Stop()
		dl := time.Now().Add(4 * time.Second)
		for time.Now().Before(dl) && sup2.View().Active {
			time.Sleep(50 * time.Millisecond)
		}
		if sup2.View().Active {
			_ = lock.TerminateVerified(v2.PID, v2.ProcStart)
		}
	}()
	if sup2.View().ReadOnly || sup2.View().PID == v.PID {
		t.Fatalf("expected sup2 to own Job B independently, got %+v", sup2.View())
	}

	// Cleanly stop via owner sup1.
	if _, err := sup1.Stop(); err != nil {
		t.Fatalf("sup1 Stop: %v", err)
	}
	stopDeadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(stopDeadline) {
		if !sup1.View().Active {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if sup1.View().Active {
		_ = lock.TerminateVerified(v.PID, v.ProcStart)
		t.Fatalf("sup1 did not stop cleanly")
	}
}

func TestSupervisorStopEscalationHardKill(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()
	t.Setenv("FAKESEARCH_IGNORE_STOP", "1")

	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, fakeBin, lid, 18084)
	if err != nil {
		t.Fatalf("NewSupervisor: %v", err)
	}
	sup.SetTimeouts(300*time.Millisecond, 200*time.Millisecond)
	sup.StartBackground()
	defer sup.Shutdown()

	v, err := sup.Start(SearchSpec{
		Mode:    "tg-wallet",
		Form:    "uq",
		Net:     "mainnet",
		Power:   65,
		Device:  0,
		Verify:  true,
		Targets: []TargetSpec{{Label: "HK", Suffixes: []string{"HK"}, Count: 1}},
	})
	if err != nil {
		t.Fatalf("Start: %v", err)
	}

	deadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(deadline) {
		cur := sup.View()
		if cur.Status != nil && cur.Status.State == "searching" {
			v = cur
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if v.Status == nil || v.Status.State != "searching" {
		t.Fatalf("fakesearch did not reach searching state: %+v", v)
	}

	if _, err := sup.Stop(); err != nil {
		t.Fatalf("Stop: %v", err)
	}

	killDeadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(killDeadline) {
		cur := sup.View()
		if !cur.Active && cur.OverlayReason == "hard_kill" {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	final := sup.View()
	if final.Active || final.OverlayReason != "hard_kill" || final.OverlayState != "failed" {
		t.Fatalf("expected hard_kill overlay after stop escalation, got %+v", final)
	}
	// status.json on disk must NOT have been rewritten by Go.
	stOnDisk, err := ReadStatusFile(v.StatusPath)
	if err != nil {
		t.Fatalf("ReadStatusFile: %v", err)
	}
	if stOnDisk.State == "stopped" || (stOnDisk.Reason != nil && *stOnDisk.Reason == "hard_kill") {
		t.Fatalf("Go must never edit C's status.json on hard_kill, got %+v", stOnDisk)
	}
}

func TestSupervisorStopMismatchRefusesKill(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()
	t.Setenv("FAKESEARCH_IGNORE_STOP", "1")

	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, fakeBin, lid, 18085)
	if err != nil {
		t.Fatalf("NewSupervisor: %v", err)
	}
	sup.SetTimeouts(200*time.Millisecond, 100*time.Millisecond)
	sup.StartBackground()
	defer sup.Shutdown()

	v, err := sup.Start(SearchSpec{
		Mode:    "tg-wallet",
		Form:    "uq",
		Net:     "mainnet",
		Power:   65,
		Device:  0,
		Verify:  true,
		Targets: []TargetSpec{{Label: "MM", Suffixes: []string{"MM"}, Count: 1}},
	})
	if err != nil {
		t.Fatalf("Start: %v", err)
	}
	realPID := v.PID
	realTok := v.ProcStart
	defer func() { _ = lock.TerminateVerified(realPID, realTok) }()

	deadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(deadline) {
		if sup.View().Status != nil {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}

	// Corrupt stored procStart to simulate PID reuse.
	sup.mu.Lock()
	sup.active.procStart = "bogus-proc-start-token"
	sup.mu.Unlock()

	if _, err := sup.Stop(); err != nil {
		t.Fatalf("Stop: %v", err)
	}

	waitDeadline := time.Now().Add(3 * time.Second)
	for time.Now().Before(waitDeadline) {
		if sup.View().OverlayReason == "cannot_safely_stop" {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if sup.View().OverlayReason != "cannot_safely_stop" {
		t.Fatalf("expected cannot_safely_stop overlay on proc_start mismatch, got %+v", sup.View())
	}
	alive, verified, err := lock.VerifyProcess(realPID, realTok)
	if err != nil || !alive || !verified {
		t.Fatalf("process must NOT be killed when proc_start mismatches! alive=%v verified=%v err=%v", alive, verified, err)
	}
}

func TestSupervisorCleanExitZeroWithoutStatus(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()
	t.Setenv("FAKESEARCH_NO_STATUS", "1")

	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, fakeBin, lid, 18086)
	if err != nil {
		t.Fatalf("NewSupervisor: %v", err)
	}
	sup.SetTimeouts(5*time.Second, 2*time.Second)
	sup.StartBackground()
	defer sup.Shutdown()

	v, err := sup.Start(SearchSpec{
		Mode:    "tg-wallet",
		Form:    "uq",
		Net:     "mainnet",
		Power:   65,
		Device:  0,
		Verify:  true,
		Targets: []TargetSpec{{Label: "NS", Suffixes: []string{"NS"}, Count: 1}},
	})
	if err != nil {
		t.Fatalf("Start: %v", err)
	}

	// Wait for run.lock to appear (no status.json written).
	dl := time.Now().Add(5 * time.Second)
	for time.Now().Before(dl) {
		if sup.View().Run != "" {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if sup.View().Run == "" {
		t.Fatalf("expected run.lock to be observed without status.json, got %+v", sup.View())
	}
	if !sup.View().StatusMissing {
		t.Fatalf("expected StatusMissing=true when running without status.json, got %+v", sup.View())
	}

	if _, err := sup.Stop(); err != nil {
		t.Fatalf("Stop: %v", err)
	}
	stopDL := time.Now().Add(5 * time.Second)
	for time.Now().Before(stopDL) {
		if !sup.View().Active {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	final := sup.View()
	if final.Active || final.OverlayState != "stopped" || final.OverlayReason != "control" {
		_ = lock.TerminateVerified(v.PID, v.ProcStart)
		t.Fatalf("expected clean exit-0 without status.json to report stopped/control, got %+v", final)
	}
}

func TestSupervisorRunLockOnlyAdoptionAndCorruptRefusal(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()

	// Write a corrupt run.lock in a separate job folder — must be ignored cleanly.
	badDir := filepath.Join(root, "results", "job-corrupt")
	if err := os.MkdirAll(badDir, 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(badDir, "run.lock"), []byte("{corrupt"), 0o600); err != nil {
		t.Fatal(err)
	}

	// Start a standalone CLI-like fakesearch writing run.lock under results/job-cli (no instance record).
	cliDir := filepath.Join(root, "results", "job-cli")
	ctrlPath := filepath.Join(cliDir, "control-cli.txt")
	cmd := exec.Command(fakeBin, "--out", cliDir, "--control", ctrlPath, "--status", filepath.Join(cliDir, "status.json"))
	if err := cmd.Start(); err != nil {
		t.Fatalf("start cli fakesearch: %v", err)
	}
	defer func() {
		_ = cmd.Process.Kill()
		_ = cmd.Wait()
	}()

	dl := time.Now().Add(5 * time.Second)
	for time.Now().Before(dl) {
		if _, err := os.Stat(filepath.Join(cliDir, "run.lock")); err == nil {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}

	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, fakeBin, lid, 18087)
	if err != nil {
		t.Fatal(err)
	}
	adopted, err := sup.Adopt()
	if err != nil || !adopted {
		t.Fatalf("expected run.lock-only adoption to succeed, adopted=%v err=%v", adopted, err)
	}
	defer sup.Shutdown()

	av := sup.View()
	if !av.Adopted || av.ReadOnly || av.PID != cmd.Process.Pid || av.ControlPath != ctrlPath {
		t.Fatalf("unexpected run.lock-only adopted view: %+v", av)
	}
}

func TestSupervisorRejectsRelativeAndOutOfRootPaths(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()
	outside := t.TempDir()

	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, fakeBin, lid, 18088)
	if err != nil {
		t.Fatal(err)
	}
	baseSpec := SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Verify: true,
		Targets: []TargetSpec{{Label: "T", Suffixes: []string{"TON"}, Count: 1}},
	}
	relSpec := baseSpec
	relSpec.OutDir = "data/jobs/relative"
	if _, err := sup.Start(relSpec); err == nil {
		t.Fatal("expected relative out_dir to be rejected")
	}
	outSpec := baseSpec
	outSpec.OutDir = filepath.Join(outside, "escape")
	if _, err := sup.Start(outSpec); err == nil {
		t.Fatal("expected out-of-root out_dir to be rejected")
	}
}
