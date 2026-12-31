package httpapi

import (
	"encoding/json"
	"fmt"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"time"

	"gramvanity/ui/internal/lock"
)

// allowRateLimit enforces a sliding-window rate limit per named bucket (e.g. "reveal", "activate").
func (s *Server) allowRateLimit(bucket string, maxReq int, window time.Duration) bool {
	now := time.Now()
	cutoff := now.Add(-window)
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.rateHits == nil {
		s.rateHits = make(map[string][]time.Time)
	}
	prev := s.rateHits[bucket]
	kept := prev[:0]
	for _, ts := range prev {
		if ts.After(cutoff) {
			kept = append(kept, ts)
		}
	}
	if len(kept) >= maxReq {
		s.rateHits[bucket] = kept
		return false
	}
	kept = append(kept, now)
	s.rateHits[bucket] = kept
	return true
}

// handleReveal executes --reveal FILE INDEX --json on explicit user request.
// Security invariants (plan section 12):
//   - POST only, authenticated + Host + Origin + X-CSRF
//   - rate-limited (10/min)
//   - Cache-Control: no-store, Pragma: no-cache
//   - checkpoint path strictly contained inside <app_root>/data/jobs/ or <app_root>/results/
//   - never logs request/response body or phrase; never invokes --derive
func (s *Server) handleReveal(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Pragma", "no-cache")
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	if s.client == nil {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "search binary unavailable"})
		return
	}
	if !s.allowRateLimit("reveal", 10, time.Minute) {
		WriteJSON(w, http.StatusTooManyRequests, map[string]any{"error": "too many reveal requests; wait a moment"})
		return
	}
	var req struct {
		Checkpoint string `json:"checkpoint"`
		Index      string `json:"index"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16*1024))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON"})
		return
	}
	cp := strings.TrimSpace(req.Checkpoint)
	if cp == "" && s.supervisor != nil {
		v := s.supervisor.View()
		if v.Status != nil && v.Status.Checkpoint != "" {
			cp = v.Status.Checkpoint
		} else if v.JobDir != "" {
			cp = filepath.Join(v.JobDir, "job.checkpoint")
		}
	}
	cleanCP, err := lock.ValidateManagedPath(s.appRoot, cp, true)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid checkpoint path: " + err.Error()})
		return
	}
	fi, err := os.Stat(cleanCP)
	if err != nil || fi.IsDir() {
		WriteJSON(w, http.StatusNotFound, map[string]any{"error": "checkpoint file not found"})
		return
	}
	idx := strings.TrimSpace(req.Index)
	if idx == "" {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "index is required"})
		return
	}
	resp, err := s.client.Reveal(r.Context(), cleanCP, idx)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	WriteJSON(w, http.StatusOK, resp)
}

// openOSFolder launches the OS file manager on dir (best effort) and reaps the process.
func openOSFolder(dir string) error {
	var cmd *exec.Cmd
	switch runtime.GOOS {
	case "windows":
		cmd = exec.Command("explorer.exe", dir)
	case "darwin":
		cmd = exec.Command("open", dir)
	default:
		cmd = exec.Command("xdg-open", dir)
	}
	if err := cmd.Start(); err != nil {
		return err
	}
	go func() { _ = cmd.Wait() }()
	return nil
}

// handleOpenFolder opens an existing directory (or a file's parent directory) strictly
// inside <app_root>/data/jobs/ or <app_root>/results/.
func (s *Server) handleOpenFolder(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	if !s.allowRateLimit("open-folder", 5, 10*time.Second) {
		WriteJSON(w, http.StatusTooManyRequests, map[string]any{"error": "too many open-folder requests; wait a moment"})
		return
	}
	var req struct {
		Path string `json:"path"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16*1024))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON"})
		return
	}
	clean, err := lock.ValidateManagedPath(s.appRoot, strings.TrimSpace(req.Path), true)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	fi, err := os.Stat(clean)
	if err != nil {
		WriteJSON(w, http.StatusNotFound, map[string]any{"error": "path not found"})
		return
	}
	dir := clean
	if !fi.IsDir() {
		dir = filepath.Dir(clean)
	}
	if _, err := lock.ValidateManagedPath(s.appRoot, dir, true); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	if err := openOSFolder(dir); err != nil {
		WriteJSON(w, http.StatusInternalServerError, map[string]any{"error": fmt.Sprintf("open folder: %v", err)})
		return
	}
	WriteJSON(w, http.StatusOK, map[string]any{"ok": true, "dir": dir})
}
