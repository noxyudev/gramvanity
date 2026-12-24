package search

import (
	"encoding/json"
	"fmt"

	"gramvanity/ui/internal/lock"
)

// StatusTarget is one entry of status.json targets[].
type StatusTarget struct {
	ID          string   `json:"id"`
	Label       string   `json:"label"`
	Hits        int      `json:"hits"`
	Count       *string  `json:"count"`
	Done        bool     `json:"done"`
	Expected    *float64 `json:"expected"`
	Probability float64  `json:"probability"`
}

// StatusHit is one entry of status.json recent_hits[].
// Never contains a phrase or search key.
type StatusHit struct {
	Index              string   `json:"index"`
	UQ                 string   `json:"uq"`
	EQ                 string   `json:"eq"`
	Targets            []string `json:"targets"`
	Verified           bool     `json:"verified"`
	Saved              bool     `json:"saved"`
	File               *string  `json:"file"`
	Files              []string `json:"files"`
	FilesTruncated     bool     `json:"files_truncated"`
	FilesPathTruncated bool     `json:"files_path_truncated"`
	TS                 string   `json:"ts"`
}

// Status is the tolerant decoder for C's status.json v1 contract (docs/ui.md section 3).
// Unknown fields are ignored by encoding/json so additive v1 fields remain forward-compatible.
type Status struct {
	V                int            `json:"v"`
	TS               float64        `json:"ts"`
	Run              string         `json:"run"`
	PID              int            `json:"pid"`
	State            string         `json:"state"`
	Reason           *string        `json:"reason"`
	Message          string         `json:"message"`
	JobDir           string         `json:"job_dir"`
	Mode             string         `json:"mode"`
	Form             string         `json:"form"`
	Net              string         `json:"net"`
	Power            int            `json:"power"`
	Threads          int            `json:"threads"`
	Device           int            `json:"device"`
	GPU              string         `json:"gpu"`
	OpenCL           string         `json:"opencl"`
	Verify           bool           `json:"verify"`
	Phrases          string         `json:"phrases"`
	Rate             float64        `json:"rate"`
	Hits             int            `json:"hits"`
	Verified         int            `json:"verified"`
	Skipped          int            `json:"skipped"`
	Index            string         `json:"index"`
	Confirmed        string         `json:"confirmed"`
	Start            string         `json:"start"`
	End              *string        `json:"end"`
	Pct              *float64       `json:"pct"`
	Checkpoint       string         `json:"checkpoint"`
	CheckpointAgeS   *float64       `json:"checkpoint_age_s"`
	ExpectedPhrases  *float64       `json:"expected_phrases"`
	Chance           *float64       `json:"chance"`
	Targets          []StatusTarget `json:"targets"`
	TargetsTruncated bool           `json:"targets_truncated"`
	RecentHits       []StatusHit    `json:"recent_hits"`
}

// IsTerminal reports whether st.State is one of stopped, completed, failed.
func (st *Status) IsTerminal() bool {
	if st == nil {
		return false
	}
	return st.State == "stopped" || st.State == "completed" || st.State == "failed"
}

// ParseStatus decodes a status.json payload, tolerating unknown fields.
func ParseStatus(data []byte) (*Status, error) {
	var st Status
	if err := json.Unmarshal(data, &st); err != nil {
		return nil, err
	}
	if st.V < 1 || st.State == "" {
		return nil, fmt.Errorf("invalid status payload: v=%d state=%q", st.V, st.State)
	}
	return &st, nil
}

// ReadStatusFile reads and decodes status.json from disk without blocking atomic replacement.
func ReadStatusFile(path string) (*Status, error) {
	b, err := lock.ReadFileShared(path)
	if err != nil {
		return nil, err
	}
	return ParseStatus(b)
}

// RunLock is the diagnostic <job>/run.lock snapshot written by C (docs/ui.md section 2).
type RunLock struct {
	V         int     `json:"v"`
	PID       int     `json:"pid"`
	ProcStart string  `json:"proc_start"`
	Run       string  `json:"run"`
	Started   float64 `json:"started"`
	Mode      string  `json:"mode"`
	Form      string  `json:"form"`
	Net       string  `json:"net"`
	Device    int     `json:"device"`
	DeviceKey string  `json:"device_key"`
	GPU       string  `json:"gpu"`
	JobDir    string  `json:"job_dir"`
	Control   *string `json:"control"`
}

