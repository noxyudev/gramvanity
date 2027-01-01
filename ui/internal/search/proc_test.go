package search

import (
	"encoding/json"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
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
			_, _ = lock.TerminateVerified(v2.PID, v2.ProcStart)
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
		_, _ = lock.TerminateVerified(v.PID, v.ProcStart)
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
	defer func() { _, _ = lock.TerminateVerified(realPID, realTok) }()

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
		_, _ = lock.TerminateVerified(v.PID, v.ProcStart)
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

	// data/locks/ must be rejected for out_dir and checkpoint_path.
	lockSpec := baseSpec
	lockSpec.CheckpointPath = filepath.Join(root, "data", "locks", "gpu-0123456789abcdef0123456789abcdef.lock")
	if _, err := sup.Start(lockSpec); err == nil {
		t.Fatal("expected checkpoint_path inside data/locks/ to be rejected")
	}

	// Existing job directory or checkpoint file must never be overwritten on a new (non-resume) search.
	existingJob := filepath.Join(root, "data", "jobs", "job-existing")
	if err := os.MkdirAll(existingJob, 0o700); err != nil {
		t.Fatal(err)
	}
	existingCP := filepath.Join(existingJob, "job.checkpoint")
	const sentinel = "format = gramvanity-checkpoint\nkey = keep-me\n"
	if err := os.WriteFile(existingCP, []byte(sentinel), 0o600); err != nil {
		t.Fatal(err)
	}
	existDirSpec := baseSpec
	existDirSpec.OutDir = existingJob
	if _, err := sup.Start(existDirSpec); err == nil {
		t.Fatal("expected existing out_dir to be rejected on non-resume Start")
	}
	existCPSpec := baseSpec
	existCPSpec.CheckpointPath = existingCP
	if _, err := sup.Start(existCPSpec); err == nil {
		t.Fatal("expected existing checkpoint_path to be rejected on non-resume Start")
	}
	after, err := os.ReadFile(existingCP)
	if err != nil || string(after) != sentinel {
		t.Fatalf("existing checkpoint was modified: %q (err=%v)", string(after), err)
	}

	// Resuming a top-level file inside data/jobs/ must not promote the container directory to jobDir.
	topLevelCP := filepath.Join(root, "data", "jobs", "job.checkpoint")
	if err := os.WriteFile(topLevelCP, []byte(sentinel), 0o600); err != nil {
		t.Fatal(err)
	}
	topResSpec := SearchSpec{
		Power:      65,
		Verify:     true,
		ResumeFile: topLevelCP,
	}
	if _, err := sup.Start(topResSpec); err == nil {
		t.Fatal("expected resuming a top-level checkpoint directly in data/jobs/ to be rejected")
	}
}

func TestSupervisorConcurrentPollOnceSetPowerRace(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, fakeBin, lid, 18090)
	if err != nil {
		t.Fatal(err)
	}
	sup.SetTimeouts(5*time.Second, 2*time.Second)
	sup.StartBackground()
	defer sup.Shutdown()

	_, err = sup.Start(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Verify: true,
		Targets: []TargetSpec{{Label: "RACE", Suffixes: []string{"TON"}, Count: 1}},
	})
	if err != nil {
		t.Fatalf("Start: %v", err)
	}
	dl := time.Now().Add(5 * time.Second)
	for time.Now().Before(dl) {
		v := sup.View()
		if v.Status != nil && v.Status.State == "searching" {
			break
		}
		time.Sleep(30 * time.Millisecond)
	}

	// Hammer pollOnce(), SetPower(), and View() concurrently under -race (also clearing uiJobWritten once).
	done := make(chan struct{})
	go func() {
		defer close(done)
		for i := 0; i < 20; i++ {
			_, _ = sup.SetPower(40 + (i % 40))
			time.Sleep(5 * time.Millisecond)
		}
	}()
	for i := 0; i < 20; i++ {
		sup.mu.Lock()
		if sup.active != nil {
			sup.active.uiJobWritten = false
		}
		sup.mu.Unlock()
		sup.pollOnce()
		_ = sup.View()
	}
	<-done

	if _, err := sup.Stop(); err != nil {
		t.Fatalf("Stop: %v", err)
	}
	stopDL := time.Now().Add(5 * time.Second)
	for time.Now().Before(stopDL) && sup.View().Active {
		time.Sleep(30 * time.Millisecond)
	}
	if sup.View().Active {
		t.Fatal("did not stop cleanly after concurrent pollOnce/SetPower stress")
	}
	// Calling pollOnce after exit must never overwrite terminal status.
	finalBefore := sup.View()
	sup.pollOnce()
	finalAfter := sup.View()
	if finalAfter.Active || (finalBefore.Status != nil && (finalAfter.Status == nil || finalAfter.Status.State != finalBefore.Status.State)) {
		t.Fatalf("pollOnce corrupted terminal view: before=%+v after=%+v", finalBefore, finalAfter)
	}
}

