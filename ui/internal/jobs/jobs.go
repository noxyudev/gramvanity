// Package jobs scans UI-created jobs (data/jobs/) and legacy CLI jobs (results/),
// enforces strict path containment inside the installation root, and manages safe deletion.
package jobs

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"sort"
	"strings"

	"gramvanity/ui/internal/lock"
	"gramvanity/ui/internal/search"
)

// Summary describes one discovered job folder (UI or CLI).
type Summary struct {
	ID             string                `json:"id"`
	Dir            string                `json:"dir"`
	Source         string                `json:"source"` // "ui" | "cli"
	HasUIJob       bool                  `json:"has_ui_job"`
	HasCheckpoint  bool                  `json:"has_checkpoint"`
	CheckpointPath string                `json:"checkpoint_path,omitempty"`
	HasStatus      bool                  `json:"has_status"`
	HasRunLock     bool                  `json:"has_run_lock"`
	Live           bool                  `json:"live"`
	PID            int                   `json:"pid,omitempty"`
	HitFiles       []string              `json:"hit_files"`
	DiskHits       []search.StatusHit    `json:"disk_hits,omitempty"`
	Mode           string                `json:"mode,omitempty"`
	State          string                `json:"state,omitempty"`
	Reason         *string               `json:"reason,omitempty"`
	Phrases        string                `json:"phrases,omitempty"`
	Hits           int                   `json:"hits"`
	ModTime        int64                 `json:"mod_time"`
	Status         *search.Status        `json:"status,omitempty"`
	RunLock        *search.RunLock       `json:"run_lock,omitempty"`
	UIJob          *search.UIJobMetadata `json:"ui_job,omitempty"`
}

// ValidateManagedPath verifies targetPath is strictly inside <appRoot>/data/jobs or <appRoot>/results.
// Prevents path traversal (..) and symlink escapes outside the allowed roots.
func ValidateManagedPath(appRoot, targetPath string) (string, error) {
	return lock.ValidateManagedPath(appRoot, targetPath, false)
}

// Scan discovers job folders under <appRoot>/data/jobs and <appRoot>/results, newest first.
func Scan(appRoot string) ([]Summary, error) {
	var out []Summary
	roots := []struct {
		dir    string
		source string
	}{
		{filepath.Join(appRoot, "data", "jobs"), "ui"},
		{filepath.Join(appRoot, "results"), "cli"},
	}
	for _, r := range roots {
		entries, err := os.ReadDir(r.dir)
		if err != nil {
			if os.IsNotExist(err) {
				continue
			}
			return nil, err
		}
		for _, e := range entries {
			if !e.IsDir() {
				continue
			}
			jdir := filepath.Join(r.dir, e.Name())
			sum := inspectJobDir(e.Name(), jdir, r.source)
			out = append(out, sum)
		}
	}
	sort.Slice(out, func(i, j int) bool {
		if out[i].Live != out[j].Live {
			return out[i].Live
		}
		if out[i].ModTime != out[j].ModTime {
			return out[i].ModTime > out[j].ModTime
		}
		return out[i].ID > out[j].ID
	})
	return out, nil
}

func inspectJobDir(id, jdir, source string) Summary {
	s := Summary{
		ID:       id,
		Dir:      jdir,
		Source:   source,
		HitFiles: []string{},
	}
	if fi, err := os.Stat(jdir); err == nil {
		s.ModTime = fi.ModTime().Unix()
	}
	if raw, err := lock.ReadFileShared(filepath.Join(jdir, "ui-job.json")); err == nil {
		var meta search.UIJobMetadata
		if json.Unmarshal(raw, &meta) == nil {
			s.HasUIJob = true
			s.UIJob = &meta
			s.Source = "ui"
			if meta.Spec.Mode != "" {
				s.Mode = meta.Spec.Mode
			}
		}
	}
	ckpt := filepath.Join(jdir, "job.checkpoint")
	if fi, err := os.Stat(ckpt); err == nil && !fi.IsDir() {
		s.HasCheckpoint = true
		s.CheckpointPath = ckpt
		if fi.ModTime().Unix() > s.ModTime {
			s.ModTime = fi.ModTime().Unix()
		}
	}
	if rl, err := search.ReadRunLock(filepath.Join(jdir, "run.lock")); err == nil {
		s.HasRunLock = true
		s.RunLock = rl
		if rl.Mode != "" {
			s.Mode = rl.Mode
		}
		if rl.PID > 0 && rl.ProcStart != "" {
			if alive, verified, verr := lock.VerifyProcess(rl.PID, rl.ProcStart); verr == nil && alive && verified {
				s.Live = true
				s.PID = rl.PID
			}
		}
	}
	if st, err := search.ReadStatusFile(filepath.Join(jdir, "status.json")); err == nil {
		st.RecentHits = search.MergeDiskHits(jdir, st.RecentHits)
		s.HasStatus = true
		s.Status = st
		s.Mode = st.Mode
		s.State = st.State
		s.Reason = st.Reason
		s.Phrases = st.Phrases
		s.Hits = st.Hits
		if !s.Live && !st.IsTerminal() {
			reason := "process_gone"
			s.State = "failed"
			s.Reason = &reason
		}
	} else {
		if !s.Live {
			isMerged := (s.UIJob != nil && s.UIJob.Merged) || strings.HasPrefix(id, "job-merged-")
			if isMerged {
				s.State = "merged"
			} else if s.HasCheckpoint {
				s.State = "stopped"
			}
			if s.UIJob != nil {
				if s.Phrases == "" && s.UIJob.MergedDone != "" {
					s.Phrases = s.UIJob.MergedDone
				}
				if s.Hits == 0 && s.UIJob.MergedHits > 0 {
					s.Hits = s.UIJob.MergedHits
				}
			}
		}
		if diskHits := search.ReadDiskHits(jdir); len(diskHits) > 0 {
			s.DiskHits = diskHits
			if s.Hits == 0 {
				s.Hits = len(diskHits)
			}
		}
	}
	if entries, err := os.ReadDir(jdir); err == nil {
		for _, e := range entries {
			if !e.IsDir() && strings.HasPrefix(e.Name(), "hit-") && strings.HasSuffix(e.Name(), ".txt") {
				s.HitFiles = append(s.HitFiles, e.Name())
			}
		}
		sort.Strings(s.HitFiles)
		if s.Hits == 0 && len(s.HitFiles) > 0 {
			s.Hits = len(s.HitFiles)
		}
	}
	return s
}

