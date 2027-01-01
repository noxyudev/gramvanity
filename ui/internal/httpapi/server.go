// Package httpapi serves the local loopback Control Center HTTP & SSE API.
// Security invariants (docs/ui.md section 6):
//   - bind 127.0.0.1 only (ephemeral port by default)
//   - single-use 32-byte CSPRNG bootstrap token in ?t= (TTL 60s) -> 302 clean URL + separate session cookie
//   - HttpOnly; SameSite=Strict; Path=/ session cookie; constant-time comparison; no token persisted on disk
//   - strict Host and Origin validation (anti-DNS-rebinding, anti-CSRF)
//   - CSP default-src 'self', Referrer-Policy: no-referrer, Cache-Control: no-store on API responses
package httpapi

import (
	"crypto/rand"
	"crypto/subtle"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"io/fs"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"gramvanity/ui/internal/config"
	"gramvanity/ui/internal/diag"
	"gramvanity/ui/internal/jobs"
	"gramvanity/ui/internal/lock"
	"gramvanity/ui/internal/search"
)

const (
	sessionCookiePrefix = "gv_session_"
	csrfHeaderName      = "X-CSRF"
)

// ExtraRoutesFunc lets higher-level PR 3-7 packages attach additional authenticated API routes.
type ExtraRoutesFunc func(mux *http.ServeMux, guard func(http.HandlerFunc) http.HandlerFunc)

type bootstrapEntry struct {
	exp time.Time
	seq uint64
}

// Server is the loopback HTTP+SSE server for one sidecar instance.
type Server struct {
	appRoot    string
	supervisor *search.Supervisor
	client     *search.Client
	store      *config.Store
	webFS      fs.FS
	version    string

	mu              sync.Mutex
	initialBootTok  string
	bootstrapTTL    time.Duration
	bootstrapSeq    uint64
	bootstrapTokens map[string]bootstrapEntry // bounded in-memory single-use tokens (never written to disk)
	sessionToken    string
	csrfToken       string
	port            int
	devCache        *search.DevicesResponse
	devCacheAt      time.Time
	rateHits        map[string][]time.Time
	benchRunning    bool
	doctorRunning   bool
	selftestRunning bool
	activateRunning bool
	sseClients      atomic.Int32

	listener net.Listener
	httpSrv  *http.Server
	mux      *http.ServeMux
}

// Config configures a new loopback Server.
type Config struct {
	AppRoot      string
	Supervisor   *search.Supervisor
	Client       *search.Client
	ConfigStore  *config.Store
	WebFS        fs.FS
	Version      string
	Port         int // 0 = ephemeral
	BootstrapTTL time.Duration
	ExtraRoutes  ExtraRoutesFunc
}

func randomToken32() (string, error) {
	var b [32]byte
	if _, err := rand.Read(b[:]); err != nil {
		return "", err
	}
	return base64.RawURLEncoding.EncodeToString(b[:]), nil
}

// New creates and binds the loopback listener on 127.0.0.1:<port>.
func New(cfg Config) (*Server, error) {
	boot, err := randomToken32()
	if err != nil {
		return nil, fmt.Errorf("bootstrap token: %w", err)
	}
	sess, err := randomToken32()
	if err != nil {
		return nil, fmt.Errorf("session token: %w", err)
	}
	csrf, err := randomToken32()
	if err != nil {
		return nil, fmt.Errorf("csrf token: %w", err)
	}
	ttl := cfg.BootstrapTTL
	if ttl <= 0 {
		ttl = 60 * time.Second
	}
	addr := fmt.Sprintf("127.0.0.1:%d", cfg.Port)
	ln, err := net.Listen("tcp", addr)
	if err != nil {
		return nil, fmt.Errorf("listen %s: %w", addr, err)
	}
	tcpAddr := ln.Addr().(*net.TCPAddr)

	store := cfg.ConfigStore
	if store == nil && cfg.AppRoot != "" {
		store = config.NewStore(cfg.AppRoot)
	}
	s := &Server{
		appRoot:         cfg.AppRoot,
		supervisor:      cfg.Supervisor,
		client:          cfg.Client,
		store:           store,
		webFS:           cfg.WebFS,
		version:         cfg.Version,
		initialBootTok:  boot,
		bootstrapTTL:    ttl,
		bootstrapSeq:    1,
		bootstrapTokens: map[string]bootstrapEntry{boot: {exp: time.Now().Add(ttl), seq: 1}},
		sessionToken:    sess,
		csrfToken:       csrf,
		port:            tcpAddr.Port,
		listener:        ln,
		mux:             http.NewServeMux(),
	}
	s.registerRoutes(cfg.ExtraRoutes)
	s.httpSrv = &http.Server{
		Handler:           s.wrapGlobalSecurity(s.mux),
		ReadHeaderTimeout: 10 * time.Second,
		IdleTimeout:       60 * time.Second,
	}
	return s, nil
}

// Port returns the bound TCP port on 127.0.0.1.
func (s *Server) Port() int { return s.port }

