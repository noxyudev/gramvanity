package httpapi

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"path/filepath"
	"runtime"
	"time"

	"gramvanity/ui/internal/config"
	"gramvanity/ui/internal/diag"
	"gramvanity/ui/internal/search"
)

func (s *Server) verifierBinPath() string {
	name := "w5addr"
	if runtime.GOOS == "windows" {
		name += ".exe"
	}
	return filepath.Join(s.appRoot, "verify-go", name)
}

// handleDoctor runs environment diagnostics and returns the redacted DoctorReport JSON
// (POST because it probes writability of config/, data/, logs/ and spawns subprocesses).
func (s *Server) handleDoctor(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	s.mu.Lock()
	if s.doctorRunning {
		s.mu.Unlock()
		WriteJSON(w, http.StatusConflict, map[string]any{"error": "system check is already running"})
		return
	}
	s.doctorRunning = true
	s.mu.Unlock()
	defer func() {
		s.mu.Lock()
		s.doctorRunning = false
		s.mu.Unlock()
	}()
	searchBin := ""
	if s.client != nil {
		searchBin = s.client.BinPath
	}
	rep := diag.RunDoctor(r.Context(), s.appRoot, searchBin, s.verifierBinPath(), s.version)
	WriteJSON(w, http.StatusOK, rep)
}

// handleSelftest runs CPU-only --selftest-det and returns its output plus an explicit note
// that GPU execution is only verified by bench or search (plan PR 6).
func (s *Server) handleSelftest(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	if s.client == nil {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "search binary unavailable"})
		return
	}
	s.mu.Lock()
	if s.selftestRunning {
		s.mu.Unlock()
		WriteJSON(w, http.StatusConflict, map[string]any{"error": "a self-test is already running"})
		return
	}
	s.selftestRunning = true
	s.mu.Unlock()
	defer func() {
		s.mu.Lock()
		s.selftestRunning = false
		s.mu.Unlock()
	}()
	out, err := s.client.SelftestDet(r.Context())
	ok := err == nil
	errMsg := ""
	if err != nil {
		errMsg = err.Error()
	}
	WriteJSON(w, http.StatusOK, map[string]any{
		"ok":       ok,
		"output":   out,
		"error":    errMsg,
		"gpu_note": "CPU-only deterministic self-test; the GPU path is verified only by benchmark or search.",
	})
}

// handleBench runs --bench N (without --status or --control), parses the measured rate,
// and upserts a benchmark profile into settings.json (plan PR 6 & section 10.4).
func (s *Server) handleBench(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	if s.client == nil {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "search binary unavailable"})
		return
	}

	var req struct {
		Mode    string `json:"mode"`
		Form    string `json:"form"`
		Net     string `json:"net"`
		Seconds int    `json:"seconds"`
		Power   int    `json:"power"`
		Threads int    `json:"threads"`
		Device  int    `json:"device"`
		Backend string `json:"backend"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16*1024))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	if req.Mode == "" {
		req.Mode = "tg-wallet"
	}
	if req.Form == "" {
		req.Form = "uq"
	}
	if req.Net == "" {
		req.Net = "mainnet"
	}
	if req.Seconds == 0 {
		req.Seconds = 30
	}
	if req.Seconds < 5 || req.Seconds > 600 {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "bench seconds must be between 5 and 600"})
		return
	}
	if req.Power == 0 {
		req.Power = 65
	}
	if req.Power < 1 || req.Power > 100 {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "power must be between 1 and 100"})
		return
	}
	if req.Threads < 0 || req.Threads > 1024 || req.Device < 0 || req.Device > 64 {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "threads or device out of range"})
		return
	}
	if req.Backend != "" && !search.IsValidBackend(req.Backend) {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": fmt.Sprintf("invalid backend: %q", req.Backend)})
		return
	}
	if err := s.validateSelectedDevicesBackend(r, nil, req.Device, req.Backend); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}

	if s.supervisor != nil && s.supervisor.View().Active {
		WriteJSON(w, http.StatusConflict, map[string]any{"error": "cannot run benchmark while a search is active; stop it first"})
		return
	}

	s.mu.Lock()
	if s.benchRunning {
		s.mu.Unlock()
		WriteJSON(w, http.StatusConflict, map[string]any{"error": "a benchmark is already running"})
		return
	}
	s.benchRunning = true
	s.mu.Unlock()
	defer func() {
		s.mu.Lock()
		s.benchRunning = false
		s.mu.Unlock()
	}()

	ctx, cancel := context.WithTimeout(r.Context(), time.Duration(req.Seconds+60)*time.Second)
	defer cancel()
	out, err := s.client.RunBenchWithBackend(ctx, req.Mode, req.Form, req.Net, req.Seconds, req.Power, req.Threads, req.Device, req.Backend)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{
			"ok":     false,
			"error":  err.Error(),
			"output": out,
		})
		return
	}

	rate, hasRate := diag.ParseBenchRate(out)
	var savedProfile *config.BenchProfile
	if hasRate && s.store != nil {
		var devList []search.DeviceInfo
		if devs, derr := s.getDevicesCached(r, false); derr == nil && devs != nil {
			devList = devs.Devices
		}
		gpuName, openclVer, driverVer, effBackend, resolvedDev := resolveBenchProfileDevice(devList, req.Device, req.Backend, out)
		if prof, perr := s.store.UpsertBenchProfile(config.BenchProfile{
			GPU:     gpuName,
			Backend: effBackend,
			OpenCL:  openclVer,
			Driver:  driverVer,
			Mode:    req.Mode,
			Form:    req.Form,
			Power:   req.Power,
			Threads: req.Threads,
			Device:  resolvedDev,
			Verify:  true,
			Rate:    rate,
			Source:  "bench",
		}); perr == nil {
			savedProfile = &prof
		}
	}

	WriteJSON(w, http.StatusOK, map[string]any{
		"ok":       true,
		"rate":     rate,
		"has_rate": hasRate,
		"profile":  savedProfile,
		"output":   out,
	})
}