// ReadRunLock reads and decodes <job>/run.lock without blocking atomic replacement.
func ReadRunLock(path string) (*RunLock, error) {
	b, err := lock.ReadFileShared(path)
	if err != nil {
		return nil, err
	}
	var rl RunLock
	if err := json.Unmarshal(b, &rl); err != nil {
		return nil, err
	}
	if rl.V < 1 || rl.PID <= 0 {
		return nil, fmt.Errorf("invalid run.lock: v=%d pid=%d", rl.V, rl.PID)
	}
	return &rl, nil
}

// PatternInfoTarget is one target entry returned by --pattern-info.
type PatternInfoTarget struct {
	ID          string   `json:"id"`
	Label       string   `json:"label"`
	Prefix      []string `json:"prefix"`
	Suffix      []string `json:"suffix"`
	IgnoreCase  bool     `json:"ignore_case"`
	Match       string   `json:"match"`
	Possible    bool     `json:"possible"`
	Probability float64  `json:"probability"`
	Expected    *float64 `json:"expected"`
}

// PatternInfoResponse is the JSON response from --pattern-info.
type PatternInfoResponse struct {
	OK               bool                `json:"ok"`
	V                int                 `json:"v"`
	Mode             string              `json:"mode"`
	Form             string              `json:"form"`
	Net              string              `json:"net"`
	Targets          []PatternInfoTarget `json:"targets"`
	CombinedExpected *float64            `json:"combined_expected"`
}

// DeviceInfo is one entry returned by --list-devices --json.
type DeviceInfo struct {
	Index        int    `json:"index"`
	Name         string `json:"name"`
	Version      string `json:"version"`
	ComputeUnits uint32 `json:"compute_units"`
	DeviceKey    string `json:"device_key"`
	LockFile     string `json:"lock_file"`
}

// DevicesResponse is the JSON response from --list-devices --json.
type DevicesResponse struct {
	V       int          `json:"v"`
	Devices []DeviceInfo `json:"devices"`
}

// CheckpointPattern is one pattern entry in --checkpoint-info --json.
type CheckpointPattern struct {
	Pattern string  `json:"pattern"`
	Hits    *string `json:"hits"`
}

// CheckpointTargetInfo is one target entry in --checkpoint-info --json.
type CheckpointTargetInfo struct {
	ID          string              `json:"id"`
	Label       string              `json:"label"`
	Count       *string             `json:"count"`
	Hits        string              `json:"hits"`
	Out         *string             `json:"out"`
	IgnoreCase  bool                `json:"ignore_case"`
	Match       string              `json:"match"`
	AllPatterns bool                `json:"all_patterns"`
	Prefix      []CheckpointPattern `json:"prefix"`
	Suffix      []CheckpointPattern `json:"suffix"`
}

// CheckpointInfoResponse is the JSON response from --checkpoint-info FILE --json.
type CheckpointInfoResponse struct {
	V          int                    `json:"v"`
	Mode       string                 `json:"mode"`
	Form       string                 `json:"form"`
	Net        string                 `json:"net"`
	JobDir     *string                `json:"job_dir"`
	Start      string                 `json:"start"`
	Next       string                 `json:"next"`
	S1Next     string                 `json:"s1_next"`
	End        *string                `json:"end"`
	Done       string                 `json:"done"`
	UniqueHits string                 `json:"unique_hits"`
	Verified   string                 `json:"verified"`
	Targets    []CheckpointTargetInfo `json:"targets"`
}

// RevealResponse is the JSON response from --reveal FILE INDEX --json.
// Phrase is SECRET and must never be logged or persisted by the UI.
type RevealResponse struct {
	V      int     `json:"v"`
	Mode   string  `json:"mode"`
	Index  string  `json:"index"`
	Phrase string  `json:"phrase"`
	Pub    string  `json:"pub"`
	SPub   *string `json:"spub"`
	UQ     string  `json:"uq"`
	EQ     string  `json:"eq"`
	Net    string  `json:"net"`
}
