package httpapi

import (
	"encoding/json"
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"time"

	"gramvanity/ui/internal/config"
	"gramvanity/ui/internal/jobs"
	"gramvanity/ui/internal/lock"
	"gramvanity/ui/internal/search"
)

// normalizeEngineLang maps any valid UI localization code to a language accepted by
// opencl/gramvanity (--lang en|ru), while passing through unknown codes untouched so
// BuildSearchArgs still rejects invalid values.
func normalizeEngineLang(lang string) string {
	if lang == "" || lang == "en" || lang == "ru" {
		return lang
	}
	if config.IsValidUILang(lang) {
		return "en"
	}
	return lang
}

// handleCheckpointInfo runs --checkpoint-info FILE --json for a checkpoint strictly inside data/jobs/ or results/.
func (s *Server) handleCheckpointInfo(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	if s.client == nil {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "search binary unavailable"})
		return
	}
	rawPath := strings.TrimSpace(r.URL.Query().Get("path"))
	clean, err := lock.ValidateManagedPath(s.appRoot, rawPath, true)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid checkpoint path: " + err.Error()})
		return
	}
	fi, err := os.Stat(clean)
	if err != nil || fi.IsDir() {
		WriteJSON(w, http.StatusNotFound, map[string]any{"error": "checkpoint file not found"})
		return
	}
	info, err := s.client.CheckpointInfo(r.Context(), clean)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	WriteJSON(w, http.StatusOK, info)
}