// BootstrapURL returns the initial one-time URL with ?t=<bootstrap_token> (never write to disk).
func (s *Server) BootstrapURL() string {
	s.mu.Lock()
	defer s.mu.Unlock()
	return fmt.Sprintf("http://127.0.0.1:%d/?t=%s", s.port, s.initialBootTok)
}

// MintBootstrapURL generates a fresh single-use in-memory bootstrap URL (60s TTL) for
// trusted in-process callers such as the system tray "Open" action, so users are never
// locked out after closing/reopening their browser. Tokens are never persisted to disk.
func (s *Server) MintBootstrapURL() string {
	tok, err := randomToken32()
	if err != nil {
		return s.BaseURL()
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	now := time.Now()
	for k, e := range s.bootstrapTokens {
		if now.After(e.exp) {
			delete(s.bootstrapTokens, k)
		}
	}
	// Cap active unconsumed tokens at 8 (evict oldest by expiry, breaking ties by mint order).
	for len(s.bootstrapTokens) >= 8 {
		var oldestKey string
		var oldest bootstrapEntry
		for k, e := range s.bootstrapTokens {
			if oldestKey == "" || e.exp.Before(oldest.exp) || (e.exp.Equal(oldest.exp) && e.seq < oldest.seq) {
				oldestKey = k
				oldest = e
			}
		}
		if oldestKey != "" {
			delete(s.bootstrapTokens, oldestKey)
		} else {
			break
		}
	}
	s.bootstrapSeq++
	s.bootstrapTokens[tok] = bootstrapEntry{exp: now.Add(s.bootstrapTTL), seq: s.bootstrapSeq}
	return fmt.Sprintf("http://127.0.0.1:%d/?t=%s", s.port, tok)
}

// BaseURL returns the clean loopback URL without any token.
func (s *Server) BaseURL() string {
	return fmt.Sprintf("http://127.0.0.1:%d/", s.port)
}

// Serve runs the HTTP server until Shutdown is called.
func (s *Server) Serve() error {
	err := s.httpSrv.Serve(s.listener)
	if errors.Is(err, http.ErrServerClosed) {
		return nil
	}
	return err
}

// Close gracefully closes the server and its bound listener (even if Serve was not called).
func (s *Server) Close() error {
	err := s.httpSrv.Close()
	if s.listener != nil {
		if lerr := s.listener.Close(); lerr != nil && !errors.Is(lerr, net.ErrClosed) && err == nil {
			err = lerr
		}
	}
	return err
}

func (s *Server) sessionCookieName() string {
	return sessionCookiePrefix + strconv.Itoa(s.port)
}

func (s *Server) isAllowedHost(host string) bool {
	p := strconv.Itoa(s.port)
	return host == "127.0.0.1:"+p || host == "localhost:"+p
}

func (s *Server) isAllowedOrigin(origin string) bool {
	p := strconv.Itoa(s.port)
	return origin == "http://127.0.0.1:"+p || origin == "http://localhost:"+p
}

func (s *Server) hasValidSession(r *http.Request) bool {
	c, err := r.Cookie(s.sessionCookieName())
	if err != nil || c.Value == "" {
		return false
	}
	s.mu.Lock()
	want := s.sessionToken
	s.mu.Unlock()
	return subtle.ConstantTimeCompare([]byte(c.Value), []byte(want)) == 1
}

func (s *Server) hasValidCSRF(r *http.Request) bool {
	hdr := r.Header.Get(csrfHeaderName)
	if hdr == "" {
		return false
	}
	s.mu.Lock()
	want := s.csrfToken
	s.mu.Unlock()
	return subtle.ConstantTimeCompare([]byte(hdr), []byte(want)) == 1
}

func (s *Server) exchangeBootstrap(tok string) (string, bool) {
	if tok == "" {
		return "", false
	}
	now := time.Now()
	s.mu.Lock()
	defer s.mu.Unlock()
	matchedKey := ""
	for k, e := range s.bootstrapTokens {
		if now.After(e.exp) {
			delete(s.bootstrapTokens, k)
			continue
		}
		if subtle.ConstantTimeCompare([]byte(tok), []byte(k)) == 1 {
			matchedKey = k
		}
	}
	if matchedKey == "" {
		return "", false
	}
	delete(s.bootstrapTokens, matchedKey)
	return s.sessionToken, true
}

func (s *Server) wrapGlobalSecurity(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		// Anti-DNS-rebinding Host validation.
		if !s.isAllowedHost(r.Host) {
			http.Error(w, "forbidden host", http.StatusForbidden)
			return
		}
		// Security headers on every response.
		w.Header().Set("Content-Security-Policy", "default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'; connect-src 'self'; object-src 'none'; form-action 'self'; frame-ancestors 'none'; base-uri 'self'")
		w.Header().Set("X-Content-Type-Options", "nosniff")
		w.Header().Set("Referrer-Policy", "no-referrer")
		w.Header().Set("X-Frame-Options", "DENY")

		// Reject cross-origin requests (including cross-port GET fetch/EventSource) whenever Origin is present,
		// binding Origin strictly to the validated Host.
		origin := r.Header.Get("Origin")
		if origin != "" && (origin != "http://"+r.Host || !s.isAllowedOrigin(origin)) {
			http.Error(w, "forbidden origin", http.StatusForbidden)
			return
		}

		// Anti-CSRF Origin + X-CSRF validation on all state-changing methods.
		if r.Method != http.MethodGet && r.Method != http.MethodHead && r.Method != http.MethodOptions {
			if origin == "" {
				http.Error(w, "forbidden origin", http.StatusForbidden)
				return
			}
			if !s.hasValidCSRF(r) {
				http.Error(w, "forbidden csrf", http.StatusForbidden)
				return
			}
		}

		// Handle one-time bootstrap exchange on GET /?t=...
		if r.Method == http.MethodGet && r.URL.Path == "/" && r.URL.Query().Get("t") != "" {
			w.Header().Set("Cache-Control", "no-store")
			sess, ok := s.exchangeBootstrap(r.URL.Query().Get("t"))
			if !ok {
				http.Error(w, "invalid or expired bootstrap token", http.StatusUnauthorized)
				return
			}
			http.SetCookie(w, &http.Cookie{
				Name:     s.sessionCookieName(),
				Value:    sess,
				Path:     "/",
				HttpOnly: true,
				SameSite: http.SameSiteStrictMode,
			})
			http.Redirect(w, r, "/", http.StatusFound)
			return
		}

		next.ServeHTTP(w, r)
	})
}