func TestSupervisorResumePassesOutAndPreservesMetadata(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()
	if realRoot, err := filepath.EvalSymlinks(root); err == nil {
		root = realRoot
	}
	jobDir := filepath.Join(root, "data", "jobs", "job-merged-20261230-010101-abcd")
	if err := os.MkdirAll(jobDir, 0o700); err != nil {
		t.Fatal(err)
	}
	ckpt := filepath.Join(jobDir, "job.checkpoint")
	if err := os.WriteFile(ckpt, []byte("format = gramvanity-checkpoint\nversion = 1\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	origMeta := UIJobMetadata{
		V:          1,
		JobID:      filepath.Base(jobDir),
		LaunchID:   "old-launch",
		Created:    1700000123.5,
		Merged:     true,
		MergedFrom: []string{"job-a", "job-b"},
		MergedDone: "99999",
		MergedHits: 3,
		Spec: SearchSpec{
			Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65,
			Targets: []TargetSpec{{Label: "T1", Suffixes: []string{"TON"}, Count: 1}},
		},
	}
	rawMeta, _ := json.MarshalIndent(origMeta, "", "  ")
	if err := os.WriteFile(filepath.Join(jobDir, "ui-job.json"), rawMeta, 0o600); err != nil {
		t.Fatal(err)
	}

	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, fakeBin, lid, 18091)
	if err != nil {
		t.Fatal(err)
	}
	sup.SetTimeouts(5*time.Second, 2*time.Second)
	sup.StartBackground()
	defer sup.Shutdown()

	v, err := sup.Start(SearchSpec{
		ResumeFile:  ckpt,
		ResumeCount: 7,
		Power:       65,
		Verify:      true,
	})
	if err != nil {
		t.Fatalf("Resume Start: %v", err)
	}
	if v.Spec == nil || v.Spec.OutDir != jobDir {
		t.Fatalf("expected Resume to populate OutDir=%q, got %+v", jobDir, v.Spec)
	}
	// Wait for pollOnce to confirm run and persist updated ui-job.json.
	dl := time.Now().Add(5 * time.Second)
	for time.Now().Before(dl) {
		if cur := sup.View(); cur.Status != nil && cur.Status.State == "searching" {
			break
		}
		time.Sleep(40 * time.Millisecond)
	}
	sup.pollOnce()
	_, _ = sup.Stop()
	stopDL := time.Now().Add(5 * time.Second)
	for time.Now().Before(stopDL) && sup.View().Active {
		time.Sleep(30 * time.Millisecond)
	}

	saved, ok := readUIJobMeta(jobDir)
	if !ok {
		t.Fatal("failed to read updated ui-job.json")
	}
	if saved.Created != 1700000123.5 || !saved.Merged || saved.MergedDone != "99999" || saved.MergedHits != 3 {
		t.Fatalf("resume overwrote preserved metadata: %+v", saved)
	}
	if len(saved.Spec.Targets) != 1 || saved.Spec.Targets[0].Count != 7 {
		t.Fatalf("resume did not update target count to ResumeCount=7: %+v", saved.Spec.Targets)
	}
	foundOutFlag := false
	for i := 0; i+1 < len(saved.Argv); i++ {
		if saved.Argv[i] == "--out" && saved.Argv[i+1] == jobDir {
			foundOutFlag = true
			break
		}
	}
	if !foundOutFlag {
		t.Fatalf("expected --out %s in resume argv, got %v", jobDir, saved.Argv)
	}
}

