package lock

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// OwnedJobRecord captures the sidecar's view of one spawned or adopted C search process.
// Never contains secrets, phrases, search keys, or UI tokens.
type OwnedJobRecord struct {
	JobID           string   `json:"job_id"`
	JobDir          string   `json:"job_dir"`
	LaunchID        string   `json:"launch_id"`
	ControlPath     string   `json:"control_path"`
	TargetsFilePath string   `json:"targets_file_path,omitempty"`
	StatusPath      string   `json:"status_path"`
	LogPath         string   `json:"log_path"`
	PID         int      `json:"pid"`
	ProcStart   string   `json:"proc_start"`
	Run         string   `json:"run"`
	State       string   `json:"state"` // preparing | spawned | running | stopping | exited | unknown
	Overlay     string   `json:"overlay,omitempty"`
	Argv        []string `json:"argv"`
	Created     float64  `json:"created"`
	ExitCode    *int     `json:"exit_code,omitempty"`
}

// InstanceRecord is stored at <app_root>/config/ui-run-<launch_id>.json (owner-only).
// It NEVER contains raw bootstrap or session tokens.
type InstanceRecord struct {
	V           int              `json:"v"`
	LaunchID    string           `json:"launch_id"`
	UIPID       int              `json:"ui_pid"`
	UIProcStart string           `json:"ui_proc_start"`
	Port        int              `json:"port"`
	Started     float64          `json:"started"`
	Jobs        []OwnedJobRecord `json:"jobs"`
}

// InstanceRecordPath returns <appRoot>/config/ui-run-<launchID>.json.
func InstanceRecordPath(appRoot, launchID string) string {
	return filepath.Join(appRoot, "config", "ui-run-"+launchID+".json")
}

// SaveInstanceRecord atomically persists rec to <appRoot>/config/ui-run-<launch_id>.json.
func SaveInstanceRecord(appRoot string, rec *InstanceRecord) error {
	if !IsASCII(appRoot) {
		return fmt.Errorf("non-ASCII application root: %s", appRoot)
	}
	if rec.V == 0 {
		rec.V = 1
	}
	if rec.Started == 0 {
		rec.Started = float64(time.Now().UnixMilli()) / 1000.0
	}
	data, err := json.MarshalIndent(rec, "", "  ")
	if err != nil {
		return err
	}
	data = append(data, '\n')
	return WriteFileAtomic(InstanceRecordPath(appRoot, rec.LaunchID), data, true)
}

// RemoveInstanceRecord deletes this sidecar's instance record on clean exit.
func RemoveInstanceRecord(appRoot, launchID string) error {
	p := InstanceRecordPath(appRoot, launchID)
	err := os.Remove(p)
	if os.IsNotExist(err) {
		return nil
	}
	return err
}

// LoadAllInstanceRecords reads all valid config/ui-run-*.json files (both live and stale).
func LoadAllInstanceRecords(appRoot string) ([]InstanceRecord, error) {
	dir := filepath.Join(appRoot, "config")
	entries, err := os.ReadDir(dir)
	if err != nil {
		if os.IsNotExist(err) {
			return nil, nil
		}
		return nil, err
	}
	var out []InstanceRecord
	for _, e := range entries {
		if e.IsDir() {
			continue
		}
		name := e.Name()
		if !strings.HasPrefix(name, "ui-run-") || !strings.HasSuffix(name, ".json") {
			continue
		}
		raw, err := ReadFileShared(filepath.Join(dir, name))
		if err != nil {
			continue
		}
		var rec InstanceRecord
		if err := json.Unmarshal(raw, &rec); err != nil {
			continue
		}
		if rec.LaunchID == "" || name != "ui-run-"+rec.LaunchID+".json" {
			continue
		}
		out = append(out, rec)
	}
	return out, nil
}

// ListLiveInstances returns only instance records whose UI process is verified alive
// via OS pid + proc_start.
func ListLiveInstances(appRoot string) ([]InstanceRecord, error) {
	all, err := LoadAllInstanceRecords(appRoot)
	if err != nil {
		return nil, err
	}
	var live []InstanceRecord
	for _, rec := range all {
		alive, verified, err := VerifyProcess(rec.UIPID, rec.UIProcStart)
		if err == nil && alive && verified {
			live = append(live, rec)
		}
	}
	return live, nil
}

// PruneStaleInstanceRecords removes old config/ui-run-*.json files (excluding excludeLaunchID)
// only when both the sidecar PID and every recorded job PID are verified dead (err == nil && !alive).
func PruneStaleInstanceRecords(appRoot, excludeLaunchID string) int {
	all, err := LoadAllInstanceRecords(appRoot)
	if err != nil {
		return 0
	}
	pruned := 0
	for _, rec := range all {
		if rec.LaunchID == "" || rec.LaunchID == excludeLaunchID {
			continue
		}
		if rec.UIPID > 0 && rec.UIProcStart != "" {
			alive, verified, verr := VerifyProcess(rec.UIPID, rec.UIProcStart)
			if verr != nil || (alive && verified) {
				continue
			}
		}
		anyLiveOrUnknown := false
		for _, jr := range rec.Jobs {
			if jr.PID > 0 && jr.ProcStart != "" && jr.State != "exited" {
				alive, verified, verr := VerifyProcess(jr.PID, jr.ProcStart)
				if verr != nil || (alive && verified) {
					anyLiveOrUnknown = true
					break
				}
			}
		}
		if anyLiveOrUnknown {
			continue
		}
		if err := RemoveInstanceRecord(appRoot, rec.LaunchID); err == nil {
			pruned++
		}
	}
	return pruned
}