func (s *Server) requireAuth(h http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Cache-Control", "no-store")
		if !s.hasValidSession(r) {
			WriteJSON(w, http.StatusUnauthorized, map[string]any{"error": "unauthorized"})
			return
		}
		h(w, r)
	}
}

func (s *Server) registerRoutes(extra ExtraRoutesFunc) {
	// Static assets from embedded FS (requires valid session cookie for index & app).
	fileServer := http.FileServer(http.FS(s.webFS))
	s.mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		if strings.HasPrefix(r.URL.Path, "/api/") {
			w.Header().Set("Cache-Control", "no-store")
			WriteJSON(w, http.StatusNotFound, map[string]any{"error": "not found"})
			return
		}
		if !s.hasValidSession(r) {
			w.Header().Set("Cache-Control", "no-store")
			http.Error(w, "unauthorized — open the one-time URL printed by gramvanity-ui", http.StatusUnauthorized)
			return
		}
		if r.URL.Path == "/" {
			w.Header().Set("Cache-Control", "no-store")
		}
		fileServer.ServeHTTP(w, r)
	})

	s.mux.HandleFunc("/api/v1/auth/csrf", s.requireAuth(s.handleAuthCSRF))
	s.mux.HandleFunc("/api/v1/health", s.requireAuth(s.handleHealth))
	s.mux.HandleFunc("/api/v1/status", s.requireAuth(s.handleStatus))
	s.mux.HandleFunc("/api/v1/events", s.requireAuth(s.handleSSE))
	s.mux.HandleFunc("/api/v1/search/start", s.requireAuth(s.handleStart))
	s.mux.HandleFunc("/api/v1/search/stop", s.requireAuth(s.handleStop))
	s.mux.HandleFunc("/api/v1/search/power", s.requireAuth(s.handleSetPower))
	s.mux.HandleFunc("/api/v1/search/priority", s.requireAuth(s.handleSetPriority))
	s.mux.HandleFunc("/api/v1/search/targets", s.requireAuth(s.handleReloadTargets))
	s.mux.HandleFunc("/api/v1/jobs", s.requireAuth(s.handleJobs))
	s.mux.HandleFunc("/api/v1/jobs/checkpoint-info", s.requireAuth(s.handleCheckpointInfo))
	s.mux.HandleFunc("/api/v1/jobs/resume", s.requireAuth(s.handleResume))
	s.mux.HandleFunc("/api/v1/jobs/merge", s.requireAuth(s.handleMerge))
	s.mux.HandleFunc("/api/v1/jobs/delete", s.requireAuth(s.handleDeleteJob))
	s.mux.HandleFunc("/api/v1/logs", s.requireAuth(s.handleLogs))
	s.mux.HandleFunc("/api/v1/devices", s.requireAuth(s.handleDevices))
	s.mux.HandleFunc("/api/v1/pattern-info", s.requireAuth(s.handlePatternInfo))
	s.mux.HandleFunc("/api/v1/settings", s.requireAuth(s.handleSettings))
	s.mux.HandleFunc("/api/v1/settings/profiles/delete", s.requireAuth(s.handleDeleteProfile))
	s.mux.HandleFunc("/api/v1/reveal", s.requireAuth(s.handleReveal))
	s.mux.HandleFunc("/api/v1/open-folder", s.requireAuth(s.handleOpenFolder))
	s.mux.HandleFunc("/api/v1/diagnostics/doctor", s.requireAuth(s.handleDoctor))
	s.mux.HandleFunc("/api/v1/diagnostics/selftest", s.requireAuth(s.handleSelftest))
	s.mux.HandleFunc("/api/v1/diagnostics/bench", s.requireAuth(s.handleBench))
	s.mux.HandleFunc("/api/v1/qr", s.requireAuth(s.handleQR))
	s.mux.HandleFunc("/api/v1/activate", s.requireAuth(s.handleActivate))

	if extra != nil {
		extra(s.mux, s.requireAuth)
	}
}