// handleResume starts a resumed search from an existing checkpoint strictly inside data/jobs/ or results/.
// Never passes patterns, targets, mode, form, or net — the checkpoint owns them (plan PR 5).
func (s *Server) handleResume(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	var req struct {
		Checkpoint  string `json:"checkpoint"`
		Tries       uint64 `json:"tries"`
		StopAfter   uint64 `json:"stop_after"`
		ResumeCount uint64 `json:"resume_count"`
		Power       int    `json:"power"`
		Priority    string `json:"priority,omitempty"`
		Threads     int    `json:"threads"`
		Device      int    `json:"device"`
		Devices     []int  `json:"devices,omitempty"`
		CPUThreads  int    `json:"cpu_threads,omitempty"`
		Backend     string `json:"backend,omitempty"`
		Verify      *bool  `json:"verify"`
		Lang        string `json:"lang"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 64*1024))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	cleanCP, err := lock.ValidateManagedPath(s.appRoot, strings.TrimSpace(req.Checkpoint), true)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid checkpoint path: " + err.Error()})
		return
	}
	if _, err := lock.ValidateManagedPath(s.appRoot, filepath.Dir(cleanCP), true); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "checkpoint must reside inside a job subdirectory: " + err.Error()})
		return
	}
	fi, err := os.Stat(cleanCP)
	if err != nil || fi.IsDir() {
		WriteJSON(w, http.StatusNotFound, map[string]any{"error": "checkpoint file not found"})
		return
	}
	power := req.Power
	if power == 0 {
		power = 65
	}
	verify := true
	if req.Verify != nil {
		verify = *req.Verify
	}
	priority := strings.TrimSpace(req.Priority)
	if priority != "" && !search.IsValidPriority(priority) {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "priority must be below, normal, above, or high"})
		return
	}
	spec := search.SearchSpec{
		ResumeFile:  cleanCP,
		OutDir:      filepath.Dir(cleanCP),
		Tries:       req.Tries,
		StopAfter:   req.StopAfter,
		ResumeCount: req.ResumeCount,
		Power:       power,
		Priority:    priority,
		Threads:     req.Threads,
		Device:      req.Device,
		Devices:     req.Devices,
		CPUThreads:  req.CPUThreads,
		Backend:     req.Backend,
		Verify:      verify,
		Lang:        normalizeEngineLang(req.Lang),
	}
	if err := s.validateSelectedDevicesBackend(r, spec.Devices, spec.Device, spec.Backend); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	v, err := s.supervisor.Start(spec)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error(), "view": v})
		return
	}
	WriteJSON(w, http.StatusOK, v)
}

// handleMerge merges one or more checkpoints into a brand-new folder under <app_root>/data/jobs/
// after checking mode/form/net compatibility. Never overwrites existing files.
func (s *Server) handleMerge(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	if s.client == nil {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "search binary unavailable"})
		return
	}
	var req struct {
		Inputs []string `json:"inputs"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 64*1024))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	if len(req.Inputs) == 0 || len(req.Inputs) > 64 {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "merge requires between 1 and 64 input checkpoints"})
		return
	}

	cleanInputs := make([]string, 0, len(req.Inputs))
	sourceJobIDs := make([]string, 0, len(req.Inputs))
	var refMode, refForm, refNet string
	for i, raw := range req.Inputs {
		clean, err := lock.ValidateManagedPath(s.appRoot, strings.TrimSpace(raw), true)
		if err != nil {
			WriteJSON(w, http.StatusBadRequest, map[string]any{"error": fmt.Sprintf("input %d: %v", i+1, err)})
			return
		}
		fi, err := os.Stat(clean)
		if err != nil {
			WriteJSON(w, http.StatusNotFound, map[string]any{"error": fmt.Sprintf("input %d not found: %s", i+1, clean)})
			return
		}
		cpPath := clean
		if fi.IsDir() {
			cpPath = filepath.Join(clean, "job.checkpoint")
			cpPath, err = lock.ValidateManagedPath(s.appRoot, cpPath, true)
			if err != nil {
				WriteJSON(w, http.StatusBadRequest, map[string]any{"error": fmt.Sprintf("input %d: %v", i+1, err)})
				return
			}
			if cfi, cerr := os.Stat(cpPath); cerr != nil || cfi.IsDir() {
				WriteJSON(w, http.StatusNotFound, map[string]any{"error": fmt.Sprintf("input %d has no job.checkpoint", i+1)})
				return
			}
		}
		info, err := s.client.CheckpointInfo(r.Context(), cpPath)
		if err != nil {
			WriteJSON(w, http.StatusBadRequest, map[string]any{"error": fmt.Sprintf("input %d checkpoint-info: %v", i+1, err)})
			return
		}
		if i == 0 {
			refMode, refForm, refNet = info.Mode, info.Form, info.Net
		} else if info.Mode != refMode || info.Form != refForm || info.Net != refNet {
			WriteJSON(w, http.StatusBadRequest, map[string]any{
				"error": fmt.Sprintf("incompatible checkpoints: %s/%s/%s vs %s/%s/%s",
					refMode, refForm, refNet, info.Mode, info.Form, info.Net),
			})
			return
		}
		cleanInputs = append(cleanInputs, cpPath)
		sourceJobIDs = append(sourceJobIDs, filepath.Base(filepath.Dir(cpPath)))
	}

	rnd, err := lock.GenerateHexToken(2)
	if err != nil {
		WriteJSON(w, http.StatusInternalServerError, map[string]any{"error": err.Error()})
		return
	}
	tsUTC := time.Now().UTC().Format("20060102-150405")
	jobID := "job-merged-" + tsUTC + "-" + rnd
	outDir := filepath.Join(s.appRoot, "data", "jobs", jobID)
	if _, err := os.Stat(outDir); err == nil {
		WriteJSON(w, http.StatusConflict, map[string]any{"error": "target merge directory already exists"})
		return
	}

	out, err := s.client.MergeCheckpoints(r.Context(), cleanInputs, outDir)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}

	// Persist ui-job.json immediately so History displays full targets, mode/form/net,
	// merged status, and combined phrase count even before the first Resume.
	mergedCP := filepath.Join(outDir, "job.checkpoint")
	mergedMeta := search.UIJobMetadata{
		V:          1,
		JobID:      jobID,
		Created:    float64(time.Now().UnixMilli()) / 1000.0,
		Merged:     true,
		MergedFrom: sourceJobIDs,
		Spec: search.SearchSpec{
			Mode: refMode,
			Form: refForm,
			Net:  refNet,
		},
	}
	if mergedInfo, cerr := s.client.CheckpointInfo(r.Context(), mergedCP); cerr == nil && mergedInfo != nil {
		mergedMeta.Spec = search.SearchSpecFromCheckpointInfo(mergedInfo)
		mergedMeta.MergedDone = mergedInfo.Done
		if n, perr := strconv.Atoi(strings.TrimSpace(mergedInfo.UniqueHits)); perr == nil && n > 0 {
			mergedMeta.MergedHits = n
		}
	}
	if data, merr := json.MarshalIndent(mergedMeta, "", "  "); merr == nil {
		data = append(data, '\n')
		_ = lock.WriteFileAtomic(filepath.Join(outDir, "ui-job.json"), data, true)
	}

	WriteJSON(w, http.StatusOK, map[string]any{
		"ok":              true,
		"job_id":          jobID,
		"job_dir":         outDir,
		"checkpoint_path": mergedCP,
		"output":          out,
	})
}

// handleDeleteJob removes a non-running job directory strictly inside data/jobs/ or results/.
func (s *Server) handleDeleteJob(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	var req struct {
		Dir string `json:"dir"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16*1024))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	clean, err := lock.ValidateManagedPath(s.appRoot, strings.TrimSpace(req.Dir), true)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	if s.supervisor != nil {
		v := s.supervisor.View()
		if v.Active && v.JobDir != "" {
			if activeClean, aerr := lock.ValidateManagedPath(s.appRoot, v.JobDir, true); aerr == nil {
				same := activeClean == clean
				if runtime.GOOS == "windows" {
					same = strings.EqualFold(activeClean, clean)
				}
				if same {
					WriteJSON(w, http.StatusConflict, map[string]any{"error": "cannot delete active running job; stop it first"})
					return
				}
			}
		}
	}
	if err := jobs.DeleteJob(s.appRoot, clean); err != nil {
		WriteJSON(w, http.StatusConflict, map[string]any{"error": err.Error()})
		return
	}
	WriteJSON(w, http.StatusOK, map[string]any{"ok": true, "deleted": clean})
}