func TestTailLogBoundedLargeFile(t *testing.T) {
	p := filepath.Join(t.TempDir(), "big.log")
	var sb strings.Builder
	// Write > 1 MiB (> maxTailLogBytes = 512 KiB) of numbered lines.
	for i := 1; i <= 20000; i++ {
		sb.WriteString("2026-12-30T00:00:00Z line-number-")
		sb.WriteString(strings.Repeat("x", 40))
		sb.WriteByte(' ')
		sb.WriteString(fmt.Sprintf("%05d\n", i))
	}
	if err := os.WriteFile(p, []byte(sb.String()), 0o600); err != nil {
		t.Fatal(err)
	}
	lines, err := TailLog(p, 10)
	if err != nil {
		t.Fatalf("TailLog: %v", err)
	}
	if len(lines) != 10 {
		t.Fatalf("TailLog len=%d, want 10", len(lines))
	}
	if !strings.HasSuffix(lines[9], "20000") || !strings.HasSuffix(lines[0], "19991") {
		t.Fatalf("unexpected tail lines: first=%q last=%q", lines[0], lines[9])
	}
}

func TestSetPowerWithoutControlFileReturnsClearError(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, "", lid, 18092)
	if err != nil {
		t.Fatal(err)
	}
	sup.mu.Lock()
	sup.active = &managedJob{
		jobID:           "job-cli",
		jobDir:          filepath.Join(root, "results", "job-cli"),
		controlPath:     "",
		pid:             os.Getpid(),
		adopted:         true,
		confirmedOwnDir: true,
		phase:           "running",
	}
	sup.mu.Unlock()
	if _, err := sup.SetPower(50); err == nil || !strings.Contains(err.Error(), "no control file") {
		t.Fatalf("expected clear 'no control file' error, got %v", err)
	}
}

func TestSupervisorClaimBusyDemoteRecoverAndAdoptUpgrade(t *testing.T) {
	root := t.TempDir()
	jobDir := filepath.Join(root, "data", "jobs", "job-claim-test")
	if err := os.MkdirAll(jobDir, 0o700); err != nil {
		t.Fatal(err)
	}
	ckpt := filepath.Join(jobDir, "job.checkpoint")
	if err := os.WriteFile(ckpt, []byte("format = gramvanity-checkpoint\nversion = 1\n"), 0o600); err != nil {
		t.Fatal(err)
	}

	// 1. Pre-held ui-job.lock blocks Resume Start immediately.
	holder, err := lock.AcquireJobClaim(jobDir)
	if err != nil {
		t.Fatal(err)
	}
	lid1, _ := lock.GenerateLaunchID()
	sup1, err := NewSupervisor(root, "", lid1, 18093)
	if err != nil {
		t.Fatal(err)
	}
	defer sup1.Shutdown()
	if _, err := sup1.Start(SearchSpec{ResumeFile: ckpt, Power: 65, Verify: true}); err == nil || !strings.Contains(err.Error(), "another UI instance") {
		_ = holder.Release()
		t.Fatalf("expected busy claim error on Resume Start, got %v", err)
	}

	// 2. Non-adopted job hitting ErrBusy in pollOnce demotes to readOnly=true, then recovers to readOnly=false once released.
	tok, _ := lock.CurrentProcStart()
	sup1.mu.Lock()
	sup1.active = &managedJob{
		jobID:           "job-claim-test",
		jobDir:          jobDir,
		launchID:        lid1,
		pid:             os.Getpid(),
		procStart:       tok,
		phase:           "running",
		confirmedOwnDir: true,
		uiJobWritten:    true,
	}
	sup1.mu.Unlock()

	sup1.pollOnce()
	if !sup1.View().ReadOnly {
		_ = holder.Release()
		t.Fatal("expected pollOnce ErrBusy to demote non-adopted job to readOnly=true")
	}

	// Release external lock -> pollOnce acquires claim and clears readOnly=false!
	_ = holder.Release()
	sup1.pollOnce()
	if sup1.View().ReadOnly {
		t.Fatal("expected pollOnce to clear readOnly=false after acquiring freed claim")
	}

	// 3. While sup1 is live and starting=false, sup2 adopts read-only and pollOnce does NOT steal while sup1 is live.
	sup1.persistInstance()
	lid2, _ := lock.GenerateLaunchID()
	sup2, err := NewSupervisor(root, "", lid2, 18094)
	if err != nil {
		t.Fatal(err)
	}
	defer sup2.Shutdown()

	adopted, err := sup2.Adopt()
	if err != nil || !adopted || !sup2.View().ReadOnly {
		t.Fatalf("expected sup2 to adopt read-only while sup1 is live: adopted=%v view=%+v err=%v", adopted, sup2.View(), err)
	}
	sup2.pollOnce()
	if !sup2.View().ReadOnly {
		t.Fatal("sup2 must not steal ownership while sup1 is live")
	}

	// 4. Once sup1 shuts down (releasing claim + leaving liveSupervisors), sup2 upgrades to readOnly=false,
	// unless sup2.starting is true.
	sup1.Shutdown()
	sup2.mu.Lock()
	sup2.starting = true
	sup2.mu.Unlock()
	sup2.pollOnce()
	if !sup2.View().ReadOnly {
		t.Fatal("sup2 must not acquire claim while s.starting=true")
	}
	sup2.mu.Lock()
	sup2.starting = false
	sup2.mu.Unlock()
	sup2.pollOnce()
	if sup2.View().ReadOnly {
		t.Fatal("expected sup2 to upgrade from readOnly=true to readOnly=false after sup1 exited")
	}
}

