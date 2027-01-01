package search

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"time"

	"gramvanity/ui/internal/lock"
)

// UIJobMetadata is persisted to <job>/ui-job.json AFTER C creates (or takes ownership of) the job folder.
// Never contains secrets or phrases.
type UIJobMetadata struct {
	V          int        `json:"v"`
	JobID      string     `json:"job_id"`
	LaunchID   string     `json:"launch_id"`
	Created    float64    `json:"created"`
	Merged     bool       `json:"merged,omitempty"`
	MergedFrom []string   `json:"merged_from,omitempty"`
	MergedDone string     `json:"merged_done,omitempty"`
	MergedHits int        `json:"merged_hits,omitempty"`
	Spec       SearchSpec `json:"spec"`
	Argv       []string   `json:"argv"`
}

// ActiveView is the UI-facing snapshot of the currently managed (or adopted) search job.
type ActiveView struct {
	Active         bool    `json:"active"`
	ReadOnly       bool    `json:"read_only"`
	Adopted        bool    `json:"adopted"`
	JobID          string  `json:"job_id,omitempty"`
	JobDir         string  `json:"job_dir,omitempty"`
	LaunchID       string  `json:"launch_id,omitempty"`
	Run            string  `json:"run,omitempty"`
	PID            int     `json:"pid,omitempty"`
	ProcStart      string  `json:"proc_start,omitempty"`
	ControlPath    string  `json:"control_path,omitempty"`
	StatusPath     string  `json:"status_path,omitempty"`
	LogPath        string  `json:"log_path,omitempty"`
	Phase          string  `json:"phase"` // idle | preparing | spawned | running | stopping | exited | unknown
	OverlayState   string  `json:"overlay_state,omitempty"`
	OverlayReason  string  `json:"overlay_reason,omitempty"`
	OverlayMessage string  `json:"overlay_message,omitempty"`
	StatusMissing  bool    `json:"status_missing,omitempty"`
	ExitCode       *int        `json:"exit_code,omitempty"`
	Status         *Status     `json:"status,omitempty"`
	Spec           *SearchSpec `json:"spec,omitempty"`
}

// Supervisor manages at most one active owned search process per sidecar instance.
// C is spawned detached with stdout/stderr redirected to a log file (no pipe),
// so closing or crashing the UI never kills the search.
type Supervisor struct {
	appRoot  string
	binPath  string
	launchID string
	uiPort   int
	uiStart  string
	stopWait time.Duration
	termWait time.Duration

	mu        sync.Mutex
	pollMu    sync.Mutex // serializes pollOnce calls (lock order: pollMu -> {persistMu, ctrlMu} -> uiJobMu -> mu; mu is always leaf)
	persistMu sync.Mutex // serializes InstanceRecord disk writes (lock order: persistMu -> mu; mu is always leaf)
	ctrlMu    sync.Mutex // serializes control-file disk writes (lock order: ctrlMu -> uiJobMu -> mu; mu is always leaf)
	uiJobMu   sync.Mutex // serializes ui-job.json disk writes (lock order: uiJobMu -> mu; mu is always leaf)
	started   bool
	closed    bool
	starting  bool
	active    *managedJob
	lastView  ActiveView
	listeners map[chan ActiveView]struct{}
	stopCh    chan struct{}
	wg        sync.WaitGroup
}

type managedJob struct {
	jobID               string
	jobDir              string
	launchID            string
	controlPath         string
	targetsFilePath     string
	reloadSeq           uint64
	pendingReloadSeq    uint64
	pendingTargets      []TargetSpec
	pendingUITargets    []TargetSpec
	pendingPower        int
	pendingPowerSent    int
	pendingPriority     string
	pendingPrioritySent int
	lastCtrlKind        string // "" | "power" | "priority" | "reload"
	lastCtrlSentAt      time.Time
	statusPath          string
	logPath         string
	pid             int
	procStart       string
	run             string
	phase           string
	spec            SearchSpec
	argv            []string
	created         float64
	merged          bool
	mergedFrom      []string
	mergedDone      string
	mergedHits      int
	cmd             *exec.Cmd
	exited          bool
	exitCode        *int
	adopted         bool
	readOnly        bool
	preExistingDir  bool
	confirmedOwnDir bool
	claim           *lock.JobClaim
	uiJobWritten    bool
	earlyStop       bool
	stopSent        bool
	hardKilled      bool
	overlayState    string
	overlayReason   string
	overlayMessage  string
	lastStatus      *Status
}

// liveSupervisors tracks active (not-yet-shutdown) Supervisor instances in the current process
// so same-PID unit tests distinguish a shut-down sidecar from a live one without bypassing ownerLive.
var (
	liveSupMu       sync.Mutex
	liveSupervisors = make(map[string]bool)
)

func cloneTargets(src []TargetSpec) []TargetSpec {
	if len(src) == 0 {
		return nil
	}
	out := make([]TargetSpec, len(src))
	for i, t := range src {
		out[i] = t
		if len(t.Prefixes) > 0 {
			out[i].Prefixes = append([]string(nil), t.Prefixes...)
		}
		if len(t.Suffixes) > 0 {
			out[i].Suffixes = append([]string(nil), t.Suffixes...)
		}
		if len(t.Excludes) > 0 {
			out[i].Excludes = append([]string(nil), t.Excludes...)
		}
		if t.Group != nil {
			g := *t.Group
			out[i].Group = &g
		}
	}
	return out
}

func cloneSearchSpec(spec SearchSpec) SearchSpec {
	cp := spec
	if len(spec.Devices) > 0 {
		cp.Devices = append([]int(nil), spec.Devices...)
	}
	cp.Targets = cloneTargets(spec.Targets)
	cp.UITargets = cloneTargets(spec.UITargets)
	return cp
}

func statusChanged(prev, next *Status) bool {
	if prev == nil || next == nil {
		return prev != next
	}
	if prev.TS != next.TS || prev.State != next.State || prev.Phrases != next.Phrases ||
		prev.Power != next.Power || prev.Priority != next.Priority ||
		prev.TargetsGen != next.TargetsGen || prev.ReloadSeq != next.ReloadSeq || prev.ReloadError != next.ReloadError ||
		prev.Hits != next.Hits || prev.Verified != next.Verified ||
		prev.Skipped != next.Skipped || prev.Rate != next.Rate || prev.Message != next.Message ||
		len(prev.RecentHits) != len(next.RecentHits) || len(prev.Targets) != len(next.Targets) ||
		len(prev.Devices) != len(next.Devices) {
		return true
	}
	if (prev.Reason == nil) != (next.Reason == nil) || (prev.Reason != nil && *prev.Reason != *next.Reason) {
		return true
	}
	if (prev.CheckpointAgeS == nil) != (next.CheckpointAgeS == nil) || (prev.CheckpointAgeS != nil && *prev.CheckpointAgeS != *next.CheckpointAgeS) {
		return true
	}
	for i := range prev.Devices {
		a, b := prev.Devices[i], next.Devices[i]
		if a.Index != b.Index || a.Power != b.Power || a.Rate != b.Rate || a.Phrases != b.Phrases || a.State != b.State {
			return true
		}
	}
	for i := range prev.Targets {
		a, b := prev.Targets[i], next.Targets[i]
		if a.ID != b.ID || a.Hits != b.Hits || a.Done != b.Done {
			return true
		}
		if (a.Count == nil) != (b.Count == nil) || (a.Count != nil && *a.Count != *b.Count) {
			return true
		}
	}
	for i := range prev.RecentHits {
		a, b := prev.RecentHits[i], next.RecentHits[i]
		if a.Index != b.Index || a.UQ != b.UQ || a.EQ != b.EQ || a.Verified != b.Verified || a.Saved != b.Saved {
			return true
		}
		if (a.File == nil) != (b.File == nil) || (a.File != nil && *a.File != *b.File) {
			return true
		}
	}
	return false
}

// NewSupervisor creates a search supervisor rooted at appRoot.
func NewSupervisor(appRoot, binPath, launchID string, uiPort int) (*Supervisor, error) {
	absRoot, err := filepath.Abs(appRoot)
	if err != nil {
		return nil, fmt.Errorf("abs root: %w", err)
	}
	tok, err := lock.CurrentProcStart()
	if err != nil {
		return nil, fmt.Errorf("proc_start: %w", err)
	}
	s := &Supervisor{
		appRoot:   absRoot,
		binPath:   binPath,
		launchID:  launchID,
		uiPort:    uiPort,
		uiStart:   tok,
		stopWait:  20 * time.Second,
		termWait:  5 * time.Second,
		lastView:  ActiveView{Phase: "idle"},
		listeners: make(map[chan ActiveView]struct{}),
		stopCh:    make(chan struct{}),
	}
	if launchID != "" {
		liveSupMu.Lock()
		liveSupervisors[launchID] = true
		liveSupMu.Unlock()
	}
	return s, nil
}