// WriteJSON encodes v as JSON with the given status code.
func WriteJSON(w http.ResponseWriter, code int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(code)
	_ = json.NewEncoder(w).Encode(v)
}

func (s *Server) handleAuthCSRF(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	s.mu.Lock()
	tok := s.csrfToken
	s.mu.Unlock()
	WriteJSON(w, http.StatusOK, map[string]any{"csrf": tok})
}

func (s *Server) handleHealth(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	WriteJSON(w, http.StatusOK, map[string]any{
		"ok":      true,
		"version": s.version,
		"port":    s.port,
	})
}

func (s *Server) handleStatus(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	WriteJSON(w, http.StatusOK, s.supervisor.View())
}

const maxSSEClients int32 = 32

func (s *Server) handleSSE(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	flusher, ok := w.(http.Flusher)
	if !ok {
		WriteJSON(w, http.StatusInternalServerError, map[string]any{"error": "streaming unsupported"})
		return
	}
	for {
		cur := s.sseClients.Load()
		if cur >= maxSSEClients {
			WriteJSON(w, http.StatusTooManyRequests, map[string]any{"error": "too many active event streams"})
			return
		}
		if s.sseClients.CompareAndSwap(cur, cur+1) {
			break
		}
	}
	defer s.sseClients.Add(-1)

	w.Header().Set("Content-Type", "text/event-stream")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Connection", "keep-alive")

	ch, unsub := s.supervisor.Subscribe()
	defer unsub()

	hb := time.NewTicker(15 * time.Second)
	defer hb.Stop()

	for {
		select {
		case <-r.Context().Done():
			return
		case v := <-ch:
			b, err := json.Marshal(v)
			if err == nil {
				if _, werr := fmt.Fprintf(w, "event: status\ndata: %s\n\n", b); werr != nil {
					return
				}
				flusher.Flush()
			}
		case <-hb.C:
			if _, werr := fmt.Fprint(w, ": heartbeat\n\n"); werr != nil {
				return
			}
			flusher.Flush()
		}
	}
}

func (s *Server) handleStart(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	var spec search.SearchSpec
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20))
	if err := dec.Decode(&spec); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	if spec.OutDir != "" || spec.CheckpointPath != "" || spec.ResumeFile != "" || spec.TargetsFilePath != "" {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "custom out_dir, checkpoint_path, resume_file, and targets_file_path are not allowed on /api/v1/search/start"})
		return
	}
	for i := range spec.Targets {
		if spec.Targets[i].OutDir != "" {
			WriteJSON(w, http.StatusBadRequest, map[string]any{"error": fmt.Sprintf("target %d custom out_dir is not allowed on /api/v1/search/start", i+1)})
			return
		}
	}
	for i := range spec.UITargets {
		if spec.UITargets[i].OutDir != "" {
			WriteJSON(w, http.StatusBadRequest, map[string]any{"error": fmt.Sprintf("ui_target %d custom out_dir is not allowed on /api/v1/search/start", i+1)})
			return
		}
	}
	if err := s.validateSelectedDevicesBackend(r, spec.Devices, spec.Device, spec.Backend); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	spec.Lang = normalizeEngineLang(spec.Lang)
	v, err := s.supervisor.Start(spec)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error(), "view": v})
		return
	}
	WriteJSON(w, http.StatusOK, v)
}

func (s *Server) handleStop(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	v, err := s.supervisor.Stop()
	if err != nil {
		WriteJSON(w, http.StatusConflict, map[string]any{"error": err.Error(), "view": v})
		return
	}
	WriteJSON(w, http.StatusOK, v)
}