func TestStatusChangedDetectsInPlaceUpdatesSameTS(t *testing.T) {
	age1, age2 := 4.0, 8.0
	base := func() *Status {
		cnt := "1"
		return &Status{
			TS: 1760000000.1, State: "searching", Phrases: "100", Power: 65, Hits: 0, Rate: 1000,
			CheckpointAgeS: &age1,
			Devices:        []StatusDevice{{Index: 0, Power: 65, Rate: 1000, Phrases: "100", State: "searching"}},
			Targets:        []StatusTarget{{ID: "T1", Hits: 0, Done: false, Count: &cnt}},
			RecentHits:     []StatusHit{{Index: "1", UQ: "UQ1", Verified: true, Saved: true}},
		}
	}
	if statusChanged(base(), base()) {
		t.Fatal("identical status should not be reported as changed")
	}
	modPower := base()
	modPower.Power = 80
	if !statusChanged(base(), modPower) {
		t.Fatal("Power change with same TS not detected")
	}
	modAge := base()
	modAge.CheckpointAgeS = &age2
	if !statusChanged(base(), modAge) {
		t.Fatal("CheckpointAgeS change with same TS not detected")
	}
	modDev := base()
	modDev.Devices[0].Power = 75
	if !statusChanged(base(), modDev) {
		t.Fatal("Devices[0].Power change with same TS not detected")
	}
	modTgt := base()
	modTgt.Targets[0].Done = true
	if !statusChanged(base(), modTgt) {
		t.Fatal("Targets[0].Done change with same TS not detected")
	}
	modHit := base()
	modHit.RecentHits[0].Saved = false
	if !statusChanged(base(), modHit) {
		t.Fatal("RecentHits[0].Saved change with same TS not detected")
	}
}

func TestEscalateStopSkipsControlWaitWhenNoControlFile(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, "", lid, 18095)
	if err != nil {
		t.Fatal(err)
	}
	// Very long stopWait (20s): without controlPath, escalateStop must finish almost immediately.
	sup.SetTimeouts(20*time.Second, 2*time.Second)
	defer sup.Shutdown()

	sup.mu.Lock()
	sup.active = &managedJob{
		jobID:           "job-no-ctrl",
		jobDir:          filepath.Join(root, "results", "job-no-ctrl"),
		controlPath:     "",
		pid:             99999998,
		procStart:       "dead-token",
		adopted:         true,
		confirmedOwnDir: true,
		phase:           "running",
	}
	sup.mu.Unlock()

	t0 := time.Now()
	if _, err := sup.Stop(); err != nil {
		t.Fatalf("Stop: %v", err)
	}
	dl := time.Now().Add(3 * time.Second)
	for time.Now().Before(dl) && sup.View().Active {
		time.Sleep(20 * time.Millisecond)
	}
	elapsed := time.Since(t0)
	if sup.View().Active {
		t.Fatalf("expected Stop without controlPath on dead PID to finalize quickly, still active after %v", elapsed)
	}
	if elapsed > 2*time.Second {
		t.Fatalf("escalateStop waited %v instead of skipping 20s control wait", elapsed)
	}
	if sup.View().OverlayReason == "hard_kill" {
		t.Fatalf("already-dead PID must not be marked hard_kill: %+v", sup.View())
	}
}