// SetUIPort sets the bound localhost HTTP port after listener creation.
func (s *Supervisor) SetUIPort(port int) {
	s.mu.Lock()
	s.uiPort = port
	s.mu.Unlock()
}

// SetTimeouts overrides stop escalation waits (primarily for deterministic unit tests).
func (s *Supervisor) SetTimeouts(stopWait, termWait time.Duration) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if stopWait > 0 {
		s.stopWait = stopWait
	}
	if termWait > 0 {
		s.termWait = termWait
	}
}

// StartBackground starts the status polling goroutine (idempotent).
func (s *Supervisor) StartBackground() {
	s.mu.Lock()
	if s.closed || s.started {
		s.mu.Unlock()
		return
	}
	s.started = true
	s.wg.Add(1)
	s.mu.Unlock()
	go s.pollLoop()
}

// Shutdown stops the background poller and releases per-job claims WITHOUT killing C.
func (s *Supervisor) Shutdown() {
	s.mu.Lock()
	if !s.closed {
		s.closed = true
		close(s.stopCh)
	}
	s.mu.Unlock()

	s.wg.Wait()

	s.mu.Lock()
	if s.active != nil && s.active.claim != nil {
		_ = s.active.claim.Release()
		s.active.claim = nil
	}
	s.mu.Unlock()
	if s.launchID != "" {
		liveSupMu.Lock()
		delete(liveSupervisors, s.launchID)
		liveSupMu.Unlock()
	}
}

// HasLiveOwnedJob reports whether this sidecar currently owns a live verified search process.
func (s *Supervisor) HasLiveOwnedJob() bool {
	s.mu.Lock()
	j := s.active
	if j == nil || j.exited || j.readOnly || j.pid <= 0 || j.procStart == "" {
		s.mu.Unlock()
		return false
	}
	pid := j.pid
	tok := j.procStart
	s.mu.Unlock()
	alive, verified, err := lock.VerifyProcess(pid, tok)
	return err == nil && alive && verified
}

// Subscribe returns a channel receiving ActiveView updates and an unsubscribe func.
func (s *Supervisor) Subscribe() (<-chan ActiveView, func()) {
	ch := make(chan ActiveView, 8)
	s.mu.Lock()
	s.listeners[ch] = struct{}{}
	v := s.snapshotLocked()
	s.mu.Unlock()
	select {
	case ch <- v:
	default:
	}
	return ch, func() {
		s.mu.Lock()
		delete(s.listeners, ch)
		s.mu.Unlock()
	}
}

func (s *Supervisor) broadcast(v ActiveView) {
	s.mu.Lock()
	defer s.mu.Unlock()
	for ch := range s.listeners {
		select {
		case ch <- v:
		default:
			select {
			case <-ch:
			default:
			}
			select {
			case ch <- v:
			default:
			}
		}
	}
}

// View returns the current ActiveView.
func (s *Supervisor) View() ActiveView {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.snapshotLocked()
}

func (s *Supervisor) snapshotLocked() ActiveView {
	if s.active == nil {
		return s.lastView
	}
	j := s.active
	var specCopy *SearchSpec
	if j.spec.Mode != "" || len(j.spec.Targets) > 0 || j.spec.ResumeFile != "" {
		sc := cloneSearchSpec(j.spec)
		specCopy = &sc
	}
	return ActiveView{
		Active:         !j.exited,
		ReadOnly:       j.readOnly,
		Adopted:        j.adopted,
		JobID:          j.jobID,
		JobDir:         j.jobDir,
		LaunchID:       j.launchID,
		Run:            j.run,
		PID:            j.pid,
		ProcStart:      j.procStart,
		ControlPath:    j.controlPath,
		StatusPath:     j.statusPath,
		LogPath:        j.logPath,
		Phase:          j.phase,
		OverlayState:   j.overlayState,
		OverlayReason:  j.overlayReason,
		OverlayMessage: j.overlayMessage,
		StatusMissing:  !j.exited && j.lastStatus == nil && j.phase == "running",
		ExitCode:       j.exitCode,
		Status:         j.lastStatus,
		Spec:           specCopy,
	}
}

func (s *Supervisor) buildInstanceRecordLocked() *lock.InstanceRecord {
	rec := &lock.InstanceRecord{
		V:           1,
		LaunchID:    s.launchID,
		UIPID:       os.Getpid(),
		UIProcStart: s.uiStart,
		Port:        s.uiPort,
		Started:     float64(time.Now().UnixMilli()) / 1000.0,
	}
	if s.active != nil && !s.active.readOnly {
		j := s.active
		var exitCopy *int
		if j.exitCode != nil {
			ec := *j.exitCode
			exitCopy = &ec
		}
		rec.Jobs = []lock.OwnedJobRecord{{
			JobID:           j.jobID,
			JobDir:          j.jobDir,
			LaunchID:        j.launchID,
			ControlPath:     j.controlPath,
			TargetsFilePath: j.targetsFilePath,
			StatusPath:      j.statusPath,
			LogPath:         j.logPath,
			PID:         j.pid,
			ProcStart:   j.procStart,
			Run:         j.run,
			State:       j.phase,
			Overlay:     j.overlayReason,
			Argv:        append([]string(nil), j.argv...),
			Created:     j.created,
			ExitCode:    exitCopy,
		}}
	}
	return rec
}

// persistInstance snapshots the latest instance record under s.mu and writes it to disk
// under s.persistMu WITHOUT holding s.mu during disk I/O (never stalls View() or tray).
func (s *Supervisor) persistInstance() {
	s.persistMu.Lock()
	defer s.persistMu.Unlock()
	s.mu.Lock()
	rec := s.buildInstanceRecordLocked()
	s.mu.Unlock()
	_ = lock.SaveInstanceRecord(s.appRoot, rec)
}