func (s *Server) handleSetPower(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	var req struct {
		Power int `json:"power"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	v, err := s.supervisor.SetPower(req.Power)
	if err != nil {
		WriteJSON(w, http.StatusConflict, map[string]any{"error": err.Error(), "view": v})
		return
	}
	WriteJSON(w, http.StatusOK, v)
}

func (s *Server) handleSetPriority(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	var req struct {
		Priority string `json:"priority"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	if !search.IsValidPriority(req.Priority) {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": fmt.Sprintf("invalid priority: %q", req.Priority)})
		return
	}
	v, err := s.supervisor.SetPriority(req.Priority)
	if err != nil {
		WriteJSON(w, http.StatusConflict, map[string]any{"error": err.Error(), "view": v})
		return
	}
	WriteJSON(w, http.StatusOK, v)
}

func (s *Server) handleReloadTargets(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	var req struct {
		Targets   []search.TargetSpec `json:"targets"`
		UITargets []search.TargetSpec `json:"ui_targets,omitempty"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	for i := range req.Targets {
		if req.Targets[i].OutDir != "" {
			WriteJSON(w, http.StatusBadRequest, map[string]any{"error": fmt.Sprintf("target %d custom out_dir is not allowed on /api/v1/search/targets", i+1)})
			return
		}
	}
	for i := range req.UITargets {
		if req.UITargets[i].OutDir != "" {
			WriteJSON(w, http.StatusBadRequest, map[string]any{"error": fmt.Sprintf("ui_target %d custom out_dir is not allowed on /api/v1/search/targets", i+1)})
			return
		}
	}
	if _, err := search.FormatLiveTargets(req.Targets); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	v, seq, err := s.supervisor.ReloadTargets(req.Targets, req.UITargets)
	if err != nil {
		WriteJSON(w, http.StatusConflict, map[string]any{"error": err.Error(), "view": v})
		return
	}
	WriteJSON(w, http.StatusOK, map[string]any{"ok": true, "seq": seq, "view": v})
}

// HasActiveClients reports whether at least one browser SSE stream is currently connected.
func (s *Server) HasActiveClients() bool {
	return s.sseClients.Load() > 0
}

func (s *Server) handleJobs(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	list, err := jobs.Scan(s.appRoot)
	if err != nil {
		WriteJSON(w, http.StatusInternalServerError, map[string]any{"error": err.Error()})
		return
	}
	if list == nil {
		list = []jobs.Summary{}
	}
	WriteJSON(w, http.StatusOK, map[string]any{"jobs": list})
}

type logSessionInfo struct {
	Name    string `json:"name"`
	ModTime int64  `json:"mod_time"`
	Size    int64  `json:"size"`
	Active  bool   `json:"active"`
}

func (s *Server) listLogSessions(activeLogPath string) []logSessionInfo {
	out := []logSessionInfo{}
	if s.appRoot == "" {
		return out
	}
	logsDir := filepath.Join(s.appRoot, "logs")
	entries, err := os.ReadDir(logsDir)
	if err != nil {
		return out
	}
	activeBase := ""
	if activeLogPath != "" {
		activeBase = filepath.Base(activeLogPath)
	}
	for _, e := range entries {
		if e.IsDir() {
			continue
		}
		name := e.Name()
		if !strings.HasPrefix(name, "ui-") || !strings.HasSuffix(name, ".log") {
			continue
		}
		fi, err := e.Info()
		if err != nil {
			continue
		}
		out = append(out, logSessionInfo{
			Name:    name,
			ModTime: fi.ModTime().Unix(),
			Size:    fi.Size(),
			Active:  activeBase != "" && name == activeBase,
		})
	}
	sort.Slice(out, func(i, j int) bool {
		if out[i].Active != out[j].Active {
			return out[i].Active
		}
		if out[i].ModTime != out[j].ModTime {
			return out[i].ModTime > out[j].ModTime
		}
		return out[i].Name > out[j].Name
	})
	if len(out) > 40 {
		out = out[:40]
	}
	return out
}

func (s *Server) resolveLogSessionPath(name string) (string, int, error) {
	if s.appRoot == "" {
		return "", http.StatusNotFound, errors.New("logs directory unavailable")
	}
	if name == "" || !lock.IsASCII(name) || lock.HasControlASCII(name) ||
		strings.ContainsAny(name, `/\:`) || strings.Contains(name, "..") ||
		filepath.Base(name) != name || !strings.HasPrefix(name, "ui-") || !strings.HasSuffix(name, ".log") {
		return "", http.StatusBadRequest, errors.New("invalid log session file name")
	}
	logsDir, err := filepath.Abs(filepath.Join(s.appRoot, "logs"))
	if err != nil {
		return "", http.StatusBadRequest, err
	}
	if evalDir, err := filepath.EvalSymlinks(logsDir); err == nil {
		logsDir = evalDir
	}
	target := filepath.Join(logsDir, name)
	lfi, err := os.Lstat(target)
	if err != nil {
		return "", http.StatusNotFound, errors.New("log session not found")
	}
	if lfi.Mode()&os.ModeSymlink != 0 || !lfi.Mode().IsRegular() {
		return "", http.StatusBadRequest, errors.New("log session must be a regular file")
	}
	evalTarget, err := filepath.EvalSymlinks(target)
	if err != nil {
		return "", http.StatusBadRequest, err
	}
	rel, err := filepath.Rel(logsDir, evalTarget)
	if err != nil || rel == "." || strings.HasPrefix(rel, "..") || strings.ContainsAny(rel, `/\`) {
		return "", http.StatusBadRequest, errors.New("log path escapes logs directory")
	}
	return evalTarget, http.StatusOK, nil
}

func (s *Server) handleLogs(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	v := s.supervisor.View()
	activeLogPath := ""
	if v.Active {
		activeLogPath = v.LogPath
	}
	sessions := s.listLogSessions(activeLogPath)
	reqFile := strings.TrimSpace(r.URL.Query().Get("file"))

	targetPath := v.LogPath
	selectedFile := ""
	if reqFile != "" {
		resolved, code, err := s.resolveLogSessionPath(reqFile)
		if err != nil {
			WriteJSON(w, code, map[string]any{"error": err.Error()})
			return
		}
		targetPath = resolved
		selectedFile = reqFile
	} else if targetPath != "" {
		if fi, statErr := os.Stat(targetPath); statErr == nil && !fi.IsDir() {
			selectedFile = filepath.Base(targetPath)
		} else if len(sessions) > 0 {
			if resolved, _, err := s.resolveLogSessionPath(sessions[0].Name); err == nil {
				targetPath = resolved
				selectedFile = sessions[0].Name
			} else {
				targetPath = ""
			}
		} else {
			targetPath = ""
		}
	} else if len(sessions) > 0 {
		if resolved, _, err := s.resolveLogSessionPath(sessions[0].Name); err == nil {
			targetPath = resolved
			selectedFile = sessions[0].Name
		}
	}

	lines, err := search.TailLog(targetPath, 500)
	if err != nil {
		WriteJSON(w, http.StatusInternalServerError, map[string]any{"error": err.Error()})
		return
	}
	if lines == nil {
		lines = []string{}
	}
	WriteJSON(w, http.StatusOK, map[string]any{
		"log_path":      targetPath,
		"selected_file": selectedFile,
		"sessions":      sessions,
		"lines":         lines,
	})
}

func (s *Server) getDevicesCached(r *http.Request, forceRefresh bool) (*search.DevicesResponse, error) {
	if s.client == nil {
		return nil, errors.New("search binary unavailable")
	}
	if !forceRefresh {
		s.mu.Lock()
		if s.devCache != nil && time.Since(s.devCacheAt) < 10*time.Second {
			cp := *s.devCache
			s.mu.Unlock()
			return &cp, nil
		}
		s.mu.Unlock()
	}
	resp, err := s.client.ListDevices(r.Context())
	if err != nil {
		return nil, err
	}
	s.mu.Lock()
	s.devCache = resp
	s.devCacheAt = time.Now()
	s.mu.Unlock()
	return resp, nil
}

func (s *Server) handleDevices(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	if s.client == nil {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "search binary unavailable"})
		return
	}
	refresh := r.URL.Query().Get("refresh") == "1"
	resp, err := s.getDevicesCached(r, refresh)
	if err != nil {
		WriteJSON(w, http.StatusBadGateway, map[string]any{"error": err.Error()})
		return
	}
	WriteJSON(w, http.StatusOK, resp)
}

type patternEstimate struct {
	Quality         string               `json:"quality"` // exact | different_power | rough | unknown
	Rate            float64              `json:"rate,omitempty"`
	ExpectedSeconds *float64             `json:"expected_seconds,omitempty"`
	Profile         *config.BenchProfile `json:"profile,omitempty"`
}

// resolveDeviceForBackend finds the device metadata entry matching C's device/backend
// selection rules (including auto-remapping default device 0 to the first device supporting
// reqBackend when allowAutoRemap is true and reqBackend is an explicit backend).
// Returns the resolved device index and type alongside metadata.
func resolveDeviceForBackend(devs []search.DeviceInfo, reqDevice int, reqBackend string, allowAutoRemap bool) (name, version, driver, effBackend, devType string, resolvedIdx int) {
	be := strings.ToLower(strings.TrimSpace(reqBackend))
	effBackend = reqBackend
	resolvedIdx = reqDevice
	var matched *search.DeviceInfo
	if allowAutoRemap && reqDevice == 0 && be != "" && be != "auto" {
		for i := range devs {
			if deviceSupportsBackend(devs[i], be) {
				matched = &devs[i]
				break
			}
		}
		if matched == nil {
			return "", "", "", be, "", resolvedIdx
		}
	}
	if matched == nil {
		for i := range devs {
			if devs[i].Index == reqDevice {
				matched = &devs[i]
				break
			}
		}
	}
	if matched == nil {
		return "", "", "", effBackend, "", resolvedIdx
	}
	name = matched.Name
	devType = matched.Type
	resolvedIdx = matched.Index
	if be == "" || be == "auto" {
		effBackend = matched.Backend
	} else {
		effBackend = be
	}
	if strings.EqualFold(effBackend, matched.Backend) {
		version = matched.Version
		driver = matched.DriverVer
	}
	return name, version, driver, effBackend, devType, resolvedIdx
}

// deviceSupportsBackend reports whether d supports the lower-cased explicit backend be.
func deviceSupportsBackend(d search.DeviceInfo, be string) bool {
	if len(d.Backends) > 0 {
		for _, b := range d.Backends {
			if strings.EqualFold(b, be) {
				return true
			}
		}
		return false
	}
	if d.Backend != "" {
		return strings.EqualFold(d.Backend, be)
	}
	// Legacy OpenCL-only DeviceInfo omitting backend/backends defaults to "opencl" for non-CPU devices.
	if strings.EqualFold(d.Type, "cpu") {
		return be == "cpu"
	}
	return be == "opencl"
}

// validateDevicesBackend enforces the unified single- and multi-device backend contract
// (matching C device_select_default): every explicitly selected device must support an explicit
// backend (not empty/"auto"), while single-device default (len(selDevs)==0, reqDevice==0) matches
// C's auto-remap to the first available device supporting that backend.
func validateDevicesBackend(devs []search.DeviceInfo, selDevs []int, reqDevice int, reqBackend string) error {
	be := strings.ToLower(strings.TrimSpace(reqBackend))
	if be == "" || be == "auto" {
		return nil
	}
	if len(selDevs) == 0 {
		if reqDevice == 0 {
			for _, d := range devs {
				if deviceSupportsBackend(d, be) {
					return nil
				}
			}
			return fmt.Errorf("backend %q is not supported by any available device", be)
		}
		selDevs = []int{reqDevice}
	}
	for _, idx := range selDevs {
		var matched *search.DeviceInfo
		for i := range devs {
			if devs[i].Index == idx {
				matched = &devs[i]
				break
			}
		}
		if matched == nil {
			return fmt.Errorf("selected device %d was not found in available devices", idx)
		}
		if !deviceSupportsBackend(*matched, be) {
			if len(selDevs) > 1 {
				return fmt.Errorf("backend %q is not supported by device %d (%s); select auto backend for mixed devices",
					be, matched.Index, matched.Name)
			}
			return fmt.Errorf("backend %q is not supported by device %d (%s)", be, matched.Index, matched.Name)
		}
	}
	return nil
}

func (s *Server) validateSelectedDevicesBackend(r *http.Request, selDevs []int, reqDevice int, reqBackend string) error {
	be := strings.ToLower(strings.TrimSpace(reqBackend))
	if be == "" || be == "auto" || s.client == nil {
		return nil
	}
	resp, err := s.getDevicesCached(r, false)
	if err != nil || resp == nil {
		return nil
	}
	return validateDevicesBackend(resp.Devices, selDevs, reqDevice, be)
}

// resolveDeviceExact looks up a device strictly by its index (used in multi-device mode)
// and chooses reqBackend only when supported by that device, falling back to its primary backend.
func resolveDeviceExact(devs []search.DeviceInfo, devIdx int, reqBackend string) (name, version, driver, effBackend, devType string) {
	be := strings.ToLower(strings.TrimSpace(reqBackend))
	var matched *search.DeviceInfo
	for i := range devs {
		if devs[i].Index == devIdx {
			matched = &devs[i]
			break
		}
	}
	if matched == nil {
		return "", "", "", be, ""
	}
	name = matched.Name
	devType = matched.Type
	if be == "" || be == "auto" {
		effBackend = matched.Backend
	} else if deviceSupportsBackend(*matched, be) {
		effBackend = be
	} else {
		effBackend = matched.Backend
	}
	if strings.EqualFold(effBackend, matched.Backend) {
		version = matched.Version
		driver = matched.DriverVer
	}
	return name, version, driver, effBackend, devType
}

// resolveBenchProfileDevice determines the actual device/backend/runtime to attribute a
// benchmark profile to. It prefers the actual "Device <name> [<backend>, <runtime>]; self-test OK"
// line reported by C (so auto-fallback between backends or devices never poisons devs[0]'s
// profile), matching back to devs (preferring reqDevice on identical dual-GPU models) for
// resolved index and driver version; falls back to resolveDeviceForBackend if absent.
func resolveBenchProfileDevice(devs []search.DeviceInfo, reqDevice int, reqBackend, output string) (gpuName, openclVer, driverVer, effBackend string, resolvedDev int) {
	if actualName, actualBe, actualVer, ok := diag.ParseBenchDevice(output); ok {
		gpuName = actualName
		effBackend = actualBe
		openclVer = actualVer
		resolvedDev = reqDevice
		var matched *search.DeviceInfo
		// Prefer reqDevice when multiple identical GPUs share the same Name.
		for i := range devs {
			if devs[i].Index == reqDevice && strings.EqualFold(devs[i].Name, actualName) && deviceSupportsBackend(devs[i], actualBe) {
				matched = &devs[i]
				break
			}
		}
		if matched == nil {
			for i := range devs {
				if strings.EqualFold(devs[i].Name, actualName) && deviceSupportsBackend(devs[i], actualBe) {
					matched = &devs[i]
					break
				}
			}
		}
		if matched == nil {
			for i := range devs {
				if strings.EqualFold(devs[i].Name, actualName) {
					matched = &devs[i]
					break
				}
			}
		}
		if matched != nil {
			gpuName = matched.Name
			resolvedDev = matched.Index
			if strings.EqualFold(actualBe, matched.Backend) {
				if openclVer == "" {
					openclVer = matched.Version
				}
				driverVer = matched.DriverVer
			}
		}
		return gpuName, openclVer, driverVer, effBackend, resolvedDev
	}
	n, v, drv, eb, _, rIdx := resolveDeviceForBackend(devs, reqDevice, reqBackend, true)
	if n == "" {
		n = "Unknown GPU"
	}
	return n, v, drv, eb, rIdx
}

// handlePatternInfo continues below.
func (s *Server) handlePatternInfo(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	if s.client == nil {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "search binary unavailable"})
		return
	}
	var spec search.SearchSpec
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20))
	if err := dec.Decode(&spec); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	spec.Lang = normalizeEngineLang(spec.Lang)
	resp, err := s.client.PatternInfo(r.Context(), spec)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}

	est := patternEstimate{Quality: "unknown"}
	if s.store != nil {
		if settings, serr := s.store.LoadSettings(); serr == nil && len(settings.BenchProfiles) > 0 {
			var devList []search.DeviceInfo
			if devs, derr := s.getDevicesCached(r, false); derr == nil {
				devList = devs.Devices
			}
			selDevs := spec.Devices
			if len(selDevs) == 0 {
				selDevs = []int{spec.Device}
			}
			// Deduplicate device indices while preserving order.
			seen := make(map[int]bool, len(selDevs))
			uniqDevs := make([]int, 0, len(selDevs))
			for _, di := range selDevs {
				if !seen[di] {
					seen[di] = true
					uniqDevs = append(uniqDevs, di)
				}
			}
			var sumRate float64
			var matchedCount, exactCount, diffPowerCount int
			var firstProf *config.BenchProfile
			for _, devIdx := range uniqDevs {
				var gpuName, openclVer, driverVer, effBackend, devType string
				resolvedIdx := devIdx
				if len(uniqDevs) > 1 {
					gpuName, openclVer, driverVer, effBackend, devType = resolveDeviceExact(devList, devIdx, spec.Backend)
				} else {
					gpuName, openclVer, driverVer, effBackend, devType, resolvedIdx = resolveDeviceForBackend(devList, devIdx, spec.Backend, len(spec.Devices) == 0)
				}
				if gpuName == "" {
					continue
				}
				qThreads := spec.Threads
				if devType == "cpu" && spec.CPUThreads > 0 {
					qThreads = spec.CPUThreads
				}
				prof, qual := config.MatchBenchProfile(settings.BenchProfiles, config.BenchQuery{
					GPU:     gpuName,
					Backend: effBackend,
					OpenCL:  openclVer,
					Driver:  driverVer,
					Mode:    resp.Mode,
					Form:    resp.Form,
					Power:   spec.Power,
					Threads: qThreads,
					Device:  resolvedIdx,
					Verify:  spec.Verify,
				})
				if prof != nil && prof.Rate > 0 {
					matchedCount++
					sumRate += prof.Rate
					if firstProf == nil {
						firstProf = prof
					}
					if qual == "exact" {
						exactCount++
					} else if qual == "different_power" {
						diffPowerCount++
					}
				}
			}
			if matchedCount > 0 {
				switch {
				case len(uniqDevs) > 1 && matchedCount < len(uniqDevs):
					est.Quality = "partial"
				case exactCount == len(uniqDevs):
					est.Quality = "exact"
				case diffPowerCount == len(uniqDevs):
					est.Quality = "different_power"
				default:
					est.Quality = "rough"
				}
				est.Rate = sumRate
				est.Profile = firstProf
				if resp.CombinedExpected != nil && *resp.CombinedExpected > 0 {
					sec := *resp.CombinedExpected / sumRate
					est.ExpectedSeconds = &sec
				}
			}
		}
	}

	WriteJSON(w, http.StatusOK, map[string]any{
		"ok":                resp.OK,
		"v":                 resp.V,
		"mode":              resp.Mode,
		"form":              resp.Form,
		"net":               resp.Net,
		"targets":           resp.Targets,
		"combined_expected": resp.CombinedExpected,
		"estimate":          est,
	})
}

func (s *Server) handleSettings(w http.ResponseWriter, r *http.Request) {
	if s.store == nil {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "config store unavailable"})
		return
	}
	switch r.Method {
	case http.MethodGet:
		cfg, err := s.store.LoadSettings()
		if err != nil {
			WriteJSON(w, http.StatusInternalServerError, map[string]any{"error": err.Error()})
			return
		}
		WriteJSON(w, http.StatusOK, cfg)
	case http.MethodPut:
		incoming := config.DefaultSettings()
		dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20))
		if err := dec.Decode(&incoming); err != nil {
			WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
			return
		}
		saved, err := s.store.SaveSettings(incoming)
		if err != nil {
			WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
			return
		}
		WriteJSON(w, http.StatusOK, saved)
	default:
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
	}
}

func (s *Server) handleDeleteProfile(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	if s.store == nil {
		WriteJSON(w, http.StatusServiceUnavailable, map[string]any{"error": "config store unavailable"})
		return
	}
	var req struct {
		Key string `json:"key"`
	}
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 8192))
	if err := dec.Decode(&req); err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": "invalid JSON: " + err.Error()})
		return
	}
	saved, err := s.store.DeleteBenchProfile(req.Key)
	if err != nil {
		WriteJSON(w, http.StatusBadRequest, map[string]any{"error": err.Error()})
		return
	}
	WriteJSON(w, http.StatusOK, saved)
}