func samePath(a, b string) bool {
	ca := filepath.Clean(a)
	cb := filepath.Clean(b)
	if runtime.GOOS == "windows" {
		return strings.EqualFold(ca, cb)
	}
	return ca == cb
}

// DeleteJob removes a non-running job folder strictly inside <appRoot>/data/jobs or <appRoot>/results.
func DeleteJob(appRoot, jobDir string) error {
	clean, err := ValidateManagedPath(appRoot, jobDir)
	if err != nil {
		return err
	}
	// Verify parent is strictly <absRoot>/data/jobs or <absRoot>/results.
	absRoot, err := filepath.Abs(appRoot)
	if err != nil {
		return err
	}
	if evalRoot, err := filepath.EvalSymlinks(absRoot); err == nil {
		absRoot = evalRoot
	}
	parent := filepath.Dir(clean)
	jobsParent := filepath.Join(absRoot, "data", "jobs")
	resultsParent := filepath.Join(absRoot, "results")
	if !samePath(parent, jobsParent) && !samePath(parent, resultsParent) {
		return fmt.Errorf("refusing to delete non-job directory: %s", clean)
	}
	// Fail-closed on run.lock: an existing unreadable/corrupt, symlinked, or incomplete run.lock must never be skipped.
	rlPath := filepath.Join(clean, "run.lock")
	if lfi, statErr := os.Lstat(rlPath); statErr == nil {
		if lfi.Mode()&os.ModeSymlink != 0 {
			return errors.New("run.lock is a symlink; refusing to delete job")
		}
		rl, rerr := search.ReadRunLock(rlPath)
		if rerr != nil {
			return fmt.Errorf("cannot verify run.lock state; refusing to delete job: %w", rerr)
		}
		if rl.PID > 0 {
			if rl.ProcStart == "" {
				return errors.New("run.lock has PID without proc_start; refusing to delete job")
			}
			alive, verified, verr := lock.VerifyProcess(rl.PID, rl.ProcStart)
			if verr != nil {
				return fmt.Errorf("cannot verify whether job process %d is running: %w", rl.PID, verr)
			}
			if alive && verified {
				return errors.New("cannot delete a running job; stop it first")
			}
		}
	} else if !os.IsNotExist(statErr) {
		return fmt.Errorf("cannot inspect run.lock: %w", statErr)
	}
	// Also refuse deletion if any live UI sidecar currently owns this job directory (including preparing/spawned).
	liveInsts, lerr := lock.ListLiveInstances(absRoot)
	if lerr != nil {
		return fmt.Errorf("cannot verify live UI instances: %w", lerr)
	}
	for _, inst := range liveInsts {
		for _, jr := range inst.Jobs {
			if jr.State == "exited" || jr.JobDir == "" {
				continue
			}
			jrClean := filepath.Clean(jr.JobDir)
			if evalJR, eerr := filepath.EvalSymlinks(jrClean); eerr == nil {
				jrClean = evalJR
			}
			if samePath(jrClean, clean) {
				return errors.New("cannot delete job while it is active or starting in a live UI instance")
			}
		}
	}
	// Try to acquire and immediately release the claim to confirm no live sidecar controls this job.
	claimPath := filepath.Join(clean, "ui-job.lock")
	if _, err := os.Lstat(claimPath); err == nil {
		c, err := lock.AcquireJobClaim(clean)
		if err != nil {
			return fmt.Errorf("cannot delete job while controlled by another UI instance: %w", err)
		}
		_ = c.Release()
	} else if !os.IsNotExist(err) {
		return fmt.Errorf("cannot inspect ui-job.lock: %w", err)
	}
	return os.RemoveAll(clean)
}