// Start validates spec, prepares absolute paths without creating jobDir, spawns C detached
// with stdout/stderr to <app_root>/logs/ui-<UTC>-<4hex>.log, and records pid+proc_start.
func (s *Supervisor) Start(spec SearchSpec) (ActiveView, error) {
	if !lock.IsASCII(s.appRoot) {
		return ActiveView{}, fmt.Errorf("application root must be ASCII in v1: %s", s.appRoot)
	}

	s.mu.Lock()
	if s.closed {
		s.mu.Unlock()
		return ActiveView{}, errors.New("supervisor is shutting down")
	}
	if s.starting {
		s.mu.Unlock()
		return ActiveView{}, errors.New("a search start is already in progress")
	}
	if s.active != nil && !s.active.exited && !s.active.readOnly {
		s.mu.Unlock()
		return ActiveView{}, errors.New("a search is already running in this UI instance; stop it first")
	}
	s.starting = true
	s.mu.Unlock()

	clearStarting := true
	defer func() {
		if clearStarting {
			s.mu.Lock()
			s.starting = false
			s.mu.Unlock()
		}
	}()

	// Enforce strict managed-path & absolute-path policy on any client-supplied paths (docs/ui.md 1.1 & 6).
	if spec.ResumeFile != "" {
		clean, err := lock.ValidateManagedPath(s.appRoot, spec.ResumeFile, true)
		if err != nil {
			return ActiveView{}, fmt.Errorf("invalid resume_file: %w", err)
		}
		spec.ResumeFile = clean
	}
	if spec.OutDir != "" {
		clean, err := lock.ValidateManagedPath(s.appRoot, spec.OutDir, true)
		if err != nil {
			return ActiveView{}, fmt.Errorf("invalid out_dir: %w", err)
		}
		if spec.ResumeFile == "" {
			if _, lerr := os.Lstat(clean); lerr == nil {
				return ActiveView{}, fmt.Errorf("out_dir already exists; refusing to overwrite existing job directory: %s", clean)
			} else if !errors.Is(lerr, os.ErrNotExist) {
				return ActiveView{}, fmt.Errorf("cannot inspect out_dir %s: %w", clean, lerr)
			}
		}
		spec.OutDir = clean
	}
	if spec.CheckpointPath != "" {
		clean, err := lock.ValidateManagedPath(s.appRoot, spec.CheckpointPath, true)
		if err != nil {
			return ActiveView{}, fmt.Errorf("invalid checkpoint_path: %w", err)
		}
		if spec.ResumeFile == "" {
			if _, lerr := os.Lstat(clean); lerr == nil {
				return ActiveView{}, fmt.Errorf("checkpoint_path already exists; refusing to overwrite existing checkpoint: %s", clean)
			} else if !errors.Is(lerr, os.ErrNotExist) {
				return ActiveView{}, fmt.Errorf("cannot inspect checkpoint_path %s: %w", clean, lerr)
			}
		}
		spec.CheckpointPath = clean
	}
	for i := range spec.Targets {
		if spec.Targets[i].OutDir != "" {
			clean, err := lock.ValidateManagedPath(s.appRoot, spec.Targets[i].OutDir, true)
			if err != nil {
				return ActiveView{}, fmt.Errorf("target %d invalid out_dir: %w", i+1, err)
			}
			spec.Targets[i].OutDir = clean
		}
	}

	jobLaunchID, err := lock.GenerateLaunchID()
	if err != nil {
		return ActiveView{}, err
	}
	rnd2, err := lock.GenerateHexToken(2)
	if err != nil {
		return ActiveView{}, err
	}
	tsUTC := time.Now().UTC().Format("20060102-150405")

	var jobID, jobDir string
	if spec.ResumeFile != "" {
		if spec.OutDir != "" {
			// Preserve explicit --out override on resume (B3.3).
			jobDir = spec.OutDir
		} else {
			parentDir, err := lock.ValidateManagedPath(s.appRoot, filepath.Dir(spec.ResumeFile), true)
			if err != nil {
				return ActiveView{}, fmt.Errorf("invalid resume job directory: %w", err)
			}
			jobDir = parentDir
			// Always pass --out explicitly so moved installations/folders rebase C's job_dir cleanly.
			spec.OutDir = jobDir
		}
		jobID = filepath.Base(jobDir)
	} else if spec.OutDir != "" {
		jobDir = spec.OutDir
		jobID = filepath.Base(jobDir)
	} else {
		jobID = "job-" + tsUTC + "-" + rnd2
		jobDir = filepath.Join(s.appRoot, "data", "jobs", jobID)
		spec.OutDir = jobDir
	}
	if !lock.IsASCII(jobDir) {
		return ActiveView{}, fmt.Errorf("job directory must be ASCII in v1: %s", jobDir)
	}

	preExistingDir := dirExists(jobDir)
	statusPath := filepath.Join(jobDir, "status.json")
	controlPath := filepath.Join(jobDir, "control-"+jobLaunchID+".txt")
	targetsFilePath := filepath.Join(jobDir, "live-targets-"+jobLaunchID+".txt")
	spec.StatusPath = statusPath
	if spec.StatusInterval == 0 {
		spec.StatusInterval = 2000
	}
	spec.ControlPath = controlPath
	spec.TargetsFilePath = targetsFilePath

	argv, err := BuildSearchArgs(spec)
	if err != nil {
		return ActiveView{}, err
	}

	// On resume, preserve original Created, target, and merge metadata from ui-job.json
	// (falling back to --checkpoint-info when ui-job.json is missing or lacks targets)
	// so Monitor and History retain full pattern details without altering argv.
	var resumeMerged bool
	var resumeMergedFrom []string
	var resumeMergedDone string
	var resumeMergedHits int
	var resumeCreated float64
	if spec.ResumeFile != "" {
		if prevMeta, ok := readUIJobMeta(filepath.Dir(spec.ResumeFile)); ok {
			resumeMerged = prevMeta.Merged
			resumeMergedFrom = prevMeta.MergedFrom
			resumeMergedDone = prevMeta.MergedDone
			resumeMergedHits = prevMeta.MergedHits
			resumeCreated = prevMeta.Created
			if len(spec.Targets) == 0 {
				if spec.Mode == "" {
					spec.Mode = prevMeta.Spec.Mode
				}
				if spec.Form == "" {
					spec.Form = prevMeta.Spec.Form
				}
				if spec.Net == "" {
					spec.Net = prevMeta.Spec.Net
				}
				spec.Targets = cloneTargets(prevMeta.Spec.Targets)
				spec.UITargets = cloneTargets(prevMeta.Spec.UITargets)
			}
		}
		if len(spec.Targets) == 0 && s.binPath != "" {
			if info, cerr := (&Client{BinPath: s.binPath}).CheckpointInfo(context.Background(), spec.ResumeFile); cerr == nil && info != nil {
				inferred := SearchSpecFromCheckpointInfo(info)
				if spec.Mode == "" {
					spec.Mode = inferred.Mode
				}
				if spec.Form == "" {
					spec.Form = inferred.Form
				}
				if spec.Net == "" {
					spec.Net = inferred.Net
				}
				spec.Targets = inferred.Targets
			}
		}
		if spec.ResumeCount > 0 {
			for i := range spec.Targets {
				spec.Targets[i].Count = spec.ResumeCount
				spec.Targets[i].Unlimited = false
			}
			for i := range spec.UITargets {
				spec.UITargets[i].Count = spec.ResumeCount
				spec.UITargets[i].Unlimited = false
			}
		}
		if !resumeMerged && strings.HasPrefix(jobID, "job-merged-") {
			resumeMerged = true
		}
	}

	// For pre-existing job folders (resume), acquire the per-job UI claim BEFORE spawning C
	// so another sidecar cannot steal control during the startup window.
	var initialClaim *lock.JobClaim
	if preExistingDir {
		cl, cerr := lock.AcquireJobClaim(jobDir)
		if cerr != nil {
			if errors.Is(cerr, lock.ErrBusy) {
				return ActiveView{}, errors.New("job is currently controlled by another UI instance")
			}
			return ActiveView{}, fmt.Errorf("acquire job claim: %w", cerr)
		}
		initialClaim = cl
	}
	releaseInitialClaim := true
	defer func() {
		if releaseInitialClaim && initialClaim != nil {
			_ = initialClaim.Release()
		}
	}()

	// Open log file in <app_root>/logs/ui-<UTC>-<4hex>.log (owner-only, append, NO pipe).
	logsDir := filepath.Join(s.appRoot, "logs")
	if err := lock.EnsureDir(logsDir, true); err != nil {
		return ActiveView{}, fmt.Errorf("create logs dir: %w", err)
	}
	logPath := filepath.Join(logsDir, "ui-"+tsUTC+"-"+rnd2+".log")
	logPerm := os.FileMode(0o600)
	if runtime.GOOS == "windows" {
		logPerm = 0o644
	}
	logFile, err := os.OpenFile(logPath, os.O_WRONLY|os.O_CREATE|os.O_APPEND, logPerm)
	if err != nil {
		return ActiveView{}, fmt.Errorf("open log file: %w", err)
	}
	if err := lock.RestrictOwnerOnly(logPath, false); err != nil {
		fmt.Fprintf(os.Stderr, "warning: owner-only ACL/chmod on %s failed: %v\n", logPath, err)
	}

	createdTS := float64(time.Now().UnixMilli()) / 1000.0
	if resumeCreated > 0 {
		createdTS = resumeCreated
	}
	j := &managedJob{
		jobID:           jobID,
		jobDir:          jobDir,
		launchID:        jobLaunchID,
		controlPath:     controlPath,
		targetsFilePath: targetsFilePath,
		statusPath:      statusPath,
		logPath:        logPath,
		phase:          "preparing",
		spec:           cloneSearchSpec(spec),
		argv:           argv,
		created:        createdTS,
		merged:         resumeMerged,
		mergedFrom:     resumeMergedFrom,
		mergedDone:     resumeMergedDone,
		mergedHits:     resumeMergedHits,
		preExistingDir: preExistingDir,
		claim:          initialClaim,
	}

	// Step 1 (docs/ui.md 2.3): write preparing instance record before spawn (jobDir NOT created).
	// Register with s.wg while holding s.mu so Shutdown() waits for spawn + post-spawn persistInstance().
	s.mu.Lock()
	if s.closed {
		s.starting = false
		clearStarting = false
		s.mu.Unlock()
		_ = logFile.Close()
		return ActiveView{}, errors.New("supervisor is shutting down")
	}
	if prev := s.active; prev != nil {
		if !prev.exited && !prev.readOnly {
			s.starting = false
			clearStarting = false
			s.mu.Unlock()
			_ = logFile.Close()
			return ActiveView{}, errors.New("a search is already running in this UI instance; stop it first")
		}
		if prev.claim != nil {
			_ = prev.claim.Release()
			prev.claim = nil
		}
	}
	s.active = j
	releaseInitialClaim = false
	s.starting = false
	clearStarting = false
	s.wg.Add(1)
	s.mu.Unlock()
	defer s.wg.Done()
	s.persistInstance()

	cmd := exec.Command(s.binPath, argv...)
	cmd.Stdout = logFile
	cmd.Stderr = logFile
	configureDetached(cmd)

	if err := cmd.Start(); err != nil {
		_ = logFile.Close()
		s.mu.Lock()
		j.exited = true
		j.phase = "exited"
		j.overlayState = "failed"
		j.overlayReason = "spawn_error"
		j.overlayMessage = err.Error()
		if j.claim != nil {
			_ = j.claim.Release()
			j.claim = nil
		}
		v := s.snapshotLocked()
		s.lastView = v
		s.mu.Unlock()
		s.persistInstance()
		s.broadcast(v)
		return v, fmt.Errorf("spawn search: %w", err)
	}
	// Parent closes its copy of the log fd; child keeps its inherited file handle (no pipe!).
	_ = logFile.Close()

	pid := cmd.Process.Pid
	procStart, _ := lock.ProcStartForPID(pid)

	// Step 2: immediately record pid and proc_start in instance record.
	s.mu.Lock()
	j.cmd = cmd
	j.pid = pid
	j.procStart = procStart
	if !j.stopSent {
		j.phase = "spawned"
	}
	v := s.snapshotLocked()
	s.mu.Unlock()
	s.persistInstance()
	s.broadcast(v)

	// Waiter goroutine captures exact process exit code.
	// Deliberately NOT added to s.wg: C searches survive sidecar Shutdown().
	go s.waitChild(j, cmd)

	return v, nil
}