func TestSupervisorSetPower(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, fakeBin, lid, 18089)
	if err != nil {
		t.Fatal(err)
	}
	sup.SetTimeouts(5*time.Second, 2*time.Second)
	sup.StartBackground()
	defer sup.Shutdown()

	if _, err := sup.SetPower(0); err == nil {
		t.Fatal("expected SetPower(0) error")
	}
	if _, err := sup.SetPower(101); err == nil {
		t.Fatal("expected SetPower(101) error")
	}
	if _, err := sup.SetPower(50); err == nil {
		t.Fatal("expected SetPower while idle to fail")
	}

	v, err := sup.Start(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Verify: true,
		Targets: []TargetSpec{{Label: "T", Suffixes: []string{"TON"}, Count: 1}},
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
		t.Fatalf("did not reach searching: %+v", v)
	}

	pv, err := sup.SetPower(42)
	if err != nil {
		t.Fatalf("SetPower(42): %v", err)
	}
	if pv.Spec == nil || pv.Spec.Power != 42 {
		t.Fatalf("expected updated spec.power=42, got %+v", pv.Spec)
	}
	raw, err := os.ReadFile(v.ControlPath)
	if err != nil || string(raw) != "power 42\n" {
		t.Fatalf("control file = %q (err=%v), want %q", string(raw), err, "power 42\n")
	}

	if _, err := sup.Stop(); err != nil {
		t.Fatalf("Stop: %v", err)
	}
	if _, err := sup.SetPower(80); err == nil {
		t.Fatal("SetPower after Stop must be rejected so stop token is never overwritten")
	}
	rawAfter, err := os.ReadFile(v.ControlPath)
	if err != nil || string(rawAfter) != "stop\n" {
		t.Fatalf("control file after stop = %q (err=%v), want stop\\n", string(rawAfter), err)
	}
	stopDeadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(stopDeadline) {
		if !sup.View().Active {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if sup.View().Active {
		t.Fatal("fakesearch did not exit after Stop")
	}
}

func TestSupervisorControlQueueCoalescesPowerPriorityAndResyncs(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer sup.Shutdown()

	jdir := filepath.Join(root, "data", "jobs", "job-ctrlq")
	if err := os.MkdirAll(jdir, 0o700); err != nil {
		t.Fatal(err)
	}
	ctrlPath := filepath.Join(jdir, "control")
	statusPath := filepath.Join(jdir, "status.json")
	tok, err := lock.CurrentProcStart()
	if err != nil {
		t.Fatal(err)
	}
	sup.mu.Lock()
	sup.active = &managedJob{
		jobID:           "job-ctrlq",
		jobDir:          jdir,
		launchID:        lid,
		controlPath:     ctrlPath,
		statusPath:      statusPath,
		pid:             os.Getpid(),
		procStart:       tok,
		run:             "run-q",
		phase:           "running",
		confirmedOwnDir: true,
		uiJobWritten:    true,
		spec:            SearchSpec{Mode: "tg-wallet", Power: 65, Priority: "below"},
	}
	sup.mu.Unlock()

	// 1. Rapid SetPower(80) followed by SetPriority("above") must NOT overwrite "power 80\n".
	if _, err := sup.SetPower(80); err != nil {
		t.Fatalf("SetPower(80): %v", err)
	}
	if _, err := sup.SetPriority("above"); err != nil {
		t.Fatalf("SetPriority(above): %v", err)
	}
	raw, err := os.ReadFile(ctrlPath)
	if err != nil || string(raw) != "power 80\n" {
		t.Fatalf("control after rapid SetPower+SetPriority = %q (err=%v), want %q", string(raw), err, "power 80\n")
	}

	// 2. Once status.json confirms power=80, pollOnce must automatically flush "priority above\n".
	st1 := fmt.Sprintf(`{"v":1,"ts":1,"run":"run-q","pid":%d,"state":"searching","mode":"tg-wallet","power":80,"priority":"below","phrases":"10"}`, os.Getpid())
	if err := os.WriteFile(statusPath, []byte(st1), 0o600); err != nil {
		t.Fatal(err)
	}
	sup.pollOnce()
	raw, err = os.ReadFile(ctrlPath)
	if err != nil || string(raw) != "priority above\n" {
		t.Fatalf("control after power confirmed = %q (err=%v), want %q", string(raw), err, "priority above\n")
	}

	// 3. During state="starting", pendingPriority must NOT prematurely time out or revert!
	stStart := fmt.Sprintf(`{"v":1,"ts":2,"run":"run-q","pid":%d,"state":"starting","mode":"tg-wallet","power":80,"priority":"below","phrases":"10"}`, os.Getpid())
	if err := os.WriteFile(statusPath, []byte(stStart), 0o600); err != nil {
		t.Fatal(err)
	}
	for i := 0; i < 8; i++ {
		sup.pollOnce()
	}
	if v := sup.View(); v.Spec == nil || v.Spec.Priority != "above" {
		t.Fatalf("expected priority 'above' to remain pending during state=starting, got %+v", v.Spec)
	}

	// 4. Simulate Linux EPERM while state="searching" where status.json stays priority="below":
	// after 6 polls spec.Priority resyncs to "below".
	if err := os.WriteFile(statusPath, []byte(st1), 0o600); err != nil {
		t.Fatal(err)
	}
	for i := 0; i < 6; i++ {
		sup.pollOnce()
	}
	v := sup.View()
	if v.Spec == nil || v.Spec.Priority != "below" {
		t.Fatalf("expected spec.Priority to resync to 'below' after unapplied priority timeout, got %+v", v.Spec)
	}

	// 5. ReloadTargets + queued SetPower: Reload writes reload 1, SetPower queues without overwriting reload 1,
	// and once status.json confirms targets_gen=1, pollOnce flushes power 55.
	sup.mu.Lock()
	sup.active.targetsFilePath = filepath.Join(jdir, "targets.txt")
	sup.mu.Unlock()
	if _, seq, err := sup.ReloadTargets([]TargetSpec{{Label: "T", Suffixes: []string{"gram"}, Count: 1}}, nil); err != nil || seq != 1 {
		t.Fatalf("ReloadTargets: seq=%d err=%v", seq, err)
	}
	if _, err := sup.SetPower(55); err != nil {
		t.Fatalf("SetPower(55) while reload pending: %v", err)
	}
	raw, err = os.ReadFile(ctrlPath)
	if err != nil || string(raw) != "reload 1\n" {
		t.Fatalf("control while reload pending = %q (err=%v), want reload 1\\n", string(raw), err)
	}
	stRel := fmt.Sprintf(`{"v":1,"ts":3,"run":"run-q","pid":%d,"state":"searching","mode":"tg-wallet","power":80,"priority":"below","targets_gen":1,"reload_seq":1,"phrases":"20"}`, os.Getpid())
	if err := os.WriteFile(statusPath, []byte(stRel), 0o600); err != nil {
		t.Fatal(err)
	}
	sup.pollOnce()
	raw, err = os.ReadFile(ctrlPath)
	if err != nil || string(raw) != "power 55\n" {
		t.Fatalf("control after reload confirmed = %q (err=%v), want power 55\\n", string(raw), err)
	}
}

func TestSupervisorAdoptTargetsFileChecksLaunchID(t *testing.T) {
	root := t.TempDir()
	if realRoot, err := filepath.EvalSymlinks(root); err == nil {
		root = realRoot
	}
	jdir := filepath.Join(root, "data", "jobs", "job-adopt-tf")
	if err := os.MkdirAll(jdir, 0o700); err != nil {
		t.Fatal(err)
	}
	oldTF := filepath.Join(jdir, "old-targets.txt")
	newTF := filepath.Join(jdir, "new-targets.txt")
	staleMeta := fmt.Sprintf(`{"v":1,"job_id":"job-adopt-tf","launch_id":"old-launch","spec":{"mode":"tg-wallet","targets_file_path":%q}}`, oldTF)
	if err := os.WriteFile(filepath.Join(jdir, "ui-job.json"), []byte(staleMeta), 0o600); err != nil {
		t.Fatal(err)
	}
	tok, err := lock.CurrentProcStart()
	if err != nil {
		t.Fatal(err)
	}
	lidA, _ := lock.GenerateLaunchID()
	supA, err := NewSupervisor(root, "", lidA, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer supA.Shutdown()
	ok := supA.tryAdoptCandidate(adoptCandidate{
		jobID:       "job-adopt-tf",
		jobDir:      jdir,
		launchID:    "new-launch",
		controlPath: filepath.Join(jdir, "control"),
		pid:         os.Getpid(),
		procStart:   tok,
	}, false)
	if !ok {
		t.Fatal("expected tryAdoptCandidate Case A to succeed")
	}
	supA.mu.Lock()
	gotA := supA.active.targetsFilePath
	supA.mu.Unlock()
	if gotA != "" {
		t.Fatalf("expected empty targetsFilePath when ui-job.json launchID mismatches, got %q", gotA)
	}
	supA.Shutdown()

	lidB, _ := lock.GenerateLaunchID()
	supB, err := NewSupervisor(root, "", lidB, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer supB.Shutdown()
	ok = supB.tryAdoptCandidate(adoptCandidate{
		jobID:           "job-adopt-tf",
		jobDir:          jdir,
		launchID:        "new-launch",
		controlPath:     filepath.Join(jdir, "control"),
		targetsFilePath: newTF,
		pid:             os.Getpid(),
		procStart:       tok,
	}, false)
	if !ok {
		t.Fatal("expected tryAdoptCandidate Case B to succeed")
	}
	supB.mu.Lock()
	gotB := supB.active.targetsFilePath
	supB.mu.Unlock()
	if filepath.Clean(gotB) != filepath.Clean(newTF) {
		t.Fatalf("expected targetsFilePath=%q from OwnedJobRecord, got %q", newTF, gotB)
	}
}

func TestSupervisorConcurrentPollOnceNeverSelfDemotes(t *testing.T) {
	fakeBin := buildFakeSearch(t)
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := NewSupervisor(root, fakeBin, lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	sup.StartBackground()
	sup.StartBackground() // idempotency check
	defer sup.Shutdown()

	if _, err := sup.Start(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Verify: true,
		Targets: []TargetSpec{{Label: "CLAIM", Suffixes: []string{"TON"}, Count: 1}},
	}); err != nil {
		t.Fatalf("Start: %v", err)
	}
	dl := time.Now().Add(5 * time.Second)
	for time.Now().Before(dl) {
		v := sup.View()
		if v.Status != nil && v.Status.State == "searching" {
			break
		}
		time.Sleep(25 * time.Millisecond)
	}

	// Hammer pollOnce concurrently from 6 goroutines; claim acquisition must stay serialized
	// and never transiently demote our own owned job to readOnly.
	var wg sync.WaitGroup
	for g := 0; g < 6; g++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for i := 0; i < 15; i++ {
				sup.pollOnce()
				if sup.View().ReadOnly {
					t.Errorf("owned job transiently self-demoted to readOnly during concurrent pollOnce")
				}
			}
		}()
	}
	wg.Wait()

	if _, err := sup.Stop(); err != nil {
		t.Fatalf("Stop after concurrent pollOnce: %v", err)
	}
	stopDL := time.Now().Add(5 * time.Second)
	for time.Now().Before(stopDL) && sup.View().Active {
		time.Sleep(25 * time.Millisecond)
	}
	if sup.View().Active {
		t.Fatal("fakesearch did not exit after Stop")
	}
}
