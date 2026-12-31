package httpapi

import (
	"encoding/json"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"

	"gramvanity/ui/internal/activate"
	"gramvanity/ui/internal/lock"
	"gramvanity/ui/internal/qr"
)

// handleQR generates a 256x256 PNG QR code strictly for a TON address or ton://transfer/ URI.
// Never accepts seed phrases (plan section 12).
func (s *Server) handleQR(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	text := strings.TrimSpace(r.URL.Query().Get("text"))
	pngBytes, err := qr.EncodePNG(text, 256)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	w.Header().Set("Content-Type", "image/png")
	w.WriteHeader(http.StatusOK)
	_, _ = w.Write(pngBytes)
}

// handleActivate reveals a tg-wallet hit phrase in Go memory and pipes it strictly via stdin
// into verify-go/w5addr activate --phrase - --check|--send. Never returns or logs the phrase.
func (s *Server) handleActivate(w http.ResponseWriter, r *http.Request) {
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
	if !s.allowRateLimit("activate", 10, time.Minute) {
		WriteJSON(w, http.StatusTooManyRequests, map[string]any{"error": "too many activation requests; wait a moment"})
		return
	}
	var req activate.Request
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
	req.Checkpoint = cleanCP
	req.Index = strings.TrimSpace(req.Index)
	if req.Index == "" {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "index is required"})
		return
	}

	verifierBin := s.verifierBinPath()
	if vfi, verr := os.Stat(verifierBin); verr != nil || vfi.IsDir() {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "w5addr verifier binary not found"})
		return
	}

	s.mu.Lock()
	if s.activateRunning {
		s.mu.Unlock()
		WriteJSON(w, http.StatusConflict, map[string]any{"error": "an activation request is already running"})
		return
	}
	s.activateRunning = true
	s.mu.Unlock()
	defer func() {
		s.mu.Lock()
		s.activateRunning = false
		s.mu.Unlock()
	}()

	res, err := activate.Run(r.Context(), s.client, verifierBin, req)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	WriteJSON(w, http.StatusOK, res)
}