func (s *Supervisor) waitChild(j *managedJob, cmd *exec.Cmd) {
	err := cmd.Wait()
	select {
	case <-s.stopCh:
		return
	default:
	}
	code := 0
	if err != nil {
		var exitErr *exec.ExitError
		if errors.As(err, &exitErr) {
			code = exitErr.ExitCode()
		} else {
			code = 1
		}
	}

	s.mu.Lock()
	statusPath := j.statusPath
	jobDir := j.jobDir
	pid := j.pid
	jRun := j.run
	s.mu.Unlock()

	// Read final status.json outside s.mu ONLY if it belongs to this PID (and run if known).
	var finalSt *Status
	if statusPath != "" && pid > 0 {
		if st, serr := ReadStatusFile(statusPath); serr == nil {
			if st.PID == pid && (jRun == "" || st.Run == jRun) {
				st.RecentHits = MergeDiskHits(jobDir, st.RecentHits)
				finalSt = st
			}
		}
	}

	s.mu.Lock()
	if s.active == j {
		j.exited = true
		j.exitCode = &code
		j.phase = "exited"
		if finalSt != nil {
			j.lastStatus = finalSt
		}
		cleanTerminal := (j.lastStatus != nil && j.lastStatus.IsTerminal()) || code == 0
		if j.hardKilled && !cleanTerminal {
			j.overlayState = "failed"
			j.overlayReason = "hard_kill"
			j.overlayMessage = "process was forcefully terminated; work since the last checkpoint may be lost (resume is still possible)"
		} else if j.lastStatus == nil || !j.lastStatus.IsTerminal() {
			if j.overlayReason == "" {
				if code == 0 && j.stopSent {
					j.overlayState = "stopped"
					j.overlayReason = "control"
				} else if code == 0 {
					j.overlayState = "completed"
				} else {
					j.overlayState = "failed"
					j.overlayReason = "process_gone"
					j.overlayMessage = fmt.Sprintf("process exited with code %d without terminal status", code)
				}
			}
		}
		if j.claim != nil {
			_ = j.claim.Release()
			j.claim = nil
		}
		v := s.snapshotLocked()
		s.lastView = v
		s.mu.Unlock()
		s.persistInstance()
		s.broadcast(v)
		return
	}
	s.mu.Unlock()
}

// Stop initiates the documented stop escalation protocol (docs/ui.md section 5):
// early-stop memory queue -> atomic control write -> 20s wait -> verified SIGTERM (Linux)
// -> verified TerminateProcess/SIGKILL -> UI-only hard_kill overlay.
func (s *Supervisor) Stop() (ActiveView, error) {
	s.mu.Lock()
	if s.closed {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("supervisor is shutting down")
	}
	j := s.active
	if j == nil || j.exited {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("no active search to stop")
	}
	if j.readOnly {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("job is read-only (controlled by another UI instance)")
	}
	// Deduplicate repeated Stop() calls so we never spawn parallel escalations.
	if j.stopSent {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, nil
	}
	j.phase = "stopping"
	j.stopSent = true
	controlPath := j.controlPath
	jobDir := j.jobDir
	canWriteCtrl := controlPath != "" && (!j.preExistingDir || j.confirmedOwnDir)
	if !canWriteCtrl {
		// Step 0: job folder not ready yet; keep in memory and write once folder is owned by C.
		j.earlyStop = true
	}
	v := s.snapshotLocked()
	// Add to WaitGroup while holding s.mu and after checking !s.closed (eliminates Shutdown race).
	s.wg.Add(1)
	s.mu.Unlock()

	if canWriteCtrl {
		s.ctrlMu.Lock()
		var werr error
		if dirExists(jobDir) {
			werr = lock.WriteFileAtomic(controlPath, []byte("stop\n"), false)
		} else {
			werr = os.ErrNotExist
		}
		s.ctrlMu.Unlock()
		if werr != nil {
			s.mu.Lock()
			if s.active == j && !j.exited {
				j.earlyStop = true
			}
			s.mu.Unlock()
		}
	}

	s.persistInstance()
	s.broadcast(v)

	go s.escalateStop(j)
	return v, nil
}

// SetPower sends a live "power <1..100>" update via the active job's control file.
// Never overrides an already-requested stop.
func (s *Supervisor) SetPower(power int) (ActiveView, error) {
	if power < 1 || power > 100 {
		return s.View(), fmt.Errorf("power must be 1..100, got %d", power)
	}
	s.ctrlMu.Lock()
	defer s.ctrlMu.Unlock()

	s.mu.Lock()
	if s.closed {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("supervisor is shutting down")
	}
	j := s.active
	if j == nil || j.exited {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("no active search")
	}
	if j.readOnly {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("job is read-only (controlled by another UI instance)")
	}
	if j.stopSent {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("search is stopping")
	}
	if j.controlPath == "" {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("live power control is unavailable (no control file)")
	}
	controlPath := j.controlPath
	jobDir := j.jobDir
	ready := !j.preExistingDir || j.confirmedOwnDir
	canWriteNow := j.pendingReloadSeq == 0 && (j.lastCtrlKind == "" || j.lastCtrlKind == "power")
	s.mu.Unlock()

	if !ready || !dirExists(jobDir) {
		return s.View(), errors.New("search is still starting; try again in a moment")
	}
	if canWriteNow {
		payload := fmt.Sprintf("power %d\n", power)
		if err := lock.WriteFileAtomic(controlPath, []byte(payload), false); err != nil {
			return s.View(), fmt.Errorf("write control power: %w", err)
		}
	}

	s.mu.Lock()
	if s.active == j && !j.exited && !j.stopSent {
		j.spec.Power = power
		j.pendingPower = power
		if canWriteNow {
			j.lastCtrlKind = "power"
			j.lastCtrlSentAt = time.Now()
			j.pendingPowerSent = 1
		} else {
			j.pendingPowerSent = 0
		}
	}
	v := s.snapshotLocked()
	s.mu.Unlock()
	s.broadcast(v)
	return v, nil
}

// SetPriority sends a live OS process priority update over the control file.
func (s *Supervisor) SetPriority(prio string) (ActiveView, error) {
	if !IsValidPriority(prio) {
		return s.View(), fmt.Errorf("invalid priority: %q (expected below, normal, above or high)", prio)
	}
	s.ctrlMu.Lock()
	defer s.ctrlMu.Unlock()

	s.mu.Lock()
	if s.closed {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("supervisor is shutting down")
	}
	j := s.active
	if j == nil || j.exited {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("no active search")
	}
	if j.readOnly {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("job is read-only (controlled by another UI instance)")
	}
	if j.stopSent {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("search is stopping")
	}
	if j.controlPath == "" {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, errors.New("live priority control is unavailable (no control file)")
	}
	controlPath := j.controlPath
	jobDir := j.jobDir
	ready := !j.preExistingDir || j.confirmedOwnDir
	canWriteNow := j.pendingReloadSeq == 0 && (j.lastCtrlKind == "" || j.lastCtrlKind == "priority")
	s.mu.Unlock()

	if !ready || !dirExists(jobDir) {
		return s.View(), errors.New("search is still starting; try again in a moment")
	}
	if canWriteNow {
		payload := fmt.Sprintf("priority %s\n", prio)
		if err := lock.WriteFileAtomic(controlPath, []byte(payload), false); err != nil {
			return s.View(), fmt.Errorf("write control priority: %w", err)
		}
	}

	s.mu.Lock()
	if s.active == j && !j.exited && !j.stopSent {
		j.spec.Priority = prio
		j.pendingPriority = prio
		if canWriteNow {
			j.lastCtrlKind = "priority"
			j.lastCtrlSentAt = time.Now()
			j.pendingPrioritySent = 1
		} else {
			j.pendingPrioritySent = 0
		}
	}
	v := s.snapshotLocked()
	s.mu.Unlock()
	s.broadcast(v)
	return v, nil
}

