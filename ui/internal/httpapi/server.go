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
	"strconv"
	"strings"
	"sync"
	"time"

	"gramvanity/ui/internal/config"
	"gramvanity/ui/internal/jobs"
	"gramvanity/ui/internal/search"
)

const (
	sessionCookieName = "gv_session"
	csrfCookieName    = "gv_csrf"
	csrfHeaderName    = "X-CSRF"
)

// ExtraRoutesFunc lets higher-level PR 3-7 packages attach additional authenticated API routes.
type ExtraRoutesFunc func(mux *http.ServeMux, guard func(http.HandlerFunc) http.HandlerFunc)

// Server is the loopback HTTP+SSE server for one sidecar instance.
type Server struct {
	appRoot    string
	supervisor *search.Supervisor
	client     *search.Client
	store      *config.Store
	webFS      fs.FS
	version    string

	mu              sync.Mutex
	bootstrapToken  string
	bootstrapExpiry time.Time
	bootstrapUsed   bool
	sessionToken    string
	csrfToken       string
	port            int
	devCache        *search.DevicesResponse
	devCacheAt      time.Time
	rateHits        map[string][]time.Time
	benchRunning    bool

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
		bootstrapToken:  boot,
		bootstrapExpiry: time.Now().Add(ttl),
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

// BootstrapURL returns the one-time URL with ?t=<bootstrap_token> (never write to disk).
func (s *Server) BootstrapURL() string {
	s.mu.Lock()
	defer s.mu.Unlock()
	return fmt.Sprintf("http://127.0.0.1:%d/?t=%s", s.port, s.bootstrapToken)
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

// Close gracefully closes the server.
func (s *Server) Close() error {
	return s.httpSrv.Close()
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
	c, err := r.Cookie(sessionCookieName)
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
	c, err := r.Cookie(csrfCookieName)
	if err != nil || c.Value == "" || hdr == "" {
		return false
	}
	s.mu.Lock()
	want := s.csrfToken
	s.mu.Unlock()
	return subtle.ConstantTimeCompare([]byte(c.Value), []byte(want)) == 1 &&
		subtle.ConstantTimeCompare([]byte(hdr), []byte(want)) == 1
}

func (s *Server) exchangeBootstrap(tok string) (string, string, bool) {
	if tok == "" {
		return "", "", false
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.bootstrapUsed || time.Now().After(s.bootstrapExpiry) {
		return "", "", false
	}
	if subtle.ConstantTimeCompare([]byte(tok), []byte(s.bootstrapToken)) != 1 {
		return "", "", false
	}
	s.bootstrapUsed = true
	s.bootstrapToken = ""
	return s.sessionToken, s.csrfToken, true
}

func (s *Server) wrapGlobalSecurity(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		// Anti-DNS-rebinding Host validation.
		if !s.isAllowedHost(r.Host) {
			http.Error(w, "forbidden host", http.StatusForbidden)
			return
		}
		// Security headers on every response.
		w.Header().Set("Content-Security-Policy", "default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'self'")
		w.Header().Set("X-Content-Type-Options", "nosniff")
		w.Header().Set("Referrer-Policy", "no-referrer")
		w.Header().Set("X-Frame-Options", "DENY")

		// Anti-CSRF Origin + double-submit X-CSRF validation on all state-changing methods.
		if r.Method != http.MethodGet && r.Method != http.MethodHead && r.Method != http.MethodOptions {
			origin := r.Header.Get("Origin")
			if origin == "" || !s.isAllowedOrigin(origin) {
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
			sess, csrf, ok := s.exchangeBootstrap(r.URL.Query().Get("t"))
			if !ok {
				http.Error(w, "invalid or expired bootstrap token", http.StatusUnauthorized)
				return
			}
			http.SetCookie(w, &http.Cookie{
				Name:     sessionCookieName,
				Value:    sess,
				Path:     "/",
				HttpOnly: true,
				SameSite: http.SameSiteStrictMode,
			})
			http.SetCookie(w, &http.Cookie{
				Name:     csrfCookieName,
				Value:    csrf,
				Path:     "/",
				HttpOnly: false,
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

	s.mux.HandleFunc("/api/v1/health", s.requireAuth(s.handleHealth))
	s.mux.HandleFunc("/api/v1/status", s.requireAuth(s.handleStatus))
	s.mux.HandleFunc("/api/v1/events", s.requireAuth(s.handleSSE))
	s.mux.HandleFunc("/api/v1/search/start", s.requireAuth(s.handleStart))
	s.mux.HandleFunc("/api/v1/search/stop", s.requireAuth(s.handleStop))
	s.mux.HandleFunc("/api/v1/jobs", s.requireAuth(s.handleJobs))
	s.mux.HandleFunc("/api/v1/jobs/checkpoint-info", s.requireAuth(s.handleCheckpointInfo))
	s.mux.HandleFunc("/api/v1/jobs/resume", s.requireAuth(s.handleResume))
	s.mux.HandleFunc("/api/v1/jobs/merge", s.requireAuth(s.handleMerge))
	s.mux.HandleFunc("/api/v1/jobs/delete", s.requireAuth(s.handleDeleteJob))
	s.mux.HandleFunc("/api/v1/logs", s.requireAuth(s.handleLogs))
	s.mux.HandleFunc("/api/v1/devices", s.requireAuth(s.handleDevices))
	s.mux.HandleFunc("/api/v1/pattern-info", s.requireAuth(s.handlePatternInfo))
	s.mux.HandleFunc("/api/v1/settings", s.requireAuth(s.handleSettings))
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
	if err := s.validateMultiDeviceBackend(r, spec.Devices, spec.Backend); err != nil {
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

func (s *Server) handleLogs(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		WriteJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
		return
	}
	v := s.supervisor.View()
	lines, err := search.TailLog(v.LogPath, 500)
	if err != nil {
		WriteJSON(w, http.StatusInternalServerError, map[string]any{"error": err.Error()})
		return
	}
	if lines == nil {
		lines = []string{}
	}
	WriteJSON(w, http.StatusOK, map[string]any{"log_path": v.LogPath, "lines": lines})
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
// selection rules (including auto-remapping device 0 to Host CPU when backend == "cpu").
// Runtime version and driver version are only attached when effBackend matches the device's
// primary backend so a dual-backend GPU never attaches CUDA metadata to an OpenCL profile.
func resolveDeviceForBackend(devs []search.DeviceInfo, reqDevice int, reqBackend string) (name, version, driver, effBackend string) {
	effBackend = reqBackend
	var matched *search.DeviceInfo
	if reqBackend == "cpu" && reqDevice == 0 && len(devs) > 0 && devs[0].Type != "cpu" {
		for i := range devs {
			if devs[i].Type == "cpu" {
				matched = &devs[i]
				break
			}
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
		return "", "", "", effBackend
	}
	name = matched.Name
	if effBackend == "" || effBackend == "auto" {
		effBackend = matched.Backend
	}
	if effBackend == matched.Backend {
		version = matched.Version
		driver = matched.DriverVer
	}
	return name, version, driver, effBackend
}

// validateDevicesBackend enforces the unified multi-device contract (matching C main.c):
// when selecting >1 devices with an explicit backend (not empty / "auto"), every selected
// device must support that backend; heterogeneous selections (e.g. GPU + CPU) require "auto".
func validateDevicesBackend(devs []search.DeviceInfo, selDevs []int, reqBackend string) error {
	be := strings.ToLower(strings.TrimSpace(reqBackend))
	if len(selDevs) <= 1 || be == "" || be == "auto" {
		return nil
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
		supported := false
		if len(matched.Backends) > 0 {
			for _, b := range matched.Backends {
				if strings.EqualFold(b, be) {
					supported = true
					break
				}
			}
		} else if matched.Backend != "" && strings.EqualFold(matched.Backend, be) {
			supported = true
		}
		if !supported {
			return fmt.Errorf("backend %q is not supported by device %d (%s); select auto backend for mixed devices",
				be, matched.Index, matched.Name)
		}
	}
	return nil
}

func (s *Server) validateMultiDeviceBackend(r *http.Request, selDevs []int, reqBackend string) error {
	be := strings.ToLower(strings.TrimSpace(reqBackend))
	if len(selDevs) <= 1 || be == "" || be == "auto" || s.client == nil {
		return nil
	}
	resp, err := s.getDevicesCached(r, false)
	if err != nil || resp == nil {
		return nil
	}
	return validateDevicesBackend(resp.Devices, selDevs, be)
}

// resolveDeviceExact looks up a device strictly by its index (used in multi-device mode)
// and chooses reqBackend only when supported by that device, falling back to its primary backend.
func resolveDeviceExact(devs []search.DeviceInfo, devIdx int, reqBackend string) (name, version, driver, effBackend, devType string) {
	var matched *search.DeviceInfo
	for i := range devs {
		if devs[i].Index == devIdx {
			matched = &devs[i]
			break
		}
	}
	if matched == nil {
		return "", "", "", reqBackend, ""
	}
	name = matched.Name
	devType = matched.Type
	effBackend = reqBackend
	if effBackend == "" || effBackend == "auto" {
		effBackend = matched.Backend
	} else if len(matched.Backends) > 0 {
		ok := false
		for _, b := range matched.Backends {
			if b == effBackend {
				ok = true
				break
			}
		}
		if !ok {
			effBackend = matched.Backend
		}
	} else if matched.Backend != "" && effBackend != matched.Backend {
		effBackend = matched.Backend
	}
	if effBackend == matched.Backend {
		version = matched.Version
		driver = matched.DriverVer
	}
	return name, version, driver, effBackend, devType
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
				if len(uniqDevs) > 1 {
					gpuName, openclVer, driverVer, effBackend, devType = resolveDeviceExact(devList, devIdx, spec.Backend)
				} else {
					gpuName, openclVer, driverVer, effBackend = resolveDeviceForBackend(devList, devIdx, spec.Backend)
					for _, d := range devList {
						if d.Name == gpuName && d.Backend == effBackend {
							devType = d.Type
							break
						}
					}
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
					Device:  devIdx,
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
		var incoming config.Settings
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
