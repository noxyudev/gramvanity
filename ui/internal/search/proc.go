package search

import (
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
	V        int        `json:"v"`
	JobID    string     `json:"job_id"`
	LaunchID string     `json:"launch_id"`
	Created  float64    `json:"created"`
	Spec     SearchSpec `json:"spec"`
	Argv     []string   `json:"argv"`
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
	closed    bool
	starting  bool
	active    *managedJob
	lastView  ActiveView
	listeners map[chan ActiveView]struct{}
	stopCh    chan struct{}
	wg        sync.WaitGroup
}

type managedJob struct {
	jobID           string
	jobDir          string
	launchID        string
	controlPath     string
	statusPath      string
	logPath         string
	pid             int
	procStart       string
	run             string
	phase           string
	spec            SearchSpec
	argv            []string
	created         float64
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
	hardKilling     bool
	overlayState    string
	overlayReason   string
	overlayMessage  string
	lastStatus      *Status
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

// StartBackground starts the status polling goroutine.
func (s *Supervisor) StartBackground() {
	s.mu.Lock()
	if s.closed {
		s.mu.Unlock()
		return
	}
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
		sc := j.spec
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

func (s *Supervisor) persistInstanceLocked() {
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
		rec.Jobs = []lock.OwnedJobRecord{{
			JobID:       j.jobID,
			JobDir:      j.jobDir,
			LaunchID:    j.launchID,
			ControlPath: j.controlPath,
			StatusPath:  j.statusPath,
			LogPath:     j.logPath,
			PID:         j.pid,
			ProcStart:   j.procStart,
			Run:         j.run,
			State:       j.phase,
			Overlay:     j.overlayReason,
			Argv:        j.argv,
			Created:     j.created,
			ExitCode:    j.exitCode,
		}}
	}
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
		spec.OutDir = clean
	}
	if spec.CheckpointPath != "" {
		clean, err := lock.ValidateManagedPath(s.appRoot, spec.CheckpointPath, true)
		if err != nil {
			return ActiveView{}, fmt.Errorf("invalid checkpoint_path: %w", err)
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
			jobDir = filepath.Dir(spec.ResumeFile)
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
	spec.StatusPath = statusPath
	if spec.StatusInterval == 0 {
		spec.StatusInterval = 2000
	}
	spec.ControlPath = controlPath

	argv, err := BuildSearchArgs(spec)
	if err != nil {
		return ActiveView{}, err
	}

	// On resume, preserve target metadata from the checkpoint folder's ui-job.json
	// so Monitor and History retain full pattern details without altering argv.
	if spec.ResumeFile != "" && len(spec.Targets) == 0 {
		if prev, ok := readUIJobSpec(filepath.Dir(spec.ResumeFile)); ok {
			if spec.Mode == "" {
				spec.Mode = prev.Mode
			}
			if spec.Form == "" {
				spec.Form = prev.Form
			}
			if spec.Net == "" {
				spec.Net = prev.Net
			}
			spec.Targets = prev.Targets
		}
	}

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

	j := &managedJob{
		jobID:          jobID,
		jobDir:         jobDir,
		launchID:       jobLaunchID,
		controlPath:    controlPath,
		statusPath:     statusPath,
		logPath:        logPath,
		phase:          "preparing",
		spec:           spec,
		argv:           argv,
		created:        float64(time.Now().UnixMilli()) / 1000.0,
		preExistingDir: preExistingDir,
	}

	// Step 1 (docs/ui.md 2.3): write preparing instance record before spawn (jobDir NOT created).
	s.mu.Lock()
	if s.closed {
		s.starting = false
		clearStarting = false
		s.mu.Unlock()
		_ = logFile.Close()
		return ActiveView{}, errors.New("supervisor is shutting down")
	}
	s.active = j
	s.starting = false
	clearStarting = false
	s.persistInstanceLocked()
	s.mu.Unlock()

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
		s.persistInstanceLocked()
		v := s.snapshotLocked()
		s.lastView = v
		s.mu.Unlock()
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
	j.phase = "spawned"
	s.persistInstanceLocked()
	v := s.snapshotLocked()
	s.mu.Unlock()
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
	if s.active == j {
		j.exited = true
		j.exitCode = &code
		j.phase = "exited"
		// Read final status.json ONLY if it belongs to this PID (and run if known).
		if j.statusPath != "" && j.pid > 0 {
			if st, serr := ReadStatusFile(j.statusPath); serr == nil {
				if st.PID == j.pid && (j.run == "" || st.Run == j.run) {
					j.lastStatus = st
				}
			}
		}
		if j.hardKilling {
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
		s.persistInstanceLocked()
		v := s.snapshotLocked()
		s.lastView = v
		s.mu.Unlock()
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
	canWriteCtrl := j.controlPath != "" && dirExists(j.jobDir) && (!j.preExistingDir || j.confirmedOwnDir)
	if canWriteCtrl {
		if err := lock.WriteFileAtomic(j.controlPath, []byte("stop\n"), false); err != nil {
			j.earlyStop = true
		}
	} else {
		// Step 0: job folder not ready yet; keep in memory and write once folder is owned by C.
		j.earlyStop = true
	}
	s.persistInstanceLocked()
	v := s.snapshotLocked()
	// Add to WaitGroup while holding s.mu and after checking !s.closed (eliminates Shutdown race).
	s.wg.Add(1)
	s.mu.Unlock()
	s.broadcast(v)

	go s.escalateStop(j)
	return v, nil
}

func (s *Supervisor) escalateStop(j *managedJob) {
	defer s.wg.Done()
	s.mu.Lock()
	stopWait := s.stopWait
	termWait := s.termWait
	s.mu.Unlock()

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
		if j.earlyStop && j.controlPath != "" && dirExists(j.jobDir) && (!j.preExistingDir || j.confirmedOwnDir) {
			if err := lock.WriteFileAtomic(j.controlPath, []byte("stop\n"), false); err == nil {
				j.earlyStop = false
			}
		}
		adopted := j.adopted
		pid := j.pid
		tok := j.procStart
		s.mu.Unlock()

		// For spawned jobs, waitChild is the sole exit observer (so exit code 0 is never lost).
		if adopted && pid > 0 && tok != "" {
			alive, _, err := lock.VerifyProcess(pid, tok)
			if err == nil && !alive {
				s.markAdoptedExited(j)
				return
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
	// Mark hardKilling BEFORE TerminateVerified so waitChild never races to process_gone.
	s.mu.Lock()
	if s.active != j || j.exited {
		s.mu.Unlock()
		return
	}
	j.hardKilling = true
	s.mu.Unlock()

	if err := lock.TerminateVerified(pid, tok); err != nil {
		s.mu.Lock()
		if s.active == j {
			j.hardKilling = false
		}
		s.mu.Unlock()
		if errors.Is(err, lock.ErrIdentityMismatch) {
			s.setOverlay(j, "", "cannot_safely_stop", "cannot safely stop: PID identity mismatch")
			return
		}
		s.setOverlay(j, "", "cannot_safely_stop", "cannot safely stop: "+err.Error())
		return
	}

	const hardKillMsg = "process was forcefully terminated; work since the last checkpoint may be lost (resume is still possible)"
	if !adopted {
		// Record UI-only hard_kill overlay (never edit status.json); waitChild finalizes exited=true.
		s.setOverlay(j, "failed", "hard_kill", hardKillMsg)
		return
	}

	// For adopted jobs, wait briefly for OS death and finalize exited=true + claim release.
	killWait := time.Now().Add(2 * time.Second)
	for time.Now().Before(killWait) {
		alive, _, err := lock.VerifyProcess(pid, tok)
		if err == nil && !alive {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	s.mu.Lock()
	if s.active == j {
		j.exited = true
		j.phase = "exited"
		j.overlayState = "failed"
		j.overlayReason = "hard_kill"
		j.overlayMessage = hardKillMsg
		if j.claim != nil {
			_ = j.claim.Release()
			j.claim = nil
		}
		s.persistInstanceLocked()
		v := s.snapshotLocked()
		s.lastView = v
		s.mu.Unlock()
		s.broadcast(v)
		return
	}
	s.mu.Unlock()
}

func (s *Supervisor) setOverlay(j *managedJob, state, reason, msg string) {
	s.mu.Lock()
	if s.active == j {
		if state != "" {
			j.overlayState = state
		}
		j.overlayReason = reason
		j.overlayMessage = msg
		s.persistInstanceLocked()
		v := s.snapshotLocked()
		s.lastView = v
		s.mu.Unlock()
		s.broadcast(v)
		return
	}
	s.mu.Unlock()
}

func (s *Supervisor) markAdoptedExited(j *managedJob) {
	s.mu.Lock()
	if s.active == j && !j.exited {
		j.exited = true
		j.phase = "exited"
		if j.statusPath != "" && j.pid > 0 {
			if st, err := ReadStatusFile(j.statusPath); err == nil {
				if st.PID == j.pid && (j.run == "" || st.Run == j.run) {
					j.lastStatus = st
				}
			}
		}
		if j.hardKilling {
			j.overlayState = "failed"
			j.overlayReason = "hard_kill"
			j.overlayMessage = "process was forcefully terminated; work since the last checkpoint may be lost (resume is still possible)"
		} else if j.lastStatus == nil || !j.lastStatus.IsTerminal() {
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
		s.persistInstanceLocked()
		v := s.snapshotLocked()
		s.lastView = v
		s.mu.Unlock()
		s.broadcast(v)
		return
	}
	s.mu.Unlock()
}

type adoptCandidate struct {
	jobID       string
	jobDir      string
	launchID    string
	controlPath string
	statusPath  string
	logPath     string
	pid         int
	procStart   string
	run         string
}

// Adopt scans existing instance records and run.lock snapshots on startup,
// verifying OS pid + proc_start (and run when available) before adopting a live job.
// Prefers claiming unclaimed live orphaned jobs over read-only fallback.
func (s *Supervisor) Adopt() (bool, error) {
	seen := make(map[string]bool)
	var cands []adoptCandidate

	addCand := func(c adoptCandidate) {
		key := fmt.Sprintf("%s#%d", filepath.Clean(c.jobDir), c.pid)
		if seen[key] {
			return
		}
		seen[key] = true
		cands = append(cands, c)
	}

	// 1. Collect live verified candidates from persisted instance records first (has log_path & control_path).
	recs, _ := lock.LoadAllInstanceRecords(s.appRoot)
	for _, rec := range recs {
		if rec.LaunchID == s.launchID {
			continue
		}
		for _, jr := range rec.Jobs {
			if jr.PID <= 0 || jr.ProcStart == "" || jr.State == "exited" {
				continue
			}
			alive, verified, err := lock.VerifyProcess(jr.PID, jr.ProcStart)
			if err != nil || !alive || !verified {
				continue
			}
			addCand(adoptCandidate{
				jobID:       jr.JobID,
				jobDir:      jr.JobDir,
				launchID:    jr.LaunchID,
				controlPath: jr.ControlPath,
				statusPath:  jr.StatusPath,
				logPath:     jr.LogPath,
				pid:         jr.PID,
				procStart:   jr.ProcStart,
				run:         jr.Run,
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

	// Pass 1: prefer claiming an unclaimed live orphan job.
	for _, c := range cands {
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
				st = parsed
				if run == "" {
					run = parsed.Run
				}
			}
		}
	}

	var claim *lock.JobClaim
	readOnly := false
	if dirExists(c.jobDir) && lock.IsASCII(c.jobDir) {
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
	if prev, ok := readUIJobSpec(c.jobDir); ok {
		adoptedSpec = prev
	}
	j := &managedJob{
		jobID:           c.jobID,
		jobDir:          c.jobDir,
		launchID:        c.launchID,
		controlPath:     c.controlPath,
		statusPath:      c.statusPath,
		logPath:         c.logPath,
		pid:             c.pid,
		procStart:       c.procStart,
		run:             run,
		phase:           "running",
		spec:            adoptedSpec,
		adopted:         true,
		readOnly:        readOnly,
		confirmedOwnDir: true,
		claim:           claim,
		uiJobWritten:    true,
		lastStatus:      st,
		created:         float64(time.Now().UnixMilli()) / 1000.0,
	}
	s.mu.Lock()
	s.active = j
	s.persistInstanceLocked()
	v := s.snapshotLocked()
	s.mu.Unlock()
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
	s.mu.Lock()
	j := s.active
	if j == nil || j.exited || j.phase == "preparing" || j.pid <= 0 {
		s.mu.Unlock()
		return
	}
	jobDir := j.jobDir
	statusPath := j.statusPath
	controlPath := j.controlPath
	pid := j.pid
	procStart := j.procStart
	adopted := j.adopted
	earlyStop := j.earlyStop
	uiJobWritten := j.uiJobWritten
	hasClaim := j.claim != nil
	jRun := j.run
	preExisting := j.preExistingDir
	confirmedOwn := j.confirmedOwnDir
	s.mu.Unlock()

	changed := false

	// Step A: discover run.lock matching THIS pid (confirms C owns jobDir on resume too).
	if dirExists(jobDir) && (jRun == "" || !confirmedOwn) {
		if rl, err := ReadRunLock(filepath.Join(jobDir, "run.lock")); err == nil && rl.PID == pid {
			if procStart == "" || rl.ProcStart == procStart {
				jRun = rl.Run
				confirmedOwn = true
				s.mu.Lock()
				if s.active == j {
					j.run = rl.Run
					j.confirmedOwnDir = true
					if j.phase == "spawned" {
						j.phase = "running"
					}
					s.persistInstanceLocked()
					changed = true
				}
				s.mu.Unlock()
			}
		}
	}

	// Step B: read status.json ONLY if it matches THIS pid (and run if known).
	if statusPath != "" {
		if st, err := ReadStatusFile(statusPath); err == nil {
			if st.PID == pid && (jRun == "" || st.Run == jRun) {
				confirmedOwn = true
				s.mu.Lock()
				if s.active == j {
					j.confirmedOwnDir = true
					if j.run == "" && st.Run != "" {
						j.run = st.Run
						jRun = st.Run
					}
					if j.phase == "spawned" {
						j.phase = "running"
					}
					if j.lastStatus == nil || j.lastStatus.TS != st.TS || j.lastStatus.State != st.State || j.lastStatus.Phrases != st.Phrases {
						j.lastStatus = st
						changed = true
					}
					if changed {
						s.persistInstanceLocked()
					}
				}
				s.mu.Unlock()
			}
		}
	}

	// Step C: once C owns jobDir (new folder appeared OR resume run confirmed), write ui-job.json, claim, flush earlyStop.
	if dirExists(jobDir) && (!preExisting || confirmedOwn) {
		if !uiJobWritten {
			meta := UIJobMetadata{
				V:        1,
				JobID:    j.jobID,
				LaunchID: j.launchID,
				Created:  j.created,
				Spec:     j.spec,
				Argv:     j.argv,
			}
			if data, err := json.MarshalIndent(meta, "", "  "); err == nil {
				data = append(data, '\n')
				if err := lock.WriteFileAtomic(filepath.Join(jobDir, "ui-job.json"), data, true); err == nil {
					s.mu.Lock()
					if s.active == j {
						j.uiJobWritten = true
					}
					s.mu.Unlock()
				}
			}
		}
		if !hasClaim && !adopted {
			if c, err := lock.AcquireJobClaim(jobDir); err == nil {
				s.mu.Lock()
				if s.active == j && !j.exited {
					j.claim = c
				} else {
					_ = c.Release()
				}
				s.mu.Unlock()
			}
		}
		if earlyStop && controlPath != "" {
			if err := lock.WriteFileAtomic(controlPath, []byte("stop\n"), false); err == nil {
				s.mu.Lock()
				if s.active == j {
					j.earlyStop = false
				}
				s.mu.Unlock()
			}
		}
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

// TailLog returns up to maxLines trailing lines of the active job's log file (or given path).
func TailLog(path string, maxLines int) ([]string, error) {
	if path == "" {
		return nil, nil
	}
	if maxLines <= 0 {
		maxLines = 500
	}
	data, err := os.ReadFile(path)
	if err != nil {
		if os.IsNotExist(err) {
			return nil, nil
		}
		return nil, err
	}
	raw := strings.ReplaceAll(string(data), "\r\n", "\n")
	lines := strings.Split(strings.TrimRight(raw, "\n"), "\n")
	if len(lines) == 1 && lines[0] == "" {
		return nil, nil
	}
	if len(lines) > maxLines {
		lines = lines[len(lines)-maxLines:]
	}
	return lines, nil
}

func dirExists(p string) bool {
	if p == "" {
		return false
	}
	fi, err := os.Stat(p)
	return err == nil && fi.IsDir()
}

func readUIJobSpec(jobDir string) (SearchSpec, bool) {
	if jobDir == "" {
		return SearchSpec{}, false
	}
	raw, err := os.ReadFile(filepath.Join(jobDir, "ui-job.json"))
	if err != nil {
		return SearchSpec{}, false
	}
	var meta UIJobMetadata
	if err := json.Unmarshal(raw, &meta); err != nil {
		return SearchSpec{}, false
	}
	return meta.Spec, true
}