// flushPendingControl writes the next queued power or priority command once the single-line
// control file is free (i.e. after C confirms the prior command in status.json).
// Lock order: pollMu -> ctrlMu -> mu.
func (s *Supervisor) flushPendingControl(j *managedJob) {
	s.ctrlMu.Lock()
	defer s.ctrlMu.Unlock()

	s.mu.Lock()
	if s.active != j || j.exited || j.readOnly || j.stopSent || j.controlPath == "" || j.pendingReloadSeq > 0 || j.lastCtrlKind != "" {
		s.mu.Unlock()
		return
	}
	controlPath := j.controlPath
	jobDir := j.jobDir
	ready := !j.preExistingDir || j.confirmedOwnDir
	kind := ""
	payload := ""
	if j.pendingPower > 0 {
		kind = "power"
		payload = fmt.Sprintf("power %d\n", j.pendingPower)
	} else if j.pendingPriority != "" {
		kind = "priority"
		payload = fmt.Sprintf("priority %s\n", j.pendingPriority)
	}
	s.mu.Unlock()

	if kind == "" || !ready || !dirExists(jobDir) {
		return
	}
	if err := lock.WriteFileAtomic(controlPath, []byte(payload), false); err != nil {
		return
	}
	s.mu.Lock()
	if s.active == j && !j.exited && !j.stopSent && j.pendingReloadSeq == 0 && j.lastCtrlKind == "" {
		j.lastCtrlKind = kind
		j.lastCtrlSentAt = time.Now()
		if kind == "power" {
			j.pendingPowerSent = 1
		} else if kind == "priority" {
			j.pendingPrioritySent = 1
		}
	}
	s.mu.Unlock()
}

// ReloadTargets atomically writes the pre-registered live targets file, updates ui-job.json,
// and triggers an in-process zero-downtime hot-reload in C via `reload <seq>`.
func (s *Supervisor) ReloadTargets(targets []TargetSpec, uiTargets []TargetSpec) (ActiveView, uint64, error) {
	payload, err := FormatLiveTargets(targets)
	if err != nil {
		return s.View(), 0, err
	}
	s.ctrlMu.Lock()
	defer s.ctrlMu.Unlock()

	s.mu.Lock()
	if s.closed {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, 0, errors.New("supervisor is shutting down")
	}
	j := s.active
	if j == nil || j.exited {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, 0, errors.New("no active search")
	}
	if j.readOnly {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, 0, errors.New("job is read-only (controlled by another UI instance)")
	}
	if j.stopSent {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, 0, errors.New("search is stopping")
	}
	if j.controlPath == "" || j.targetsFilePath == "" {
		v := s.snapshotLocked()
		s.mu.Unlock()
		return v, 0, errors.New("live target hot-reload is unavailable for this job")
	}
	controlPath := j.controlPath
	targetsFilePath := j.targetsFilePath
	jobDir := j.jobDir
	ready := !j.preExistingDir || j.confirmedOwnDir
	nextSeq := j.reloadSeq + 1
	if j.lastStatus != nil && j.lastStatus.ReloadSeq >= nextSeq {
		nextSeq = j.lastStatus.ReloadSeq + 1
	}
	if j.lastStatus != nil && j.lastStatus.TargetsGen >= nextSeq {
		nextSeq = j.lastStatus.TargetsGen + 1
	}
	s.mu.Unlock()

	if !ready || !dirExists(jobDir) {
		return s.View(), 0, errors.New("search is still starting; try again in a moment")
	}
	if err := lock.WriteFileAtomic(targetsFilePath, payload, false); err != nil {
		return s.View(), 0, fmt.Errorf("write live targets file: %w", err)
	}
	ctrlPayload := fmt.Sprintf("reload %d\n", nextSeq)
	if err := lock.WriteFileAtomic(controlPath, []byte(ctrlPayload), false); err != nil {
		return s.View(), 0, fmt.Errorf("write control reload: %w", err)
	}

	s.mu.Lock()
	if s.active == j && !j.exited && !j.stopSent {
		j.reloadSeq = nextSeq
		j.pendingReloadSeq = nextSeq
		j.lastCtrlKind = "reload"
		j.lastCtrlSentAt = time.Now()
		j.pendingPowerSent = 0
		j.pendingPrioritySent = 0
		j.pendingTargets = cloneTargets(targets)
		if len(uiTargets) > 0 {
			j.pendingUITargets = cloneTargets(uiTargets)
		} else {
			j.pendingUITargets = nil
		}
	}
	v := s.snapshotLocked()
	s.mu.Unlock()
	s.broadcast(v)
	return v, nextSeq, nil
}

func (s *Supervisor) escalateStop(j *managedJob) {
	defer s.wg.Done()
	s.mu.Lock()
	stopWait := s.stopWait
	termWait := s.termWait
	hasControl := j.controlPath != ""
	s.mu.Unlock()

	// Only wait stopWait when a control file exists; adopted CLI jobs without --control
	// cannot receive control-file stop and escalate immediately.
	if hasControl {
		deadline := time.Now().Add(stopWait)
		for time.Now().Before(deadline) {
			select {
			case <-s.stopCh:
				return
			case <-time.After(150 * time.Millisecond):
			}
			s.mu.Lock()
			if s.active != j || j.exited {
				s.mu.Unlock()
				return
			}
			tryEarly := j.earlyStop && j.controlPath != "" && (!j.preExistingDir || j.confirmedOwnDir)
			controlPath := j.controlPath
			jobDir := j.jobDir
			adopted := j.adopted
			pid := j.pid
			tok := j.procStart
			s.mu.Unlock()

			if tryEarly && dirExists(jobDir) {
				s.ctrlMu.Lock()
				werr := lock.WriteFileAtomic(controlPath, []byte("stop\n"), false)
				s.ctrlMu.Unlock()
				if werr == nil {
					s.mu.Lock()
					if s.active == j {
						j.earlyStop = false
					}
					s.mu.Unlock()
				}
			}

			// For spawned jobs, waitChild is the sole exit observer (so exit code 0 is never lost).
			if adopted && pid > 0 && tok != "" {
				alive, _, err := lock.VerifyProcess(pid, tok)
				if err == nil && !alive {
					s.markAdoptedExited(j)
					return
				}
			}
		}
	}

	// Step 3 (Linux): verified SIGTERM + wait up to termWait.
	s.mu.Lock()
	if s.active != j || j.exited {
		s.mu.Unlock()
		return
	}
	adopted := j.adopted
	pid := j.pid
	tok := j.procStart
	s.mu.Unlock()

	if pid <= 0 || tok == "" {
		s.setOverlay(j, "", "cannot_safely_stop", "cannot safely stop: missing verified process identity")
		return
	}
	sent, serr := lock.SoftSignalVerified(pid, tok)
	if errors.Is(serr, lock.ErrIdentityMismatch) {
		s.setOverlay(j, "", "cannot_safely_stop", "cannot safely stop: PID identity mismatch")
		return
	}
	if sent {
		termDeadline := time.Now().Add(termWait)
		for time.Now().Before(termDeadline) {
			select {
			case <-s.stopCh:
				return
			case <-time.After(150 * time.Millisecond):
			}
			s.mu.Lock()
			exited := s.active != j || j.exited
			s.mu.Unlock()
			if exited {
				return
			}
			if adopted {
				alive, _, err := lock.VerifyProcess(pid, tok)
				if err == nil && !alive {
					s.markAdoptedExited(j)
					return
				}
			}
		}
	}

	// Step 4: verified hard kill (TerminateProcess on Windows / SIGKILL on Linux).
	s.mu.Lock()
	if s.active != j || j.exited {
		s.mu.Unlock()
		return
	}
	s.mu.Unlock()

	killed, err := lock.TerminateVerified(pid, tok)
	if err != nil {
		if errors.Is(err, lock.ErrIdentityMismatch) {
			s.setOverlay(j, "", "cannot_safely_stop", "cannot safely stop: PID identity mismatch")
			return
		}
		s.setOverlay(j, "", "cannot_safely_stop", "cannot safely stop: "+err.Error())
		return
	}
	if !killed {
		// Process already exited before TerminateProcess/SIGKILL could fire: do NOT mark hard_kill.
		if adopted {
			s.markAdoptedExited(j)
		}
		return
	}

	const hardKillMsg = "process was forcefully terminated; work since the last checkpoint may be lost (resume is still possible)"
	if !adopted {
		// Record confirmed hardKilled so waitChild applies hard_kill if still running,
		// or upgrade waitChild's non-clean process_gone overlay if waitChild already finished.
		s.mu.Lock()
		if s.active != j {
			s.mu.Unlock()
			return
		}
		j.hardKilled = true
		hasCleanOrTerminal := (j.lastStatus != nil && j.lastStatus.IsTerminal()) || (j.exitCode != nil && *j.exitCode == 0)
		if hasCleanOrTerminal {
			s.mu.Unlock()
			return
		}
		j.overlayState = "failed"
		j.overlayReason = "hard_kill"
		j.overlayMessage = hardKillMsg
		v := s.snapshotLocked()
		if j.exited {
			s.lastView = v
		}
		s.mu.Unlock()
		s.persistInstance()
		s.broadcast(v)
		return
	}

	// For adopted jobs, mark hardKilled and wait briefly for OS death (interruptible by Shutdown),
	// then finalize via markAdoptedExited so terminal status.json is respected.
	s.mu.Lock()
	if s.active == j {
		j.hardKilled = true
	}
	s.mu.Unlock()

	killWait := time.Now().Add(2 * time.Second)
	for time.Now().Before(killWait) {
		alive, _, err := lock.VerifyProcess(pid, tok)
		if err == nil && !alive {
			break
		}
		select {
		case <-s.stopCh:
			return
		case <-time.After(50 * time.Millisecond):
		}
	}
	s.markAdoptedExited(j)
}

