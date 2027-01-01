package search

import (
	"encoding/json"
	"fmt"
	"strconv"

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
	MatchedForm        string   `json:"matched_form,omitempty"`
	Targets            []string `json:"targets"`
	Verified           bool     `json:"verified"`
	Saved              bool     `json:"saved"`
	File               *string  `json:"file"`
	Files              []string `json:"files"`
	FilesTruncated     bool     `json:"files_truncated"`
	FilesPathTruncated bool     `json:"files_path_truncated"`
	TS                 string   `json:"ts"`
}

// StatusDevice is one entry of status.json devices[] (additive multi-device telemetry).
// Never contains a phrase or search key.
type StatusDevice struct {
	Index     int     `json:"index"`
	DeviceKey string  `json:"device_key"`
	Type      string  `json:"type"`
	Backend   string  `json:"backend"`
	Name      string  `json:"name"`
	Runtime   string  `json:"runtime"`
	Power     int     `json:"power"`
	Rate      float64 `json:"rate"`
	Phrases   string  `json:"phrases"`
	BatchN    uint32  `json:"batch_n"`
	State     string  `json:"state"`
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
	Priority         string         `json:"priority,omitempty"`
	Threads          int            `json:"threads"`
	Device           int            `json:"device"`
	GPU              string         `json:"gpu"`
	OpenCL           string         `json:"opencl"`
	Backend          string         `json:"backend,omitempty"`
	Devices          []StatusDevice `json:"devices,omitempty"`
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
	TargetsGen       uint64         `json:"targets_gen,omitempty"`
	ReloadSeq        uint64         `json:"reload_seq,omitempty"`
	ReloadError      string         `json:"reload_error,omitempty"`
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

// RunLockDevice is one entry of <job>/run.lock devices[] (additive multi-device metadata).
type RunLockDevice struct {
	Index     int    `json:"index"`
	DeviceKey string `json:"device_key"`
	Type      string `json:"type"`
	Backend   string `json:"backend"`
	Name      string `json:"name"`
	Runtime   string `json:"runtime"`
}

// RunLock is the diagnostic <job>/run.lock snapshot written by C (docs/ui.md section 2).
type RunLock struct {
	V         int             `json:"v"`
	PID       int             `json:"pid"`
	ProcStart string          `json:"proc_start"`
	Run       string          `json:"run"`
	Started   float64         `json:"started"`
	Mode      string          `json:"mode"`
	Form      string          `json:"form"`
	Net       string          `json:"net"`
	Device    int             `json:"device"`
	DeviceKey string          `json:"device_key"`
	GPU       string          `json:"gpu"`
	Backend   string          `json:"backend,omitempty"`
	Runtime   string          `json:"runtime,omitempty"`
	Devices   []RunLockDevice `json:"devices,omitempty"`
	JobDir    string          `json:"job_dir"`
	Control   *string         `json:"control"`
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
	Exclude     []string `json:"exclude,omitempty"`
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

// ProbeStatus summarizes an isolated backend probe in --list-devices --json.
type ProbeStatus struct {
	Available   bool   `json:"available"`
	Crashed     bool   `json:"crashed"`
	Error       string `json:"error,omitempty"`
	DeviceCount int    `json:"device_count"`
}

// DeviceInfo is one entry returned by --list-devices --json.
type DeviceInfo struct {
	Index            int      `json:"index"`
	Name             string   `json:"name"`
	Version          string   `json:"version"`
	DriverVer        string   `json:"driver_ver,omitempty"`
	ComputeUnits     uint32   `json:"compute_units"`
	DeviceKey        string   `json:"device_key"`
	LockFile         string   `json:"lock_file"`
	Type             string   `json:"type,omitempty"`
	Backend          string   `json:"backend,omitempty"`
	Backends         []string `json:"backends,omitempty"`
	VendorID         uint32   `json:"vendor_id,omitempty"`
	GlobalMem        uint64   `json:"global_mem,omitempty"`
	RecommendedScore int      `json:"recommended_score,omitempty"`
	Warning          string   `json:"warning,omitempty"`
}

// DevicesResponse is the JSON response from --list-devices --json.
type DevicesResponse struct {
	V       int                    `json:"v"`
	Devices []DeviceInfo           `json:"devices"`
	Probes  map[string]ProbeStatus `json:"probes,omitempty"`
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
	Exclude     []string            `json:"exclude,omitempty"`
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

// SearchSpecFromCheckpointInfo reconstructs a UI SearchSpec (mode, form, net, targets)
// from --checkpoint-info JSON output so merged and CLI checkpoints retain full metadata.
func SearchSpecFromCheckpointInfo(info *CheckpointInfoResponse) SearchSpec {
	if info == nil {
		return SearchSpec{}
	}
	spec := SearchSpec{
		Mode: info.Mode,
		Form: info.Form,
		Net:  info.Net,
	}
	if len(info.Targets) > 0 {
		spec.Targets = make([]TargetSpec, 0, len(info.Targets))
		for _, t := range info.Targets {
			ts := TargetSpec{
				Label:       t.Label,
				IgnoreCase:  t.IgnoreCase,
				Match:       t.Match,
				AllPatterns: t.AllPatterns,
			}
			if ts.Label == "" {
				ts.Label = t.ID
			}
			if t.Count == nil {
				ts.Unlimited = true
			} else if n, err := strconv.ParseUint(*t.Count, 10, 64); err == nil {
				ts.Count = n
			}
			for _, p := range t.Prefix {
				if p.Pattern != "" {
					ts.Prefixes = append(ts.Prefixes, p.Pattern)
				}
			}
			for _, s := range t.Suffix {
				if s.Pattern != "" {
					ts.Suffixes = append(ts.Suffixes, s.Pattern)
				}
			}
			for _, ex := range t.Exclude {
				if ex != "" {
					ts.Excludes = append(ts.Excludes, ex)
				}
			}
			spec.Targets = append(spec.Targets, ts)
		}
	}
	return spec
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

// ProbeEnvCPU summarizes CPU threads and SIMD capability from --probe-env --json.
type ProbeEnvCPU struct {
	Cores    int    `json:"cores"`
	BestSIMD string `json:"best_simd"`
	SIMDMask uint32 `json:"simd_mask"`
}

// ProbeEnvPCIGPU is one PCI display adapter detected directly via OS APIs.
type ProbeEnvPCIGPU struct {
	VendorID     uint32 `json:"vendor_id"`
	DeviceID     uint32 `json:"device_id"`
	Vendor       string `json:"vendor"`
	Name         string `json:"name"`
	Slot         string `json:"slot"`
	BasicAdapter bool   `json:"basic_adapter"`
}

// ProbeEnvW5Addr reports verifier binary presence.
type ProbeEnvW5Addr struct {
	OK   bool   `json:"ok"`
	Path string `json:"path"`
}

// ProbeEnvPackages lists distro-specific user-space package hints for one missing dep.
type ProbeEnvPackages struct {
	Apt    string `json:"apt"`
	Dnf    string `json:"dnf"`
	Pacman string `json:"pacman"`
	Zypper string `json:"zypper"`
}

// ProbeEnvMissingDep is one structured recommendation from --probe-env --json.
type ProbeEnvMissingDep struct {
	Code     string           `json:"code"`
	Severity string           `json:"severity"`
	Packages ProbeEnvPackages `json:"packages"`
	URL      string           `json:"url"`
	Command  string           `json:"command"`
	Summary  string           `json:"summary"`
}

// ProbeEnvResponse is the redacted JSON response from --probe-env --json.
type ProbeEnvResponse struct {
	V                   int                    `json:"v"`
	OS                  string                 `json:"os"`
	CPU                 ProbeEnvCPU            `json:"cpu"`
	PCIGPUs             []ProbeEnvPCIGPU       `json:"pci_gpus"`
	ICDCount            int                    `json:"icd_count"`
	DRIPermissionDenied bool                   `json:"dri_permission_denied"`
	W5Addr              ProbeEnvW5Addr         `json:"w5addr"`
	Probes              map[string]ProbeStatus `json:"probes"`
	DeviceCount         int                    `json:"device_count"`
	Devices             []DeviceInfo           `json:"devices,omitempty"`
	MissingDeps         []ProbeEnvMissingDep   `json:"missing_deps"`
}