func (s *Supervisor) setOverlay(j *managedJob, state, reason, msg string) {
	s.mu.Lock()
	if s.active == j {
		if state != "" {
			j.overlayState = state
		}
		j.overlayReason = reason
		j.overlayMessage = msg
		v := s.snapshotLocked()
		s.lastView = v
		s.mu.Unlock()
		s.persistInstance()
		s.broadcast(v)
		return
	}
	s.mu.Unlock()
}

func (s *Supervisor) markAdoptedExited(j *managedJob) {
	s.mu.Lock()
	if s.active != j || j.exited {
		s.mu.Unlock()
		return
	}
	statusPath := j.statusPath
	jobDir := j.jobDir
	pid := j.pid
	jRun := j.run
	s.mu.Unlock()

	var finalSt *Status
	if statusPath != "" && pid > 0 {
		if st, err := ReadStatusFile(statusPath); err == nil {
			if st.PID == pid && (jRun == "" || st.Run == jRun) {
				st.RecentHits = MergeDiskHits(jobDir, st.RecentHits)
				finalSt = st
			}
		}
	}

	s.mu.Lock()
	if s.active == j && !j.exited {
		j.exited = true
		j.phase = "exited"
		if finalSt != nil {
			j.lastStatus = finalSt
		}
		hasTerminal := j.lastStatus != nil && j.lastStatus.IsTerminal()
		if j.hardKilled && !hasTerminal {
			j.overlayState = "failed"
			j.overlayReason = "hard_kill"
			j.overlayMessage = "process was forcefully terminated; work since the last checkpoint may be lost (resume is still possible)"
		} else if !hasTerminal {
			if j.overlayReason == "" {
				if j.stopSent {
					j.overlayState = "stopped"
					j.overlayReason = "control"
				} else {
					j.overlayState = "failed"
					j.overlayReason = "process_gone"
					j.overlayMessage = "search process is no longer running"
				}
			}
		}
		if j.claim != nil {
			_ = j.claim.Release()
			j.claim = nil
		}
		v := s.snapshotLocked()
		s.lastView = v
		s.mu.Unlock()
		s.persistInstance()
		s.broadcast(v)
		return
	}
	s.mu.Unlock()
}

type adoptCandidate struct {
	jobID           string
	jobDir          string
	launchID        string
	controlPath     string
	targetsFilePath string
	statusPath      string
	logPath         string
	pid             int
	procStart       string
	run             string
	ownerLive       bool
}

func (s *Supervisor) isSidecarOwnerLive(rec lock.InstanceRecord) bool {
	if rec.LaunchID == "" || rec.LaunchID == s.launchID {
		return false
	}
	if rec.UIPID <= 0 || rec.UIProcStart == "" {
		return false
	}
	if rec.UIPID == os.Getpid() {
		if rec.UIProcStart != s.uiStart {
			return false
		}
		liveSupMu.Lock()
		alive := liveSupervisors[rec.LaunchID]
		liveSupMu.Unlock()
		return alive
	}
	alive, verified, verr := lock.VerifyProcess(rec.UIPID, rec.UIProcStart)
	return verr == nil && alive && verified
}

func (s *Supervisor) hasOtherLiveOwner(jobDir string, pid int) bool {
	recs, _ := lock.LoadAllInstanceRecords(s.appRoot)
	cleanTarget := filepath.Clean(jobDir)
	for _, rec := range recs {
		if !s.isSidecarOwnerLive(rec) {
			continue
		}
		for _, jr := range rec.Jobs {
			if jr.PID == pid && jr.State != "exited" && filepath.Clean(jr.JobDir) == cleanTarget {
				return true
			}
		}
	}
	return false
}

// Adopt scans existing instance records and run.lock snapshots on startup,
// verifying OS pid + proc_start (and run when available) before adopting a live job.
// Prefers claiming unclaimed live orphaned jobs over read-only fallback.
func (s *Supervisor) Adopt() (bool, error) {
	lock.PruneStaleInstanceRecords(s.appRoot, s.launchID)

	candIdx := make(map[string]int)
	var cands []adoptCandidate

	addCand := func(c adoptCandidate) {
		key := fmt.Sprintf("%s#%d", filepath.Clean(c.jobDir), c.pid)
		if idx, exists := candIdx[key]; exists {
			existing := &cands[idx]
			existing.ownerLive = existing.ownerLive || c.ownerLive
			if existing.controlPath == "" && c.controlPath != "" {
				existing.controlPath = c.controlPath
			}
			if existing.targetsFilePath == "" && c.targetsFilePath != "" {
				existing.targetsFilePath = c.targetsFilePath
			}
			if existing.logPath == "" && c.logPath != "" {
				existing.logPath = c.logPath
			}
			if existing.launchID == "" && c.launchID != "" {
				existing.launchID = c.launchID
			}
			if existing.run == "" && c.run != "" {
				existing.run = c.run
			}
			return
		}
		candIdx[key] = len(cands)
		cands = append(cands, c)
	}

	// 1. Collect live verified candidates from persisted instance records first (has log_path & control_path).
	recs, _ := lock.LoadAllInstanceRecords(s.appRoot)
	for _, rec := range recs {
		if rec.LaunchID == s.launchID {
			continue
		}
		ownerLive := s.isSidecarOwnerLive(rec)
		for _, jr := range rec.Jobs {
			if jr.PID <= 0 || jr.ProcStart == "" || jr.State == "exited" {
				continue
			}
			alive, verified, err := lock.VerifyProcess(jr.PID, jr.ProcStart)
			if err != nil || !alive || !verified {
				continue
			}
			addCand(adoptCandidate{
				jobID:           jr.JobID,
				jobDir:          jr.JobDir,
				launchID:        jr.LaunchID,
				controlPath:     jr.ControlPath,
				targetsFilePath: jr.TargetsFilePath,
				statusPath:      jr.StatusPath,
				logPath:         jr.LogPath,
				pid:             jr.PID,
				procStart:       jr.ProcStart,
				run:             jr.Run,
				ownerLive:       ownerLive,
			})
		}
	}

	// 2. Fallback: scan data/jobs/*/run.lock and results/*/run.lock as discovery hints.
	for _, base := range []string{filepath.Join(s.appRoot, "data", "jobs"), filepath.Join(s.appRoot, "results")} {
		entries, err := os.ReadDir(base)
		if err != nil {
			continue
		}
		for _, e := range entries {
			if !e.IsDir() {
				continue
			}
			jdir := filepath.Join(base, e.Name())
			rl, err := ReadRunLock(filepath.Join(jdir, "run.lock"))
			if err != nil || rl.PID <= 0 || rl.ProcStart == "" {
				continue
			}
			alive, verified, verr := lock.VerifyProcess(rl.PID, rl.ProcStart)
			if verr != nil || !alive || !verified {
				continue
			}
			ctrl := ""
			if rl.Control != nil {
				ctrl = *rl.Control
			}
			addCand(adoptCandidate{
				jobID:       e.Name(),
				jobDir:      jdir,
				controlPath: ctrl,
				statusPath:  filepath.Join(jdir, "status.json"),
				pid:         rl.PID,
				procStart:   rl.ProcStart,
				run:         rl.Run,
			})
		}
	}

	// Pass 1: prefer claiming an unclaimed live orphan job (skip jobs owned by another currently live sidecar).
	for _, c := range cands {
		if c.ownerLive {
			continue
		}
		if s.tryAdoptCandidate(c, false) {
			return true, nil
		}
	}
	// Pass 2: if all live jobs are owned by other live sidecars, observe the first read-only.
	for _, c := range cands {
		if s.tryAdoptCandidate(c, true) {
			return true, nil
		}
	}
	return false, nil
}

func (s *Supervisor) tryAdoptCandidate(c adoptCandidate, allowReadOnly bool) bool {
	var st *Status
	run := c.run
	if c.statusPath != "" {
		if parsed, err := ReadStatusFile(c.statusPath); err == nil {
			if parsed.PID == c.pid && (run == "" || parsed.Run == run) {
				parsed.RecentHits = MergeDiskHits(c.jobDir, parsed.RecentHits)
				st = parsed
				if run == "" {
					run = parsed.Run
				}
			}
		}
	}

	var claim *lock.JobClaim
	readOnly := false
	if c.ownerLive {
		if !allowReadOnly {
			return false
		}
		readOnly = true
	} else if dirExists(c.jobDir) && lock.IsASCII(c.jobDir) {
		cl, err := lock.AcquireJobClaim(c.jobDir)
		if err != nil {
			if !allowReadOnly {
				return false
			}
			readOnly = true
		} else {
			claim = cl
		}
	} else {
		if !allowReadOnly {
			return false
		}
		readOnly = true
	}

	// Re-verify process identity after acquiring claim (docs/ui.md 2.1).
	alive, verified, err := lock.VerifyProcess(c.pid, c.procStart)
	if err != nil || !alive || !verified {
		if claim != nil {
			_ = claim.Release()
		}
		return false
	}

	var adoptedSpec SearchSpec
	var adoptedTargetsFile string
	if c.targetsFilePath != "" {
		if clean, verr := lock.ValidateManagedPath(s.appRoot, c.targetsFilePath, true); verr == nil {
			adoptedTargetsFile = clean
		}
	}
	adoptedCreated := float64(time.Now().UnixMilli()) / 1000.0
	var adoptedMerged bool
	var adoptedMergedFrom []string
	var adoptedMergedDone string
	var adoptedMergedHits int
	var adoptedArgv []string
	if prevMeta, ok := readUIJobMeta(c.jobDir); ok {
		adoptedSpec = prevMeta.Spec
		if prevMeta.Created > 0 {
			adoptedCreated = prevMeta.Created
		}
		adoptedMerged = prevMeta.Merged
		adoptedMergedFrom = append([]string(nil), prevMeta.MergedFrom...)
		adoptedMergedDone = prevMeta.MergedDone
		adoptedMergedHits = prevMeta.MergedHits
		adoptedArgv = append([]string(nil), prevMeta.Argv...)
		ctrlMatch := c.controlPath != "" && prevMeta.Spec.ControlPath != "" && sameCleanPath(c.controlPath, prevMeta.Spec.ControlPath)
		if adoptedTargetsFile == "" && prevMeta.Spec.TargetsFilePath != "" &&
			((c.launchID != "" && prevMeta.LaunchID == c.launchID) || (c.launchID == "" && ctrlMatch)) {
			if clean, verr := lock.ValidateManagedPath(s.appRoot, prevMeta.Spec.TargetsFilePath, true); verr == nil {
				adoptedTargetsFile = clean
			}
		}
	}
	adoptedSpec.TargetsFilePath = adoptedTargetsFile
	adoptedSpec.ControlPath = c.controlPath
	if c.statusPath != "" {
		adoptedSpec.StatusPath = c.statusPath
	}
	j := &managedJob{
		jobID:           c.jobID,
		jobDir:          c.jobDir,
		launchID:        c.launchID,
		controlPath:     c.controlPath,
		targetsFilePath: adoptedTargetsFile,
		statusPath:      c.statusPath,
		logPath:         c.logPath,
		pid:             c.pid,
		procStart:       c.procStart,
		run:             run,
		phase:           "running",
		spec:            adoptedSpec,
		argv:            adoptedArgv,
		merged:          adoptedMerged,
		mergedFrom:      adoptedMergedFrom,
		mergedDone:      adoptedMergedDone,
		mergedHits:      adoptedMergedHits,
		adopted:         true,
		readOnly:        readOnly,
		confirmedOwnDir: true,
		claim:           claim,
		uiJobWritten:    true,
		lastStatus:      st,
		created:         adoptedCreated,
	}
	s.mu.Lock()
	s.active = j
	v := s.snapshotLocked()
	s.mu.Unlock()
	s.persistInstance()
	s.broadcast(v)
	return true
}

func (s *Supervisor) pollLoop() {
	defer s.wg.Done()
	ticker := time.NewTicker(500 * time.Millisecond)
	defer ticker.Stop()

	for {
		select {
		case <-s.stopCh:
			return
		case <-ticker.C:
			s.pollOnce()
		}
	}
}

func (s *Supervisor) pollOnce() {
	s.pollMu.Lock()
	defer s.pollMu.Unlock()

	s.mu.Lock()
	j := s.active
	if j == nil || j.exited || j.phase == "preparing" || j.pid <= 0 {
		s.mu.Unlock()
		return
	}
	jobID := j.jobID
	jobDir := j.jobDir
	launchID := j.launchID
	statusPath := j.statusPath
	controlPath := j.controlPath
	pid := j.pid
	procStart := j.procStart
	adopted := j.adopted
	readOnly := j.readOnly
	starting := s.starting
	earlyStop := j.earlyStop
	uiJobWritten := j.uiJobWritten
	hasClaim := j.claim != nil
	jRun := j.run
	preExisting := j.preExistingDir
	confirmedOwn := j.confirmedOwnDir
	s.mu.Unlock()

	changed := false
	needPersist := false

	// Step A: discover run.lock matching THIS pid (confirms C owns jobDir on resume too).
	if dirExists(jobDir) && (jRun == "" || !confirmedOwn) {
		if rl, err := ReadRunLock(filepath.Join(jobDir, "run.lock")); err == nil && rl.PID == pid {
			if procStart == "" || rl.ProcStart == procStart {
				jRun = rl.Run
				confirmedOwn = true
				s.mu.Lock()
				if s.active == j && !j.exited {
					j.run = rl.Run
					j.confirmedOwnDir = true
					if j.phase == "spawned" && !j.stopSent {
						j.phase = "running"
					}
					needPersist = true
					changed = true
				}
				s.mu.Unlock()
			}
		}
	}

	// Step B: read status.json ONLY if it matches THIS pid (and run if known).
	var commitReloadSeq uint64
	needFlushCtrl := false
	gotStatus := false
	if statusPath != "" {
		if st, err := ReadStatusFile(statusPath); err == nil {
			if st.PID == pid && (jRun == "" || st.Run == jRun) {
				gotStatus = true
				st.RecentHits = MergeDiskHits(jobDir, st.RecentHits)
				confirmedOwn = true
				s.mu.Lock()
				if s.active == j && !j.exited {
					j.confirmedOwnDir = true
					if j.run == "" && st.Run != "" {
						j.run = st.Run
						jRun = st.Run
					}
					if j.phase == "spawned" && !j.stopSent {
						j.phase = "running"
					}
					// Never overwrite a terminal status with a stale non-terminal status.
					if !(j.lastStatus != nil && j.lastStatus.IsTerminal() && !st.IsTerminal()) {
						if statusChanged(j.lastStatus, st) {
							j.lastStatus = st
							changed = true
							needPersist = true
						}
					}
					// Reconcile pending live target reload ONLY once C acknowledges it in status.json.
					if j.pendingReloadSeq > 0 {
						if st.TargetsGen >= j.pendingReloadSeq && st.ReloadError == "" {
							commitReloadSeq = j.pendingReloadSeq
						} else if st.ReloadSeq >= j.pendingReloadSeq && st.ReloadError != "" {
							j.pendingReloadSeq = 0
							j.pendingTargets = nil
							j.pendingUITargets = nil
							if j.lastCtrlKind == "reload" {
								j.lastCtrlKind = ""
							}
							changed = true
						}
					}
					// Reconcile pending power / priority control updates against C's actual status.json.
					// Only count unapplied timeout ticks while C is actively searching (not during startup self-test).
					searching := st.State == "searching"
					if j.pendingPower > 0 {
						if st.Power == j.pendingPower {
							j.pendingPower = 0
							j.pendingPowerSent = 0
							if j.lastCtrlKind == "power" {
								j.lastCtrlKind = ""
							}
						} else if searching && j.lastCtrlKind == "power" {
							j.pendingPowerSent++
							if j.pendingPowerSent >= 6 {
								j.pendingPower = 0
								j.pendingPowerSent = 0
								j.lastCtrlKind = ""
								if st.Power >= 1 && st.Power <= 100 && j.spec.Power != st.Power {
									j.spec.Power = st.Power
									changed = true
								}
							}
						}
					} else if st.Power >= 1 && st.Power <= 100 && j.spec.Power != st.Power {
						j.spec.Power = st.Power
						changed = true
					}
					if j.pendingPriority != "" {
						if st.Priority == j.pendingPriority {
							j.pendingPriority = ""
							j.pendingPrioritySent = 0
							if j.lastCtrlKind == "priority" {
								j.lastCtrlKind = ""
							}
						} else if searching && j.lastCtrlKind == "priority" {
							j.pendingPrioritySent++
							// Give C ~3s while searching to apply priority; on Linux EPERM (e.g. below -> normal without root),
							// C keeps its effective priority in status.json, so resync spec.Priority from status.json.
							if j.pendingPrioritySent >= 6 {
								j.pendingPriority = ""
								j.pendingPrioritySent = 0
								j.lastCtrlKind = ""
								if IsValidPriority(st.Priority) && j.spec.Priority != st.Priority {
									j.spec.Priority = st.Priority
									changed = true
								}
							}
						}
					} else if IsValidPriority(st.Priority) && j.spec.Priority != st.Priority {
						j.spec.Priority = st.Priority
						changed = true
					}
					if j.pendingReloadSeq == 0 && j.lastCtrlKind == "" && (j.pendingPower > 0 || j.pendingPriority != "") {
						needFlushCtrl = true
					}
				}
				s.mu.Unlock()
			}
		}
	}
	if !gotStatus {
		// If status.json is absent or disabled (e.g. adopted CLI job without --status),
		// never wedge the control queue forever: release the current slot after 3s.
		s.mu.Lock()
		if s.active == j && !j.exited && j.lastCtrlKind != "" && !j.lastCtrlSentAt.IsZero() &&
			time.Since(j.lastCtrlSentAt) >= 3*time.Second {
			switch j.lastCtrlKind {
			case "power":
				j.pendingPower = 0
				j.pendingPowerSent = 0
			case "priority":
				j.pendingPriority = ""
				j.pendingPrioritySent = 0
			case "reload":
				j.pendingReloadSeq = 0
				j.pendingTargets = nil
				j.pendingUITargets = nil
			}
			j.lastCtrlKind = ""
			if j.pendingReloadSeq == 0 && (j.pendingPower > 0 || j.pendingPriority != "") {
				needFlushCtrl = true
			}
		}
		s.mu.Unlock()
	}

	// Commit accepted live target reload to j.spec and ui-job.json under pollMu -> uiJobMu -> mu.
	if commitReloadSeq > 0 {
		var metaCopy *UIJobMetadata
		s.uiJobMu.Lock()
		s.mu.Lock()
		if s.active == j && !j.exited && j.pendingReloadSeq == commitReloadSeq {
			j.spec.Targets = cloneTargets(j.pendingTargets)
			if len(j.pendingUITargets) > 0 {
				j.spec.UITargets = cloneTargets(j.pendingUITargets)
			} else {
				j.spec.UITargets = nil
			}
			j.pendingReloadSeq = 0
			j.pendingTargets = nil
			j.pendingUITargets = nil
			if j.lastCtrlKind == "reload" {
				j.lastCtrlKind = ""
			}
			if j.lastCtrlKind == "" && (j.pendingPower > 0 || j.pendingPriority != "") {
				needFlushCtrl = true
			}
			changed = true
			if j.uiJobWritten {
				mc := UIJobMetadata{
					V:          1,
					JobID:      j.jobID,
					LaunchID:   j.launchID,
					Created:    j.created,
					Merged:     j.merged,
					MergedFrom: append([]string(nil), j.mergedFrom...),
					MergedDone: j.mergedDone,
					MergedHits: j.mergedHits,
					Spec:       cloneSearchSpec(j.spec),
					Argv:       append([]string(nil), j.argv...),
				}
				metaCopy = &mc
			}
		}
		s.mu.Unlock()
		if metaCopy != nil {
			if b, merr := json.MarshalIndent(metaCopy, "", "  "); merr == nil {
				_ = lock.WriteFileAtomic(filepath.Join(jobDir, "ui-job.json"), append(b, '\n'), true)
			}
		}
		s.uiJobMu.Unlock()
	}

	if needFlushCtrl {
		s.flushPendingControl(j)
	}

	// Step C: once C owns jobDir (new folder appeared OR resume run confirmed), write ui-job.json, claim, flush earlyStop.
	if dirExists(jobDir) && (!preExisting || confirmedOwn) {
		if !uiJobWritten {
			// Serialize with ReloadTargets() and snapshot fresh j.spec under uiJobMu -> mu
			// so a concurrent live target reload is never overwritten with stale pre-reload targets.
			s.uiJobMu.Lock()
			s.mu.Lock()
			stillLive := s.active == j && !j.exited && !j.uiJobWritten
			var meta UIJobMetadata
			if stillLive {
				meta = UIJobMetadata{
					V:          1,
					JobID:      jobID,
					LaunchID:   launchID,
					Created:    j.created,
					Merged:     j.merged,
					MergedFrom: append([]string(nil), j.mergedFrom...),
					MergedDone: j.mergedDone,
					MergedHits: j.mergedHits,
					Spec:       cloneSearchSpec(j.spec),
					Argv:       append([]string(nil), j.argv...),
				}
			}
			s.mu.Unlock()
			if stillLive {
				if data, err := json.MarshalIndent(meta, "", "  "); err == nil {
					data = append(data, '\n')
					if err := lock.WriteFileAtomic(filepath.Join(jobDir, "ui-job.json"), data, true); err == nil {
						s.mu.Lock()
						if s.active == j && !j.exited {
							j.uiJobWritten = true
						}
						s.mu.Unlock()
					}
				}
			}
			s.uiJobMu.Unlock()
		}
		if !hasClaim && !adopted && !starting {
			c, err := lock.AcquireJobClaim(jobDir)
			if err == nil {
				s.mu.Lock()
				if s.active == j && !j.exited && !s.starting && j.claim == nil {
					j.claim = c
					if j.readOnly {
						j.readOnly = false
						changed = true
						needPersist = true
					}
				} else {
					_ = c.Release()
				}
				s.mu.Unlock()
			} else if errors.Is(err, lock.ErrBusy) {
				// Another sidecar holds the per-job claim: demote to read-only immediately
				// (guard on j.claim == nil so a concurrent pollOnce does not self-demote).
				s.mu.Lock()
				if s.active == j && !j.exited && !j.readOnly && j.claim == nil {
					j.readOnly = true
					changed = true
					needPersist = true
				}
				s.mu.Unlock()
			}
		} else if adopted && readOnly && !hasClaim && !starting && !s.hasOtherLiveOwner(jobDir, pid) {
			// Opportunistically upgrade read-only adopted job once no other live sidecar owns it.
			if c, err := lock.AcquireJobClaim(jobDir); err == nil {
				s.mu.Lock()
				if s.active == j && !j.exited && !s.starting && j.claim == nil {
					j.claim = c
					j.readOnly = false
					changed = true
					needPersist = true
				} else {
					_ = c.Release()
				}
				s.mu.Unlock()
			}
		}
		if earlyStop && controlPath != "" {
			s.mu.Lock()
			stillLive := s.active == j && !j.exited && !j.readOnly
			s.mu.Unlock()
			if stillLive {
				s.ctrlMu.Lock()
				werr := lock.WriteFileAtomic(controlPath, []byte("stop\n"), false)
				s.ctrlMu.Unlock()
				if werr == nil {
					s.mu.Lock()
					if s.active == j {
						j.earlyStop = false
					}
					s.mu.Unlock()
				}
			}
		}
	}

	if needPersist {
		s.persistInstance()
	}

	// Step D: for adopted jobs (no exec.Cmd.Wait), detect process exit via OS verification.
	if adopted && pid > 0 && procStart != "" {
		alive, verified, err := lock.VerifyProcess(pid, procStart)
		if err == nil && (!alive || !verified) {
			s.markAdoptedExited(j)
			return
		}
	}

	if changed {
		s.broadcast(s.View())
	}
}

const maxTailLogBytes int64 = 512 * 1024

// TailLog returns up to maxLines trailing lines of the active job's log file (or given path),
// reading at most maxTailLogBytes from the end so multi-day logs never cause memory spikes.
func TailLog(path string, maxLines int) ([]string, error) {
	if path == "" {
		return nil, nil
	}
	if maxLines <= 0 {
		maxLines = 500
	}
	data, truncated, err := lock.ReadFileTailShared(path, maxTailLogBytes)
	if err != nil {
		if os.IsNotExist(err) {
			return nil, nil
		}
		return nil, err
	}
	raw := strings.ReplaceAll(string(data), "\r\n", "\n")
	if truncated {
		if idx := strings.IndexByte(raw, '\n'); idx >= 0 {
			raw = raw[idx+1:]
		} else {
			raw = ""
		}
	}
	lines := strings.Split(strings.TrimRight(raw, "\n"), "\n")
	if len(lines) == 1 && lines[0] == "" {
		return nil, nil
	}
	if len(lines) > maxLines {
		lines = lines[len(lines)-maxLines:]
	}
	return lines, nil
}

func sameCleanPath(a, b string) bool {
	ca := filepath.Clean(a)
	cb := filepath.Clean(b)
	if runtime.GOOS == "windows" {
		return strings.EqualFold(ca, cb)
	}
	return ca == cb
}

func dirExists(p string) bool {
	if p == "" {
		return false
	}
	fi, err := os.Stat(p)
	return err == nil && fi.IsDir()
}

func readUIJobSpec(jobDir string) (SearchSpec, bool) {
	meta, ok := readUIJobMeta(jobDir)
	return meta.Spec, ok
}

func readUIJobMeta(jobDir string) (UIJobMetadata, bool) {
	if jobDir == "" {
		return UIJobMetadata{}, false
	}
	raw, err := lock.ReadFileShared(filepath.Join(jobDir, "ui-job.json"))
	if err != nil {
		return UIJobMetadata{}, false
	}
	var meta UIJobMetadata
	if err := json.Unmarshal(raw, &meta); err != nil {
		return UIJobMetadata{}, false
	}
	return meta, true
}
