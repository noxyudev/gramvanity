package httpapi

import (
	"bytes"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"net/http/cookiejar"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"testing/fstest"
	"time"

	"gramvanity/ui/internal/config"
	"gramvanity/ui/internal/lock"
	"gramvanity/ui/internal/search"
)

func testBootstrapAuth(t *testing.T, srv *Server, jar *cookiejar.Jar) (*http.Client, string) {
	t.Helper()
	if jar == nil {
		jar, _ = cookiejar.New(nil)
	}
	noRedir := &http.Client{
		Jar: jar,
		CheckRedirect: func(*http.Request, []*http.Request) error {
			return http.ErrUseLastResponse
		},
	}
	rb, err := noRedir.Get(srv.BootstrapURL())
	if err != nil {
		t.Fatalf("bootstrap GET: %v", err)
	}
	_ = rb.Body.Close()
	if rb.StatusCode != http.StatusFound {
		t.Fatalf("bootstrap status=%d, want 302", rb.StatusCode)
	}
	cli := &http.Client{Jar: jar}
	rc, err := cli.Get(srv.BaseURL() + "api/v1/auth/csrf")
	if err != nil {
		t.Fatalf("GET /api/v1/auth/csrf: %v", err)
	}
	var out struct {
		CSRF string `json:"csrf"`
	}
	if err := json.NewDecoder(rc.Body).Decode(&out); err != nil {
		_ = rc.Body.Close()
		t.Fatalf("decode csrf: %v", err)
	}
	_ = rc.Body.Close()
	if rc.StatusCode != http.StatusOK || out.CSRF == "" {
		t.Fatalf("GET /api/v1/auth/csrf: status=%d csrf=%q", rc.StatusCode, out.CSRF)
	}
	return cli, out.CSRF
}

func TestBootstrapSingleUseHostOriginAndCSP(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	webFS := fstest.MapFS{
		"index.html": &fstest.MapFile{Data: []byte("<!doctype html><html><body>ok</body></html>")},
	}
	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		WebFS:      webFS,
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	bootURL := srv.BootstrapURL()
	baseURL := srv.BaseURL()

	// 1. Unauthenticated request must return 401.
	resp, err := http.Get(baseURL + "api/v1/status")
	if err != nil {
		t.Fatal(err)
	}
	_ = resp.Body.Close()
	if resp.StatusCode != http.StatusUnauthorized {
		t.Fatalf("unauthenticated /api/v1/status: got %d, want 401", resp.StatusCode)
	}

	// 2. Host header mismatch (DNS rebinding) must return 403.
	reqBadHost, _ := http.NewRequest(http.MethodGet, baseURL+"api/v1/status", nil)
	reqBadHost.Host = "evil.example:80"
	respBadHost, err := http.DefaultClient.Do(reqBadHost)
	if err != nil {
		t.Fatal(err)
	}
	_ = respBadHost.Body.Close()
	if respBadHost.StatusCode != http.StatusForbidden {
		t.Fatalf("bad Host header: got %d, want 403", respBadHost.StatusCode)
	}

	// 3. Exchange bootstrap token -> 302 to clean URL with HttpOnly SameSite=Strict session cookie.
	jar, _ := cookiejar.New(nil)
	noRedirect := &http.Client{
		Jar: jar,
		CheckRedirect: func(*http.Request, []*http.Request) error {
			return http.ErrUseLastResponse
		},
	}
	respBoot, err := noRedirect.Get(bootURL)
	if err != nil {
		t.Fatal(err)
	}
	_ = respBoot.Body.Close()
	if respBoot.StatusCode != http.StatusFound {
		t.Fatalf("bootstrap exchange: got %d, want 302", respBoot.StatusCode)
	}
	if loc := respBoot.Header.Get("Location"); loc != "/" {
		t.Fatalf("bootstrap redirect Location=%q, want /", loc)
	}
	if csp := respBoot.Header.Get("Content-Security-Policy"); !strings.Contains(csp, "default-src 'self'") ||
		!strings.Contains(csp, "object-src 'none'") || !strings.Contains(csp, "form-action 'self'") {
		t.Fatalf("missing strict CSP directives: %q", csp)
	}
	if rp := respBoot.Header.Get("Referrer-Policy"); rp != "no-referrer" {
		t.Fatalf("Referrer-Policy=%q, want no-referrer", rp)
	}
	var gotCookie *http.Cookie
	for _, c := range respBoot.Cookies() {
		if c.Name == srv.sessionCookieName() {
			gotCookie = c
		}
		if strings.Contains(c.Name, "csrf") {
			t.Fatalf("CSRF token must not be placed in a cookie: %+v", c)
		}
	}
	if gotCookie == nil || !gotCookie.HttpOnly || gotCookie.SameSite != http.SameSiteStrictMode {
		t.Fatalf("invalid session cookie: %+v", gotCookie)
	}

	// 4. Replaying the single-use bootstrap token must fail (401).
	respReplay, err := noRedirect.Get(bootURL)
	if err != nil {
		t.Fatal(err)
	}
	_ = respReplay.Body.Close()
	if respReplay.StatusCode != http.StatusUnauthorized {
		t.Fatalf("bootstrap replay: got %d, want 401", respReplay.StatusCode)
	}

	// 5. Session cookie grants access to /api/v1/status and /api/v1/auth/csrf.
	authedClient := &http.Client{Jar: jar}
	respOK, err := authedClient.Get(baseURL + "api/v1/status")
	if err != nil {
		t.Fatal(err)
	}
	_ = respOK.Body.Close()
	if respOK.StatusCode != http.StatusOK {
		t.Fatalf("authenticated /api/v1/status: got %d, want 200", respOK.StatusCode)
	}
	respCSRF, err := authedClient.Get(baseURL + "api/v1/auth/csrf")
	if err != nil {
		t.Fatal(err)
	}
	var csrfResp struct {
		CSRF string `json:"csrf"`
	}
	if err := json.NewDecoder(respCSRF.Body).Decode(&csrfResp); err != nil {
		t.Fatal(err)
	}
	_ = respCSRF.Body.Close()
	if respCSRF.StatusCode != http.StatusOK || csrfResp.CSRF == "" || respCSRF.Header.Get("Cache-Control") != "no-store" {
		t.Fatalf("GET /api/v1/auth/csrf: status=%d cc=%q csrf=%q", respCSRF.StatusCode, respCSRF.Header.Get("Cache-Control"), csrfResp.CSRF)
	}

	// 6. POST without valid Origin or without X-CSRF must be rejected (403 anti-CSRF).
	reqNoOrigin, _ := http.NewRequest(http.MethodPost, baseURL+"api/v1/search/stop", bytes.NewReader(nil))
	respNoOrigin, err := authedClient.Do(reqNoOrigin)
	if err != nil {
		t.Fatal(err)
	}
	_ = respNoOrigin.Body.Close()
	if respNoOrigin.StatusCode != http.StatusForbidden {
		t.Fatalf("POST without Origin: got %d, want 403", respNoOrigin.StatusCode)
	}
	reqNoCSRF, _ := http.NewRequest(http.MethodPost, baseURL+"api/v1/search/stop", bytes.NewReader(nil))
	reqNoCSRF.Header.Set("Origin", strings.TrimRight(baseURL, "/"))
	respNoCSRF, err := authedClient.Do(reqNoCSRF)
	if err != nil {
		t.Fatal(err)
	}
	_ = respNoCSRF.Body.Close()
	if respNoCSRF.StatusCode != http.StatusForbidden {
		t.Fatalf("POST without X-CSRF: got %d, want 403", respNoCSRF.StatusCode)
	}
	reqGoodOrigin, _ := http.NewRequest(http.MethodPost, baseURL+"api/v1/search/stop", bytes.NewReader(nil))
	reqGoodOrigin.Header.Set("Origin", strings.TrimRight(baseURL, "/"))
	reqGoodOrigin.Header.Set(csrfHeaderName, csrfResp.CSRF)
	respGoodOrigin, err := authedClient.Do(reqGoodOrigin)
	if err != nil {
		t.Fatal(err)
	}
	_ = respGoodOrigin.Body.Close()
	if respGoodOrigin.StatusCode != http.StatusConflict {
		// 409 because no active search is running (auth + Origin + X-CSRF passed!)
		t.Fatalf("POST with valid Origin + X-CSRF: got %d, want 409", respGoodOrigin.StatusCode)
	}
}

func TestBootstrapTokenTTLExpiry(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	srv, err := New(Config{
		AppRoot:      root,
		Supervisor:   sup,
		WebFS:        fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:      "test",
		BootstrapTTL: 40 * time.Millisecond,
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	time.Sleep(80 * time.Millisecond)
	resp, err := http.Get(srv.BootstrapURL())
	if err != nil {
		t.Fatal(err)
	}
	_ = resp.Body.Close()
	if resp.StatusCode != http.StatusUnauthorized {
		t.Fatalf("expired bootstrap token: got %d, want 401", resp.StatusCode)
	}
}

func TestSettingsEndpoint(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	store := config.NewStore(root)
	srv, err := New(Config{
		AppRoot:     root,
		Supervisor:  sup,
		ConfigStore: store,
		WebFS:       fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:     "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	// GET /api/v1/settings returns defaults with sound_enabled=false.
	r1, err := cli.Get(base + "api/v1/settings")
	if err != nil {
		t.Fatal(err)
	}
	var got config.Settings
	if err := json.NewDecoder(r1.Body).Decode(&got); err != nil {
		t.Fatal(err)
	}
	_ = r1.Body.Close()
	if got.SoundEnabled || got.DefaultPower != 65 {
		t.Fatalf("unexpected default settings: %+v", got)
	}

	// PUT /api/v1/settings updates atomically (including theme="light").
	got.Lang = "ru"
	got.Theme = "light"
	got.DefaultPower = 85
	b, _ := json.Marshal(got)
	reqPut, _ := http.NewRequest(http.MethodPut, base+"api/v1/settings", bytes.NewReader(b))
	reqPut.Header.Set("Origin", origin)
	reqPut.Header.Set(csrfHeaderName, csrf)
	r2, err := cli.Do(reqPut)
	if err != nil {
		t.Fatal(err)
	}
	var savedResp config.Settings
	if err := json.NewDecoder(r2.Body).Decode(&savedResp); err != nil {
		t.Fatal(err)
	}
	_ = r2.Body.Close()
	if r2.StatusCode != http.StatusOK || savedResp.Theme != "light" {
		t.Fatalf("PUT /api/v1/settings: got %d theme=%q, want 200 light", r2.StatusCode, savedResp.Theme)
	}

	// Unauthenticated & missing-CSRF negative checks on /api/v1/settings.
	rUnauth, err := http.Get(base + "api/v1/settings")
	if err != nil {
		t.Fatal(err)
	}
	_ = rUnauth.Body.Close()
	if rUnauth.StatusCode != http.StatusUnauthorized {
		t.Fatalf("unauth GET /api/v1/settings: got %d, want 401", rUnauth.StatusCode)
	}
	reqNoCSRF, _ := http.NewRequest(http.MethodPut, base+"api/v1/settings", bytes.NewReader(b))
	reqNoCSRF.Header.Set("Origin", origin)
	rNoCSRF, err := cli.Do(reqNoCSRF)
	if err != nil {
		t.Fatal(err)
	}
	_ = rNoCSRF.Body.Close()
	if rNoCSRF.StatusCode != http.StatusForbidden {
		t.Fatalf("PUT /api/v1/settings without X-CSRF: got %d, want 403", rNoCSRF.StatusCode)
	}
}

func TestDevicesCacheAndPatternInfoEstimate(t *testing.T) {
	exe := filepath.Join(t.TempDir(), "fakesearch")
	if runtime.GOOS == "windows" {
		exe += ".exe"
	}
	cmd := exec.Command("go", "build", "-o", exe, "../../testdata/fakesearch")
	if out, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("build fakesearch: %v\n%s", err, string(out))
	}

	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, exe, lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	store := config.NewStore(root)
	_, err = store.UpsertBenchProfile(config.BenchProfile{
		GPU: "Fake GPU 4090", OpenCL: "OpenCL 3.0 Fake",
		Mode: "tg-wallet", Form: "uq", Power: 65, Threads: 0, Device: 0, Verify: true,
		Rate: 500000,
	})
	if err != nil {
		t.Fatal(err)
	}

	srv, err := New(Config{
		AppRoot:     root,
		Supervisor:  sup,
		Client:      &search.Client{BinPath: exe},
		ConfigStore: store,
		WebFS:       fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:     "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	// GET /api/v1/devices (cold + cached + ?refresh=1).
	for _, u := range []string{base + "api/v1/devices", base + "api/v1/devices", base + "api/v1/devices?refresh=1"} {
		rd, err := cli.Get(u)
		if err != nil {
			t.Fatal(err)
		}
		var dr search.DevicesResponse
		if err := json.NewDecoder(rd.Body).Decode(&dr); err != nil {
			t.Fatal(err)
		}
		_ = rd.Body.Close()
		if rd.StatusCode != http.StatusOK || len(dr.Devices) != 1 || dr.Devices[0].Name != "Fake GPU 4090" {
			t.Fatalf("GET %s unexpected: status=%d resp=%+v", u, rd.StatusCode, dr)
		}
	}

	// POST /api/v1/pattern-info returns exact benchmark profile estimate (1e6 / 5e5 = 2.0s).
	piBody := []byte(`{"mode":"tg-wallet","form":"uq","net":"mainnet","power":65,"threads":0,"device":0,"verify":true,"targets":[{"label":"H","suffixes":["HELLO"],"count":1}]}`)
	reqPI, _ := http.NewRequest(http.MethodPost, base+"api/v1/pattern-info", bytes.NewReader(piBody))
	reqPI.Header.Set("Origin", origin)
	reqPI.Header.Set(csrfHeaderName, csrf)
	rPI, err := cli.Do(reqPI)
	if err != nil {
		t.Fatal(err)
	}
	var piResp struct {
		OK       bool            `json:"ok"`
		Estimate patternEstimate `json:"estimate"`
	}
	if err := json.NewDecoder(rPI.Body).Decode(&piResp); err != nil {
		t.Fatal(err)
	}
	_ = rPI.Body.Close()
	if rPI.StatusCode != http.StatusOK || !piResp.OK || piResp.Estimate.Quality != "exact" || piResp.Estimate.ExpectedSeconds == nil || *piResp.Estimate.ExpectedSeconds != 2.0 {
		t.Fatalf("unexpected pattern-info estimate: status=%d resp=%+v", rPI.StatusCode, piResp)
	}

	// BIP-39 cross-mode sharing + proportional power scaling:
	// tg-wallet measured at 65% (500k) -> bip39-12 at 100% scales to 500k * 100 / 65.
	postPI := func(body string) patternEstimate {
		req, _ := http.NewRequest(http.MethodPost, base+"api/v1/pattern-info", strings.NewReader(body))
		req.Header.Set("Origin", origin)
		req.Header.Set(csrfHeaderName, csrf)
		resp, err := cli.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		defer resp.Body.Close()
		var out struct {
			OK       bool            `json:"ok"`
			Estimate patternEstimate `json:"estimate"`
		}
		if err := json.NewDecoder(resp.Body).Decode(&out); err != nil {
			t.Fatal(err)
		}
		if resp.StatusCode != http.StatusOK || !out.OK {
			t.Fatalf("pattern-info failed: status=%d out=%+v", resp.StatusCode, out)
		}
		return out.Estimate
	}

	estBip12 := postPI(`{"mode":"bip39-12","form":"uq","net":"mainnet","power":100,"threads":0,"device":0,"verify":true,"targets":[{"label":"H","suffixes":["HELLO"],"count":1}]}`)
	wantScaled := 500000.0 * 100.0 / 65.0
	if estBip12.Quality != "different_power" || estBip12.Rate < wantScaled-1 || estBip12.Rate > wantScaled+1 {
		t.Fatalf("bip39-12 100%% scaled estimate: got %+v, want rate ~%.2f", estBip12, wantScaled)
	}

	// Backend isolation: explicit cuda must NOT reuse the opencl profile.
	estCuda := postPI(`{"mode":"tg-wallet","form":"uq","net":"mainnet","power":65,"threads":0,"device":0,"backend":"cuda","verify":true,"targets":[{"label":"H","suffixes":["HELLO"],"count":1}]}`)
	if estCuda.Quality != "unknown" || estCuda.Rate != 0 {
		t.Fatalf("cuda query must not reuse opencl profile: got %+v", estCuda)
	}

	// ton-24 must NOT reuse the tg-wallet BIP-39 profile.
	estTon24 := postPI(`{"mode":"ton-24","form":"uq","net":"mainnet","power":65,"threads":0,"device":0,"verify":true,"targets":[{"label":"H","suffixes":["HELLO"],"count":1}]}`)
	if estTon24.Quality != "unknown" || estTon24.Rate != 0 {
		t.Fatalf("ton-24 query must not reuse tg-wallet profile: got %+v", estTon24)
	}
}

func TestRevealRateLimitNoStoreAndOpenFolderTraversal(t *testing.T) {
	exe := filepath.Join(t.TempDir(), "fakesearch")
	if runtime.GOOS == "windows" {
		exe += ".exe"
	}
	cmd := exec.Command("go", "build", "-o", exe, "../../testdata/fakesearch")
	if out, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("build fakesearch: %v\n%s", err, string(out))
	}

	root := t.TempDir()
	jobDir := filepath.Join(root, "data", "jobs", "job-rev")
	if err := os.MkdirAll(jobDir, 0o700); err != nil {
		t.Fatal(err)
	}
	ckpt := filepath.Join(jobDir, "job.checkpoint")
	if err := os.WriteFile(ckpt, []byte("format = gramvanity-checkpoint\n"), 0o600); err != nil {
		t.Fatal(err)
	}

	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, exe, lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		Client:     &search.Client{BinPath: exe},
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	post := func(path string, payload any) *http.Response {
		b, _ := json.Marshal(payload)
		req, _ := http.NewRequest(http.MethodPost, base+path, bytes.NewReader(b))
		req.Header.Set("Origin", origin)
		req.Header.Set(csrfHeaderName, csrf)
		resp, err := cli.Do(req)
		if err != nil {
			t.Fatalf("POST %s: %v", path, err)
		}
		return resp
	}

	// 1. Method, auth, and CSRF guards on /api/v1/reveal.
	rGet, err := cli.Get(base + "api/v1/reveal")
	if err != nil {
		t.Fatal(err)
	}
	_ = rGet.Body.Close()
	if rGet.StatusCode != http.StatusMethodNotAllowed {
		t.Fatalf("GET /api/v1/reveal: got %d, want 405", rGet.StatusCode)
	}
	reqUnauth, _ := http.NewRequest(http.MethodPost, base+"api/v1/reveal", bytes.NewReader([]byte(`{"checkpoint":"x","index":"0"}`)))
	reqUnauth.Header.Set("Origin", origin)
	rUnauth, err := http.DefaultClient.Do(reqUnauth)
	if err != nil {
		t.Fatal(err)
	}
	_ = rUnauth.Body.Close()
	if rUnauth.StatusCode != http.StatusForbidden {
		// Blocked at CSRF layer before auth; verify missing-CSRF with session also returns 403.
		t.Fatalf("unauthed/no-CSRF POST /api/v1/reveal: got %d, want 403", rUnauth.StatusCode)
	}
	reqNoCSRF, _ := http.NewRequest(http.MethodPost, base+"api/v1/reveal", bytes.NewReader([]byte(`{"checkpoint":"x","index":"0"}`)))
	reqNoCSRF.Header.Set("Origin", origin)
	rNoCSRF, err := cli.Do(reqNoCSRF)
	if err != nil {
		t.Fatal(err)
	}
	_ = rNoCSRF.Body.Close()
	if rNoCSRF.StatusCode != http.StatusForbidden {
		t.Fatalf("authed POST /api/v1/reveal without X-CSRF: got %d, want 403", rNoCSRF.StatusCode)
	}

	// 2. Valid reveal returns phrase with Cache-Control: no-store.
	r1 := post("api/v1/reveal", map[string]string{"checkpoint": ckpt, "index": "42"})
	var rev search.RevealResponse
	if err := json.NewDecoder(r1.Body).Decode(&rev); err != nil {
		t.Fatal(err)
	}
	_ = r1.Body.Close()
	if r1.StatusCode != http.StatusOK || r1.Header.Get("Cache-Control") != "no-store" || rev.Index != "42" || rev.Phrase == "" {
		t.Fatalf("unexpected reveal response: status=%d cc=%q resp=%+v", r1.StatusCode, r1.Header.Get("Cache-Control"), rev)
	}

	// 2. Traversal outside data/jobs/ or results/ must be rejected (400).
	rTrav := post("api/v1/reveal", map[string]string{"checkpoint": filepath.Join(root, "config", "settings.json"), "index": "0"})
	_ = rTrav.Body.Close()
	if rTrav.StatusCode != http.StatusBadRequest {
		t.Fatalf("reveal traversal: got %d, want 400", rTrav.StatusCode)
	}

	// 3. Open-folder traversal outside data/jobs/ or results/ must be rejected (400).
	rOpen := post("api/v1/open-folder", map[string]string{"path": filepath.Join(root, "config")})
	_ = rOpen.Body.Close()
	if rOpen.StatusCode != http.StatusBadRequest {
		t.Fatalf("open-folder traversal: got %d, want 400", rOpen.StatusCode)
	}

	// 4. Rate limit kicks in after 10 reveal attempts within 1 minute (429).
	got429 := false
	for i := 0; i < 12; i++ {
		r := post("api/v1/reveal", map[string]string{"checkpoint": ckpt, "index": "42"})
		_ = r.Body.Close()
		if r.StatusCode == http.StatusTooManyRequests {
			got429 = true
			break
		}
	}
	if !got429 {
		t.Fatal("expected 429 Too Many Requests after exceeding reveal rate limit")
	}
}

func TestJobsCheckpointInfoResumeMergeDelete(t *testing.T) {
	exe := filepath.Join(t.TempDir(), "fakesearch")
	if runtime.GOOS == "windows" {
		exe += ".exe"
	}
	cmd := exec.Command("go", "build", "-o", exe, "../../testdata/fakesearch")
	if out, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("build fakesearch: %v\n%s", err, string(out))
	}

	root := t.TempDir()
	job1 := filepath.Join(root, "data", "jobs", "job-one")
	job2 := filepath.Join(root, "results", "job-two")
	for _, d := range []string{job1, job2} {
		if err := os.MkdirAll(d, 0o700); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(filepath.Join(d, "job.checkpoint"), []byte("format = gramvanity-checkpoint\nversion = 1\n"), 0o600); err != nil {
			t.Fatal(err)
		}
	}
	ckpt1 := filepath.Join(job1, "job.checkpoint")
	ckpt2 := filepath.Join(job2, "job.checkpoint")

	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, exe, lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	sup.SetTimeouts(3*time.Second, 1*time.Second)
	sup.StartBackground()
	defer sup.Shutdown()

	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		Client:     &search.Client{BinPath: exe},
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	post := func(path string, payload any) *http.Response {
		b, _ := json.Marshal(payload)
		req, _ := http.NewRequest(http.MethodPost, base+path, bytes.NewReader(b))
		req.Header.Set("Origin", origin)
		req.Header.Set(csrfHeaderName, csrf)
		resp, err := cli.Do(req)
		if err != nil {
			t.Fatalf("POST %s: %v", path, err)
		}
		return resp
	}

	// 1. GET /api/v1/jobs/checkpoint-info (valid + traversal rejection).
	rInfo, err := cli.Get(base + "api/v1/jobs/checkpoint-info?path=" + url.QueryEscape(ckpt1))
	if err != nil {
		t.Fatal(err)
	}
	var cpInfo search.CheckpointInfoResponse
	if err := json.NewDecoder(rInfo.Body).Decode(&cpInfo); err != nil {
		t.Fatal(err)
	}
	_ = rInfo.Body.Close()
	if rInfo.StatusCode != http.StatusOK || cpInfo.Mode != "tg-wallet" || len(cpInfo.Targets) != 1 {
		t.Fatalf("checkpoint-info unexpected: status=%d info=%+v", rInfo.StatusCode, cpInfo)
	}
	rInfoBad, err := cli.Get(base + "api/v1/jobs/checkpoint-info?path=" + url.QueryEscape(filepath.Join(root, "config", "settings.json")))
	if err != nil {
		t.Fatal(err)
	}
	_ = rInfoBad.Body.Close()
	if rInfoBad.StatusCode != http.StatusBadRequest {
		t.Fatalf("checkpoint-info traversal: got %d, want 400", rInfoBad.StatusCode)
	}

	// 2. POST /api/v1/jobs/merge merges job1 + job2 into new data/jobs/job-merged-* without overwriting.
	rMerge := post("api/v1/jobs/merge", map[string]any{"inputs": []string{ckpt1, ckpt2}})
	var mergeResp struct {
		OK             bool   `json:"ok"`
		JobID          string `json:"job_id"`
		JobDir         string `json:"job_dir"`
		CheckpointPath string `json:"checkpoint_path"`
	}
	if err := json.NewDecoder(rMerge.Body).Decode(&mergeResp); err != nil {
		t.Fatal(err)
	}
	_ = rMerge.Body.Close()
	if rMerge.StatusCode != http.StatusOK || !mergeResp.OK || !strings.HasPrefix(mergeResp.JobID, "job-merged-") {
		t.Fatalf("merge unexpected: status=%d resp=%+v", rMerge.StatusCode, mergeResp)
	}
	if _, err := os.Stat(mergeResp.CheckpointPath); err != nil {
		t.Fatalf("merged checkpoint missing: %v", err)
	}
	if _, err := os.Stat(filepath.Join(mergeResp.JobDir, "ui-job.json")); err != nil {
		t.Fatalf("merged ui-job.json missing: %v", err)
	}
	// Verify GET /api/v1/jobs reports merged metadata (state, mode, targets, merged_from) before first resume.
	rJobs, err := cli.Get(base + "api/v1/jobs")
	if err != nil {
		t.Fatal(err)
	}
	var jobsResp struct {
		Jobs []struct {
			ID    string                `json:"id"`
			Mode  string                `json:"mode"`
			State string                `json:"state"`
			UIJob *search.UIJobMetadata `json:"ui_job"`
		} `json:"jobs"`
	}
	if err := json.NewDecoder(rJobs.Body).Decode(&jobsResp); err != nil {
		t.Fatal(err)
	}
	_ = rJobs.Body.Close()
	foundMerged := false
	for _, jb := range jobsResp.Jobs {
		if jb.ID == mergeResp.JobID {
			foundMerged = true
			if jb.State != "merged" || jb.Mode != "tg-wallet" || jb.UIJob == nil || !jb.UIJob.Merged || len(jb.UIJob.Spec.Targets) != 1 || len(jb.UIJob.MergedFrom) != 2 {
				t.Fatalf("merged job metadata unexpected: %+v ui_job=%+v", jb, jb.UIJob)
			}
		}
	}
	if !foundMerged {
		t.Fatalf("merged job %s not listed by /api/v1/jobs", mergeResp.JobID)
	}
	// Traversal on merge must fail (400).
	rMergeBad := post("api/v1/jobs/merge", map[string]any{"inputs": []string{filepath.Join(root, "config", "x")}})
	_ = rMergeBad.Body.Close()
	if rMergeBad.StatusCode != http.StatusBadRequest {
		t.Fatalf("merge traversal: got %d, want 400", rMergeBad.StatusCode)
	}

	// 3. POST /api/v1/jobs/resume starts search without patterns/targets and refuses delete while live.
	rRes := post("api/v1/jobs/resume", map[string]any{"checkpoint": ckpt1, "tries": 500000, "power": 65})
	var resView search.ActiveView
	if err := json.NewDecoder(rRes.Body).Decode(&resView); err != nil {
		t.Fatal(err)
	}
	_ = rRes.Body.Close()
	if rRes.StatusCode != http.StatusOK || !resView.Active || resView.PID <= 0 {
		t.Fatalf("resume unexpected: status=%d view=%+v", rRes.StatusCode, resView)
	}
	// Deleting the active job must return 409.
	rDelLive := post("api/v1/jobs/delete", map[string]string{"dir": job1})
	_ = rDelLive.Body.Close()
	if rDelLive.StatusCode != http.StatusConflict {
		t.Fatalf("delete live job: got %d, want 409", rDelLive.StatusCode)
	}

	// Stop the resumed search cleanly.
	rStop := post("api/v1/search/stop", nil)
	_ = rStop.Body.Close()
	dl := time.Now().Add(5 * time.Second)
	for time.Now().Before(dl) && sup.View().Active {
		time.Sleep(50 * time.Millisecond)
	}

	// 4. POST /api/v1/jobs/delete removes stopped job2 and rejects traversal.
	rDelBad := post("api/v1/jobs/delete", map[string]string{"dir": filepath.Join(root, "config")})
	_ = rDelBad.Body.Close()
	if rDelBad.StatusCode != http.StatusBadRequest {
		t.Fatalf("delete traversal: got %d, want 400", rDelBad.StatusCode)
	}
	rDelOK := post("api/v1/jobs/delete", map[string]string{"dir": job2})
	_ = rDelOK.Body.Close()
	if rDelOK.StatusCode != http.StatusOK {
		t.Fatalf("delete stopped job2: got %d, want 200", rDelOK.StatusCode)
	}
	if _, err := os.Stat(job2); !os.IsNotExist(err) {
		t.Fatalf("expected job2 dir to be deleted, stat err=%v", err)
	}
}

func TestDiagnosticsDoctorSelftestAndBench(t *testing.T) {
	exe := filepath.Join(t.TempDir(), "fakesearch")
	if runtime.GOOS == "windows" {
		exe += ".exe"
	}
	cmd := exec.Command("go", "build", "-o", exe, "../../testdata/fakesearch")
	if out, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("build fakesearch: %v\n%s", err, string(out))
	}

	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, exe, lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	store := config.NewStore(root)
	srv, err := New(Config{
		AppRoot:     root,
		Supervisor:  sup,
		Client:      &search.Client{BinPath: exe},
		ConfigStore: store,
		WebFS:       fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:     "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	post := func(path string, payload any) *http.Response {
		b, _ := json.Marshal(payload)
		req, _ := http.NewRequest(http.MethodPost, base+path, bytes.NewReader(b))
		req.Header.Set("Origin", origin)
		req.Header.Set(csrfHeaderName, csrf)
		resp, err := cli.Do(req)
		if err != nil {
			t.Fatalf("POST %s: %v", path, err)
		}
		return resp
	}

	// 1. POST /api/v1/diagnostics/doctor (GET must be rejected with 405).
	rDocGet, err := cli.Get(base + "api/v1/diagnostics/doctor")
	if err != nil {
		t.Fatal(err)
	}
	_ = rDocGet.Body.Close()
	if rDocGet.StatusCode != http.StatusMethodNotAllowed {
		t.Fatalf("GET /api/v1/diagnostics/doctor: got %d, want 405", rDocGet.StatusCode)
	}
	rDoc := post("api/v1/diagnostics/doctor", nil)
	var docResp map[string]any
	if err := json.NewDecoder(rDoc.Body).Decode(&docResp); err != nil {
		t.Fatal(err)
	}
	_ = rDoc.Body.Close()
	if rDoc.StatusCode != http.StatusOK || docResp["ok"] != true {
		t.Fatalf("doctor unexpected: status=%d resp=%+v", rDoc.StatusCode, docResp)
	}

	// 2. POST /api/v1/diagnostics/selftest
	rST := post("api/v1/diagnostics/selftest", nil)
	var stResp struct {
		OK      bool   `json:"ok"`
		Output  string `json:"output"`
		GPUNote string `json:"gpu_note"`
	}
	if err := json.NewDecoder(rST.Body).Decode(&stResp); err != nil {
		t.Fatal(err)
	}
	_ = rST.Body.Close()
	if rST.StatusCode != http.StatusOK || !stResp.OK || !strings.Contains(stResp.Output, "passed") || stResp.GPUNote == "" {
		t.Fatalf("selftest unexpected: status=%d resp=%+v", rST.StatusCode, stResp)
	}

	// 3. POST /api/v1/diagnostics/bench parses rate and saves benchmark profile to settings.json!
	rBench := post("api/v1/diagnostics/bench", map[string]any{
		"mode": "tg-wallet", "form": "uq", "net": "mainnet", "seconds": 15, "power": 65, "device": 0,
	})
	var benchResp struct {
		OK      bool                 `json:"ok"`
		Rate    float64              `json:"rate"`
		HasRate bool                 `json:"has_rate"`
		Profile *config.BenchProfile `json:"profile"`
	}
	if err := json.NewDecoder(rBench.Body).Decode(&benchResp); err != nil {
		t.Fatal(err)
	}
	_ = rBench.Body.Close()
	if rBench.StatusCode != http.StatusOK || !benchResp.OK || !benchResp.HasRate || benchResp.Rate != 500000 || benchResp.Profile == nil {
		t.Fatalf("bench unexpected: status=%d resp=%+v", rBench.StatusCode, benchResp)
	}
	savedSettings, err := store.LoadSettings()
	if err != nil || len(savedSettings.BenchProfiles) != 1 || savedSettings.BenchProfiles[0].Rate != 500000 {
		t.Fatalf("bench profile not persisted to settings.json: %+v err=%v", savedSettings.BenchProfiles, err)
	}
}

func TestQRAndActivateEndpoints(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		Client:     &search.Client{BinPath: "stub"},
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	// 1. Valid TON address QR returns image/png with no-store.
	addr := "UQD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmKz_L"
	rQR, err := cli.Get(base + "api/v1/qr?text=" + url.QueryEscape(addr))
	if err != nil {
		t.Fatal(err)
	}
	_ = rQR.Body.Close()
	if rQR.StatusCode != http.StatusOK || rQR.Header.Get("Content-Type") != "image/png" || rQR.Header.Get("Cache-Control") != "no-store" {
		t.Fatalf("GET /api/v1/qr valid: status=%d ct=%q cc=%q", rQR.StatusCode, rQR.Header.Get("Content-Type"), rQR.Header.Get("Cache-Control"))
	}

	// 2. Phrase QR must be rejected (400).
	rQRBad, err := cli.Get(base + "api/v1/qr?text=" + url.QueryEscape("abandon abandon abandon abandon"))
	if err != nil {
		t.Fatal(err)
	}
	_ = rQRBad.Body.Close()
	if rQRBad.StatusCode != http.StatusBadRequest {
		t.Fatalf("GET /api/v1/qr phrase: got %d, want 400", rQRBad.StatusCode)
	}

	// 3. POST /api/v1/activate rejects traversal (400) and missing-CSRF (403).
	reqNoCSRF, _ := http.NewRequest(http.MethodPost, base+"api/v1/activate", bytes.NewReader([]byte(`{}`)))
	reqNoCSRF.Header.Set("Origin", origin)
	rNoCSRF, err := cli.Do(reqNoCSRF)
	if err != nil {
		t.Fatal(err)
	}
	_ = rNoCSRF.Body.Close()
	if rNoCSRF.StatusCode != http.StatusForbidden {
		t.Fatalf("POST /api/v1/activate without CSRF: got %d, want 403", rNoCSRF.StatusCode)
	}
	reqTrav, _ := http.NewRequest(http.MethodPost, base+"api/v1/activate", bytes.NewReader([]byte(`{"checkpoint":"`+strings.ReplaceAll(filepath.Join(root, "config", "x"), `\`, `\\`)+`","index":"0","action":"check"}`)))
	reqTrav.Header.Set("Origin", origin)
	reqTrav.Header.Set(csrfHeaderName, csrf)
	rTrav, err := cli.Do(reqTrav)
	if err != nil {
		t.Fatal(err)
	}
	_ = rTrav.Body.Close()
	if rTrav.StatusCode != http.StatusBadRequest {
		t.Fatalf("POST /api/v1/activate traversal: got %d, want 400", rTrav.StatusCode)
	}
}

func TestResolveDeviceForBackendDriverVerAndInvalidation(t *testing.T) {
	devs := []search.DeviceInfo{
		{
			Index:     0,
			Name:      "NVIDIA GeForce RTX 4070 Ti SUPER",
			Type:      "dgpu",
			Backend:   "cuda",
			Backends:  []string{"cuda", "opencl"},
			Version:   "CUDA 13.1",
			DriverVer: "CUDA 13.1",
		},
		{
			Index:     1,
			Name:      "Host CPU",
			Type:      "cpu",
			Backend:   "cpu",
			Backends:  []string{"cpu"},
			Version:   "CPU AVX-512F (16 threads)",
			DriverVer: "",
		},
	}

	// Auto resolves primary backend and carries its DriverVer.
	name, ver, drv, eff, devType, rIdx := resolveDeviceForBackend(devs, 0, "auto", true)
	if name != devs[0].Name || eff != "cuda" || ver != "CUDA 13.1" || drv != "CUDA 13.1" || devType != "dgpu" || rIdx != 0 {
		t.Fatalf("auto gpu: got (%q, %q, %q, %q, %q, %d)", name, ver, drv, eff, devType, rIdx)
	}

	// Explicit secondary backend on a dual-backend GPU must NOT attach CUDA version/driver_ver.
	name, ver, drv, eff, devType, rIdx = resolveDeviceForBackend(devs, 0, "opencl", true)
	if name != devs[0].Name || eff != "opencl" || ver != "" || drv != "" || devType != "dgpu" || rIdx != 0 {
		t.Fatalf("opencl on dual-backend gpu: got (%q, %q, %q, %q, %q, %d), want empty version/driver", name, ver, drv, eff, devType, rIdx)
	}

	// Explicit cpu without device index remaps to Host CPU (resolvedIdx=1).
	name, ver, drv, eff, devType, rIdx = resolveDeviceForBackend(devs, 0, "cpu", true)
	if name != "Host CPU" || eff != "cpu" || drv != "" || ver != devs[1].Version || devType != "cpu" || rIdx != 1 {
		t.Fatalf("cpu remap: got (%q, %q, %q, %q, %q, %d)", name, ver, drv, eff, devType, rIdx)
	}
	// With allowAutoRemap=false (explicit Devices:[0]), device 0 stays GPU 0 with eff="cpu" (no silent remap).
	name, _, _, eff, devType, rIdx = resolveDeviceForBackend(devs, 0, "cpu", false)
	if name != devs[0].Name || eff != "cpu" || devType != "dgpu" || rIdx != 0 {
		t.Fatalf("explicit gpu 0 with allowAutoRemap=false: got (%q, %q, %q, %d)", name, eff, devType, rIdx)
	}

	// Hybrid CPU[0] > low_cu_igpu[1] with opencl and AMD[0] + NVIDIA[1] with cuda auto-remap when allowAutoRemap=true.
	cpuOverIgpu := []search.DeviceInfo{
		{Index: 0, Name: "Host CPU", Type: "cpu", Backend: "cpu", Backends: []string{"cpu"}, Version: "CPU AVX2"},
		{Index: 1, Name: "AMD iGPU", Type: "igpu", Backend: "opencl", Backends: []string{"opencl"}, Version: "OpenCL 2.0", DriverVer: "24.1"},
	}
	name, ver, drv, eff, devType, rIdx = resolveDeviceForBackend(cpuOverIgpu, 0, "opencl", true)
	if name != "AMD iGPU" || eff != "opencl" || ver != "OpenCL 2.0" || drv != "24.1" || devType != "igpu" || rIdx != 1 {
		t.Fatalf("opencl remap on CPU>iGPU: got (%q, %q, %q, %q, %q, %d)", name, ver, drv, eff, devType, rIdx)
	}
	amdNv := []search.DeviceInfo{
		{Index: 0, Name: "AMD RX", Type: "dgpu", Backend: "opencl", Backends: []string{"opencl"}, Version: "OpenCL 2.0"},
		{Index: 1, Name: "NVIDIA RTX", Type: "dgpu", Backend: "cuda", Backends: []string{"cuda", "opencl"}, Version: "CUDA 13.1", DriverVer: "CUDA 13.1"},
	}
	name, ver, drv, eff, devType, rIdx = resolveDeviceForBackend(amdNv, 0, "cuda", true)
	if name != "NVIDIA RTX" || eff != "cuda" || ver != "CUDA 13.1" || drv != "CUDA 13.1" || devType != "dgpu" || rIdx != 1 {
		t.Fatalf("cuda remap on AMD+NVIDIA: got (%q, %q, %q, %q, %q, %d)", name, ver, drv, eff, devType, rIdx)
	}
	// When allowAutoRemap=true and NO device supports reqBackend, must return empty (no fallthrough to devs[0]).
	name, ver, drv, eff, devType, rIdx = resolveDeviceForBackend(cpuOverIgpu, 0, "cuda", true)
	if name != "" || ver != "" || drv != "" || eff != "cuda" || devType != "" {
		t.Fatalf("unsupported cuda with allowAutoRemap=true must not fall through to devs[0]: got (%q, %q, %q, %q, %q, %d)", name, ver, drv, eff, devType, rIdx)
	}

	// BenchProfile.Driver change downgrades match quality from exact to rough.
	store := config.NewStore(t.TempDir())
	saved, err := store.UpsertBenchProfile(config.BenchProfile{
		GPU:     devs[0].Name,
		Backend: "cuda",
		OpenCL:  "CUDA 13.1",
		Driver:  "CUDA 13.1",
		Mode:    "tg-wallet",
		Form:    "uq",
		Power:   65,
		Threads: 16,
		Device:  0,
		Verify:  true,
		Rate:    123456,
	})
	if err != nil {
		t.Fatal(err)
	}
	if saved.Driver != "CUDA 13.1" {
		t.Fatalf("saved.Driver=%q, want CUDA 13.1", saved.Driver)
	}
	if _, q := config.MatchBenchProfile([]config.BenchProfile{saved}, config.BenchQuery{
		GPU: devs[0].Name, Backend: "cuda", OpenCL: "CUDA 13.1", Driver: "CUDA 13.1",
		Mode: "tg-wallet", Form: "uq", Power: 65, Threads: 16, Device: 0, Verify: true,
	}); q != "exact" {
		t.Fatalf("matching driver quality=%q, want exact", q)
	}
	if _, q := config.MatchBenchProfile([]config.BenchProfile{saved}, config.BenchQuery{
		GPU: devs[0].Name, Backend: "cuda", OpenCL: "CUDA 13.1", Driver: "CUDA 13.2",
		Mode: "tg-wallet", Form: "uq", Power: 65, Threads: 16, Device: 0, Verify: true,
	}); q == "exact" {
		t.Fatalf("changed driver quality=%q, must not be exact", q)
	}
}

func TestResolveDeviceExactMixedGpuCpu(t *testing.T) {
	devs := []search.DeviceInfo{
		{Index: 0, Name: "RTX", Type: "dgpu", Backend: "cuda", Backends: []string{"cuda", "opencl"}, Version: "CUDA 13.1", DriverVer: "CUDA 13.1"},
		{Index: 1, Name: "Host CPU", Type: "cpu", Backend: "cpu", Backends: []string{"cpu"}, Version: "CPU AVX-512F (16 threads)"},
	}
	// Explicit "cuda" on mixed [0, 1] keeps CUDA for GPU 0 and falls back to "cpu" for Host CPU.
	n0, v0, d0, b0, t0 := resolveDeviceExact(devs, 0, "cuda")
	if n0 != "RTX" || b0 != "cuda" || v0 != "CUDA 13.1" || d0 != "CUDA 13.1" || t0 != "dgpu" {
		t.Fatalf("gpu 0 with cuda: got (%q, %q, %q, %q, %q)", n0, v0, d0, b0, t0)
	}
	n1, _, _, b1, t1 := resolveDeviceExact(devs, 1, "cuda")
	if n1 != "Host CPU" || b1 != "cpu" || t1 != "cpu" {
		t.Fatalf("cpu 1 with cuda: got (%q, %q, %q)", n1, b1, t1)
	}
	// Explicit "cpu" on GPU 0 does NOT remap GPU 0 to Host CPU; falls back to GPU 0's primary backend.
	n0b, _, _, b0b, t0b := resolveDeviceExact(devs, 0, "cpu")
	if n0b != "RTX" || b0b != "cuda" || t0b != "dgpu" {
		t.Fatalf("gpu 0 with cpu: got (%q, %q, %q)", n0b, b0b, t0b)
	}
	// Mixed-case/whitespace backend is normalized.
	n0c, _, _, b0c, _ := resolveDeviceExact(devs, 0, "  OpenCL ")
	if n0c != "RTX" || b0c != "opencl" {
		t.Fatalf("gpu 0 with '  OpenCL ': got (%q, %q)", n0c, b0c)
	}
}

func TestResolveBenchProfileDeviceFallbackAttribution(t *testing.T) {
	devs := []search.DeviceInfo{
		{Index: 0, Name: "NVIDIA RTX 4070", Type: "dgpu", Backend: "cuda", Backends: []string{"cuda", "opencl"}, Version: "CUDA 13.1", DriverVer: "560.1"},
		{Index: 1, Name: "NVIDIA RTX 4070", Type: "dgpu", Backend: "cuda", Backends: []string{"cuda", "opencl"}, Version: "CUDA 13.1", DriverVer: "560.1"},
		{Index: 2, Name: "Host CPU", Type: "cpu", Backend: "cpu", Backends: []string{"cpu"}, Version: "CPU AVX-512F (16 threads)"},
	}
	// 1. Cross-device fallback GPU 0 -> Host CPU must attribute profile to Host CPU (index 2, cpu), NOT GPU 0.
	outCPU := "warning: device 0 failed\nDevice Host CPU [cpu, CPU AVX-512F (16 threads)]; self-test OK in 0.2 s\nbench tg-wallet: 4500 phrases/s\n"
	n, v, drv, be, idx := resolveBenchProfileDevice(devs, 0, "auto", outCPU)
	if n != "Host CPU" || be != "cpu" || idx != 2 || drv != "" || v != "CPU AVX-512F (16 threads)" {
		t.Fatalf("GPU->CPU fallback: got (%q, %q, %q, %q, %d)", n, v, drv, be, idx)
	}
	// 2. Same-device backend fallback cuda -> opencl on GPU 0 must attribute to opencl with empty CUDA driverVer.
	outOCL := "Device NVIDIA RTX 4070 [opencl, OpenCL 3.0 CUDA]; self-test OK in 0.5 s\n"
	n, v, drv, be, idx = resolveBenchProfileDevice(devs, 0, "auto", outOCL)
	if n != "NVIDIA RTX 4070" || be != "opencl" || idx != 0 || drv != "" || v != "OpenCL 3.0 CUDA" {
		t.Fatalf("cuda->opencl fallback: got (%q, %q, %q, %q, %d)", n, v, drv, be, idx)
	}
	// 3. Identical dual-GPU model: benchmarking card 1 preserves index 1 instead of collapsing to index 0.
	outGPU1 := "Device NVIDIA RTX 4070 [cuda, CUDA 13.1]; self-test OK in 0.4 s\n"
	n, v, drv, be, idx = resolveBenchProfileDevice(devs, 1, "auto", outGPU1)
	if n != "NVIDIA RTX 4070" || be != "cuda" || idx != 1 || drv != "560.1" || v != "CUDA 13.1" {
		t.Fatalf("dual identical GPU card 1: got (%q, %q, %q, %q, %d)", n, v, drv, be, idx)
	}
}

func TestValidateDevicesBackend(t *testing.T) {
	devs := []search.DeviceInfo{
		{Index: 0, Name: "RTX", Type: "dgpu", Backend: "cuda", Backends: []string{"cuda", "opencl"}},
		{Index: 1, Name: "Host CPU", Type: "cpu", Backend: "cpu", Backends: []string{"cpu"}},
		{Index: 2, Name: "AMD GPU", Type: "igpu", Backend: "opencl", Backends: []string{"opencl"}},
	}
	// Mixed [0, 1] with auto is allowed.
	if err := validateDevicesBackend(devs, []int{0, 1}, 0, "auto"); err != nil {
		t.Fatalf("mixed with auto: unexpected error: %v", err)
	}
	if err := validateDevicesBackend(devs, []int{0, 1}, 0, ""); err != nil {
		t.Fatalf("mixed with empty backend: unexpected error: %v", err)
	}
	// Mixed [0, 1] with explicit cuda must fail (Host CPU does not support cuda).
	if err := validateDevicesBackend(devs, []int{0, 1}, 0, "cuda"); err == nil {
		t.Fatalf("mixed [0, 1] with cuda: expected error, got nil")
	}
	// Homogeneous [0, 2] with opencl is allowed (both support opencl).
	if err := validateDevicesBackend(devs, []int{0, 2}, 0, "opencl"); err != nil {
		t.Fatalf("[0, 2] with opencl: unexpected error: %v", err)
	}
	// Single device with supported backend is allowed; unsupported backend is rejected.
	if err := validateDevicesBackend(devs, []int{0}, 0, "opencl"); err != nil {
		t.Fatalf("single device 0 with opencl: unexpected error: %v", err)
	}
	if err := validateDevicesBackend(devs, []int{0}, 0, "cpu"); err == nil {
		t.Fatalf("explicit device 0 (GPU) with cpu: expected error, got nil")
	}
	if err := validateDevicesBackend(devs, nil, 2, "cuda"); err == nil {
		t.Fatalf("single AMD GPU (2) with cuda: expected error, got nil")
	}
	if err := validateDevicesBackend(devs, nil, 1, "opencl"); err == nil {
		t.Fatalf("single Host CPU (1) with opencl: expected error, got nil")
	}
	// Default device=0 + backend=cpu (empty selDevs) auto-remaps to Host CPU when a CPU device exists.
	if err := validateDevicesBackend(devs, nil, 0, "cpu"); err != nil {
		t.Fatalf("default device=0 with backend=cpu should allow Host CPU auto-remap, got: %v", err)
	}
	// Hybrid CPU[0] + iGPU[1]: default device=0 + opencl auto-remaps; explicit Devices:[0] + opencl fails.
	cpuIgpu := []search.DeviceInfo{
		{Index: 0, Name: "Host CPU", Type: "cpu", Backend: "cpu", Backends: []string{"cpu"}},
		{Index: 1, Name: "AMD iGPU", Type: "igpu", Backend: "opencl", Backends: []string{"opencl"}},
	}
	if err := validateDevicesBackend(cpuIgpu, nil, 0, "opencl"); err != nil {
		t.Fatalf("CPU[0]+iGPU[1] default device=0 + opencl should auto-remap, got: %v", err)
	}
	if err := validateDevicesBackend(cpuIgpu, []int{0}, 0, "opencl"); err == nil {
		t.Fatal("CPU[0]+iGPU[1] explicit [0] + opencl must fail")
	}
	if err := validateDevicesBackend(cpuIgpu, nil, 0, "cuda"); err == nil {
		t.Fatal("CPU[0]+iGPU[1] default device=0 + cuda must fail when no CUDA device exists")
	}
	// GPU-only host (no CPU device) must reject device=0 + backend=cpu.
	gpuOnly := []search.DeviceInfo{{Index: 0, Name: "RTX", Type: "dgpu", Backend: "cuda", Backends: []string{"cuda", "opencl"}}}
	if err := validateDevicesBackend(gpuOnly, nil, 0, "cpu"); err == nil {
		t.Fatal("gpu-only host with backend=cpu: expected error, got nil")
	}
	// CPU-only host (devs[0] is CPU) with explicit [0] + cpu succeeds.
	cpuOnly := []search.DeviceInfo{{Index: 0, Name: "Host CPU", Type: "cpu", Backend: "cpu", Backends: []string{"cpu"}}}
	if err := validateDevicesBackend(cpuOnly, []int{0}, 0, "cpu"); err != nil {
		t.Fatalf("cpu-only host with [0] + cpu: unexpected error: %v", err)
	}
	// Legacy OpenCL-only DeviceInfo omitting backend/backends supports opencl.
	legacyDev := []search.DeviceInfo{{Index: 0, Name: "Legacy GPU"}}
	if err := validateDevicesBackend(legacyDev, []int{0}, 0, "opencl"); err != nil {
		t.Fatalf("legacy device with opencl: unexpected error: %v", err)
	}
	// Unknown device index must fail.
	if err := validateDevicesBackend(devs, []int{0, 99}, 0, "cuda"); err == nil {
		t.Fatalf("unknown device index 99: expected error, got nil")
	}
}

func TestHTTPEndpointsRejectIncompatibleDeviceBackend(t *testing.T) {
	root := t.TempDir()
	jobDir := filepath.Join(root, "data", "jobs", "job-be")
	if err := os.MkdirAll(jobDir, 0o700); err != nil {
		t.Fatal(err)
	}
	ckpt := filepath.Join(jobDir, "job.checkpoint")
	if err := os.WriteFile(ckpt, []byte("format = gramvanity-checkpoint\n"), 0o600); err != nil {
		t.Fatal(err)
	}

	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		Client:     &search.Client{BinPath: "stub"},
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	// Seed cached devices: GPU 0 (cuda/opencl), Host CPU 1 (cpu), AMD GPU 2 (opencl).
	srv.mu.Lock()
	srv.devCache = &search.DevicesResponse{
		V: 1,
		Devices: []search.DeviceInfo{
			{Index: 0, Name: "RTX", Type: "dgpu", Backend: "cuda", Backends: []string{"cuda", "opencl"}},
			{Index: 1, Name: "Host CPU", Type: "cpu", Backend: "cpu", Backends: []string{"cpu"}},
			{Index: 2, Name: "AMD GPU", Type: "igpu", Backend: "opencl", Backends: []string{"opencl"}},
		},
	}
	srv.devCacheAt = time.Now()
	srv.mu.Unlock()

	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	post := func(path string, payload any) int {
		b, _ := json.Marshal(payload)
		req, _ := http.NewRequest(http.MethodPost, base+path, bytes.NewReader(b))
		req.Header.Set("Origin", origin)
		req.Header.Set(csrfHeaderName, csrf)
		resp, err := cli.Do(req)
		if err != nil {
			t.Fatalf("POST %s: %v", path, err)
		}
		defer resp.Body.Close()
		return resp.StatusCode
	}

	// 1. /api/v1/search/start rejects AMD GPU (2) + cuda and explicit Devices:[0] + cpu.
	if code := post("api/v1/search/start", map[string]any{
		"mode": "tg-wallet", "power": 65, "device": 2, "backend": "cuda",
		"targets": []map[string]any{{"suffixes": []string{"TON"}}},
	}); code != http.StatusBadRequest {
		t.Fatalf("start AMD+cuda: got %d, want 400", code)
	}
	if code := post("api/v1/search/start", map[string]any{
		"mode": "tg-wallet", "power": 65, "devices": []int{0}, "backend": "cpu",
		"targets": []map[string]any{{"suffixes": []string{"TON"}}},
	}); code != http.StatusBadRequest {
		t.Fatalf("start explicit GPU0+cpu: got %d, want 400", code)
	}
	// 2. /api/v1/jobs/resume rejects Host CPU (1) + opencl.
	if code := post("api/v1/jobs/resume", map[string]any{
		"checkpoint": ckpt, "power": 65, "device": 1, "backend": "opencl",
	}); code != http.StatusBadRequest {
		t.Fatalf("resume CPU+opencl: got %d, want 400", code)
	}
	// 3. /api/v1/diagnostics/bench rejects AMD GPU (2) + cuda.
	if code := post("api/v1/diagnostics/bench", map[string]any{
		"mode": "tg-wallet", "seconds": 15, "power": 65, "device": 2, "backend": "cuda",
	}); code != http.StatusBadRequest {
		t.Fatalf("bench AMD+cuda: got %d, want 400", code)
	}
}

func TestDeleteProfileAndSetPowerEndpoints(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	store := config.NewStore(root)
	prof, err := store.UpsertBenchProfile(config.BenchProfile{
		GPU: "RTX 4070 Ti", Backend: "cuda", Driver: "560.0",
		Mode: "tg-wallet", Form: "uq", Power: 65, Device: 0, Verify: true,
		Rate: 512000, Source: "bench",
	})
	if err != nil {
		t.Fatal(err)
	}

	srv, err := New(Config{
		AppRoot:     root,
		Supervisor:  sup,
		ConfigStore: store,
		WebFS:       fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:     "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	// POST /api/v1/search/power while idle returns 409.
	reqP, _ := http.NewRequest(http.MethodPost, base+"api/v1/search/power", bytes.NewReader([]byte(`{"power":50}`)))
	reqP.Header.Set("Origin", origin)
	reqP.Header.Set(csrfHeaderName, csrf)
	respP, err := cli.Do(reqP)
	if err != nil {
		t.Fatal(err)
	}
	_ = respP.Body.Close()
	if respP.StatusCode != http.StatusConflict {
		t.Fatalf("expected 409 for power while idle, got %d", respP.StatusCode)
	}

	// POST /api/v1/search/priority: invalid -> 400, valid while idle -> 409.
	reqPrBad, _ := http.NewRequest(http.MethodPost, base+"api/v1/search/priority", bytes.NewReader([]byte(`{"priority":"realtime"}`)))
	reqPrBad.Header.Set("Origin", origin)
	reqPrBad.Header.Set(csrfHeaderName, csrf)
	respPrBad, err := cli.Do(reqPrBad)
	if err != nil {
		t.Fatal(err)
	}
	_ = respPrBad.Body.Close()
	if respPrBad.StatusCode != http.StatusBadRequest {
		t.Fatalf("expected 400 for invalid priority, got %d", respPrBad.StatusCode)
	}
	reqPrIdle, _ := http.NewRequest(http.MethodPost, base+"api/v1/search/priority", bytes.NewReader([]byte(`{"priority":"above"}`)))
	reqPrIdle.Header.Set("Origin", origin)
	reqPrIdle.Header.Set(csrfHeaderName, csrf)
	respPrIdle, err := cli.Do(reqPrIdle)
	if err != nil {
		t.Fatal(err)
	}
	_ = respPrIdle.Body.Close()
	if respPrIdle.StatusCode != http.StatusConflict {
		t.Fatalf("expected 409 for priority while idle, got %d", respPrIdle.StatusCode)
	}

	// POST /api/v1/search/targets: custom out_dir -> 400, empty -> 400, valid while idle -> 409.
	reqTBadOut, _ := http.NewRequest(http.MethodPost, base+"api/v1/search/targets", bytes.NewReader([]byte(`{"targets":[{"label":"A","suffixes":["TON"],"out_dir":"D:/evil"}]}`)))
	reqTBadOut.Header.Set("Origin", origin)
	reqTBadOut.Header.Set(csrfHeaderName, csrf)
	respTBadOut, err := cli.Do(reqTBadOut)
	if err != nil {
		t.Fatal(err)
	}
	_ = respTBadOut.Body.Close()
	if respTBadOut.StatusCode != http.StatusBadRequest {
		t.Fatalf("expected 400 for custom out_dir on live targets, got %d", respTBadOut.StatusCode)
	}
	reqTEmpty, _ := http.NewRequest(http.MethodPost, base+"api/v1/search/targets", bytes.NewReader([]byte(`{"targets":[]}`)))
	reqTEmpty.Header.Set("Origin", origin)
	reqTEmpty.Header.Set(csrfHeaderName, csrf)
	respTEmpty, err := cli.Do(reqTEmpty)
	if err != nil {
		t.Fatal(err)
	}
	_ = respTEmpty.Body.Close()
	if respTEmpty.StatusCode != http.StatusBadRequest {
		t.Fatalf("expected 400 for empty targets, got %d", respTEmpty.StatusCode)
	}
	reqTIdle, _ := http.NewRequest(http.MethodPost, base+"api/v1/search/targets", bytes.NewReader([]byte(`{"targets":[{"label":"A","suffixes":["TON"],"count":1}]}`)))
	reqTIdle.Header.Set("Origin", origin)
	reqTIdle.Header.Set(csrfHeaderName, csrf)
	respTIdle, err := cli.Do(reqTIdle)
	if err != nil {
		t.Fatal(err)
	}
	_ = respTIdle.Body.Close()
	if respTIdle.StatusCode != http.StatusConflict {
		t.Fatalf("expected 409 for live targets while idle, got %d", respTIdle.StatusCode)
	}

	// POST /api/v1/settings/profiles/delete removes the profile cleanly.
	delBody, _ := json.Marshal(map[string]string{"key": prof.Key})
	reqD, _ := http.NewRequest(http.MethodPost, base+"api/v1/settings/profiles/delete", bytes.NewReader(delBody))
	reqD.Header.Set("Origin", origin)
	reqD.Header.Set(csrfHeaderName, csrf)
	respD, err := cli.Do(reqD)
	if err != nil {
		t.Fatal(err)
	}
	defer respD.Body.Close()
	if respD.StatusCode != http.StatusOK {
		t.Fatalf("expected 200 for profile delete, got %d", respD.StatusCode)
	}
	var updated config.Settings
	if err := json.NewDecoder(respD.Body).Decode(&updated); err != nil {
		t.Fatal(err)
	}
	if len(updated.BenchProfiles) != 0 {
		t.Fatalf("expected 0 bench profiles after delete, got %+v", updated.BenchProfiles)
	}
}

func TestLogsSessionsAndValidation(t *testing.T) {
	root := t.TempDir()
	logsDir := filepath.Join(root, "logs")
	if err := os.MkdirAll(logsDir, 0o700); err != nil {
		t.Fatal(err)
	}
	f1 := filepath.Join(logsDir, "ui-20260520T100000Z-aaaa.log")
	f2 := filepath.Join(logsDir, "ui-20260521T120000Z-bbbb.log")
	if err := os.WriteFile(f1, []byte("old line 1\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(f2, []byte("new line 1\nnew line 2\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	tOld := time.Now().Add(-2 * time.Hour)
	_ = os.Chtimes(f1, tOld, tOld)

	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	jar, _ := cookiejar.New(nil)
	noRedir := &http.Client{Jar: jar, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	rb, err := noRedir.Get(srv.BootstrapURL())
	if err != nil {
		t.Fatal(err)
	}
	_ = rb.Body.Close()
	cli := &http.Client{Jar: jar}
	base := srv.BaseURL()

	// Default GET /api/v1/logs returns sessions newest-first and loads newest log when idle.
	r1, err := cli.Get(base + "api/v1/logs")
	if err != nil {
		t.Fatal(err)
	}
	var resp1 struct {
		SelectedFile string           `json:"selected_file"`
		Sessions     []logSessionInfo `json:"sessions"`
		Lines        []string         `json:"lines"`
	}
	if err := json.NewDecoder(r1.Body).Decode(&resp1); err != nil {
		t.Fatal(err)
	}
	_ = r1.Body.Close()
	if r1.StatusCode != http.StatusOK || len(resp1.Sessions) != 2 || resp1.SelectedFile != "ui-20260521T120000Z-bbbb.log" || len(resp1.Lines) != 2 {
		t.Fatalf("unexpected default logs response: status=%d resp=%+v", r1.StatusCode, resp1)
	}

	// Selecting an older session by basename works.
	r2, err := cli.Get(base + "api/v1/logs?file=ui-20260520T100000Z-aaaa.log")
	if err != nil {
		t.Fatal(err)
	}
	var resp2 struct {
		SelectedFile string   `json:"selected_file"`
		Lines        []string `json:"lines"`
	}
	if err := json.NewDecoder(r2.Body).Decode(&resp2); err != nil {
		t.Fatal(err)
	}
	_ = r2.Body.Close()
	if r2.StatusCode != http.StatusOK || resp2.SelectedFile != "ui-20260520T100000Z-aaaa.log" || len(resp2.Lines) != 1 || resp2.Lines[0] != "old line 1" {
		t.Fatalf("unexpected older session response: status=%d resp=%+v", r2.StatusCode, resp2)
	}

	// Path traversal, non-session filenames, colons (Windows ADS), and control chars must return 400.
	for _, bad := range []string{
		"../config/settings.json",
		"other.log",
		"ui-bad/file.log",
		"ui-20260520T100000Z-aaaa.log:ads",
		"ui-foo:bar.log",
		"ui-ctrl\x1b.log",
		"ui-ctrl\x00.log",
		"ui-ctrl\x7f.log",
	} {
		rbBad, err := cli.Get(base + "api/v1/logs?file=" + url.QueryEscape(bad))
		if err != nil {
			t.Fatal(err)
		}
		_ = rbBad.Body.Close()
		if rbBad.StatusCode != http.StatusBadRequest {
			t.Fatalf("bad log file %q: got %d, want 400", bad, rbBad.StatusCode)
		}
	}
}

func TestSearchStartRejectsClientSuppliedPaths(t *testing.T) {
	root := t.TempDir()
	existingJob := filepath.Join(root, "data", "jobs", "job-keep")
	if err := os.MkdirAll(existingJob, 0o700); err != nil {
		t.Fatal(err)
	}
	existingCP := filepath.Join(existingJob, "job.checkpoint")
	if err := os.WriteFile(existingCP, []byte("keep\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	lockFile := filepath.Join(root, "data", "locks", "gpu-0123456789abcdef0123456789abcdef.lock")

	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	cases := []struct {
		name string
		spec search.SearchSpec
	}{
		{
			name: "out_dir_new_job",
			spec: search.SearchSpec{
				Power: 65, OutDir: filepath.Join(root, "data", "jobs", "job-custom-new"),
				Targets: []search.TargetSpec{{Suffixes: []string{"TON"}}},
			},
		},
		{
			name: "checkpoint_path_new_job",
			spec: search.SearchSpec{
				Power: 65, CheckpointPath: filepath.Join(root, "data", "jobs", "job-custom-new", "job.checkpoint"),
				Targets: []search.TargetSpec{{Suffixes: []string{"TON"}}},
			},
		},
		{
			name: "out_dir_locks",
			spec: search.SearchSpec{
				Power: 65, OutDir: filepath.Join(root, "data", "locks"),
				Targets: []search.TargetSpec{{Suffixes: []string{"TON"}}},
			},
		},
		{
			name: "checkpoint_path_locks",
			spec: search.SearchSpec{
				Power: 65, CheckpointPath: lockFile,
				Targets: []search.TargetSpec{{Suffixes: []string{"TON"}}},
			},
		},
		{
			name: "checkpoint_path_existing_job",
			spec: search.SearchSpec{
				Power: 65, CheckpointPath: existingCP,
				Targets: []search.TargetSpec{{Suffixes: []string{"TON"}}},
			},
		},
		{
			name: "resume_file_on_start",
			spec: search.SearchSpec{
				Power: 65, ResumeFile: existingCP,
				Targets: []search.TargetSpec{{Suffixes: []string{"TON"}}},
			},
		},
		{
			name: "target_out_dir",
			spec: search.SearchSpec{
				Power: 65,
				Targets: []search.TargetSpec{{
					Suffixes: []string{"TON"},
					OutDir:   existingJob,
				}},
			},
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			b, _ := json.Marshal(tc.spec)
			req, _ := http.NewRequest(http.MethodPost, base+"api/v1/search/start", bytes.NewReader(b))
			req.Header.Set("Origin", origin)
			req.Header.Set(csrfHeaderName, csrf)
			resp, err := cli.Do(req)
			if err != nil {
				t.Fatal(err)
			}
			_ = resp.Body.Close()
			if resp.StatusCode != http.StatusBadRequest {
				t.Fatalf("%s: got status %d, want 400", tc.name, resp.StatusCode)
			}
		})
	}

	// Resuming a top-level file directly inside data/jobs/ must be rejected (container dir cannot become jobDir).
	topLevelCP := filepath.Join(root, "data", "jobs", "job.checkpoint")
	if err := os.WriteFile(topLevelCP, []byte("format = gramvanity-checkpoint\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	resBody, _ := json.Marshal(map[string]any{"checkpoint": topLevelCP, "power": 65})
	reqTop, _ := http.NewRequest(http.MethodPost, base+"api/v1/jobs/resume", bytes.NewReader(resBody))
	reqTop.Header.Set("Origin", origin)
	reqTop.Header.Set(csrfHeaderName, csrf)
	respTop, err := cli.Do(reqTop)
	if err != nil {
		t.Fatal(err)
	}
	_ = respTop.Body.Close()
	if respTop.StatusCode != http.StatusBadRequest {
		t.Fatalf("resume top-level container checkpoint: got status %d, want 400", respTop.StatusCode)
	}
}

func TestMultiInstanceCookieIsolationAndOriginHostGuards(t *testing.T) {
	newSrv := func() *Server {
		root := t.TempDir()
		lid, _ := lock.GenerateLaunchID()
		sup, err := search.NewSupervisor(root, "", lid, 0)
		if err != nil {
			t.Fatal(err)
		}
		srv, err := New(Config{
			AppRoot:    root,
			Supervisor: sup,
			WebFS: fstest.MapFS{
				"index.html": &fstest.MapFile{Data: []byte("ok")},
				"app.js":     &fstest.MapFile{Data: []byte("console.log('ok')")},
			},
			Version: "test",
		})
		if err != nil {
			t.Fatal(err)
		}
		go func() { _ = srv.Serve() }()
		return srv
	}

	s1 := newSrv()
	defer func() { _ = s1.Close() }()
	s2 := newSrv()
	defer func() { _ = s2.Close() }()

	// Shared cookie jar simulates one browser opening two --instance sidecars on 127.0.0.1.
	sharedJar, _ := cookiejar.New(nil)
	cli1, csrf1 := testBootstrapAuth(t, s1, sharedJar)
	cli2, csrf2 := testBootstrapAuth(t, s2, sharedJar)
	if csrf1 == csrf2 {
		t.Fatal("expected distinct CSRF tokens per instance")
	}

	// Instance 1 must still be authenticated after Instance 2 sets its session cookie.
	r1, err := cli1.Get(s1.BaseURL() + "api/v1/status")
	if err != nil {
		t.Fatal(err)
	}
	_ = r1.Body.Close()
	if r1.StatusCode != http.StatusOK {
		t.Fatalf("instance 1 session clobbered by instance 2: got %d, want 200", r1.StatusCode)
	}

	// Instance 2 CSRF token must be rejected by Instance 1 (403).
	reqCross, _ := http.NewRequest(http.MethodPost, s1.BaseURL()+"api/v1/search/stop", nil)
	reqCross.Header.Set("Origin", strings.TrimRight(s1.BaseURL(), "/"))
	reqCross.Header.Set(csrfHeaderName, csrf2)
	rCross, err := cli1.Do(reqCross)
	if err != nil {
		t.Fatal(err)
	}
	_ = rCross.Body.Close()
	if rCross.StatusCode != http.StatusForbidden {
		t.Fatalf("cross-instance CSRF: got %d, want 403", rCross.StatusCode)
	}

	// Mismatched-port Origin, Host/Origin mismatch (127.0.0.1 vs localhost), and Origin: null must be rejected (403).
	for _, badOrigin := range []string{"null", strings.TrimRight(s2.BaseURL(), "/"), fmt.Sprintf("http://localhost:%d", s1.Port())} {
		reqBadO, _ := http.NewRequest(http.MethodPost, s1.BaseURL()+"api/v1/search/stop", nil)
		reqBadO.Header.Set("Origin", badOrigin)
		reqBadO.Header.Set(csrfHeaderName, csrf1)
		rBadO, err := cli1.Do(reqBadO)
		if err != nil {
			t.Fatal(err)
		}
		_ = rBadO.Body.Close()
		if rBadO.StatusCode != http.StatusForbidden {
			t.Fatalf("bad Origin %q on POST: got %d, want 403", badOrigin, rBadO.StatusCode)
		}
		// Cross-port / mismatched Origin must also be rejected on GET (e.g. /api/v1/auth/csrf).
		reqBadGet, _ := http.NewRequest(http.MethodGet, s1.BaseURL()+"api/v1/auth/csrf", nil)
		reqBadGet.Header.Set("Origin", badOrigin)
		rBadGet, err := cli1.Do(reqBadGet)
		if err != nil {
			t.Fatal(err)
		}
		_ = rBadGet.Body.Close()
		if rBadGet.StatusCode != http.StatusForbidden {
			t.Fatalf("bad Origin %q on GET /api/v1/auth/csrf: got %d, want 403", badOrigin, rBadGet.StatusCode)
		}
	}

	// IPv6 [::1]:<port> Host must be rejected (403).
	reqIPv6, _ := http.NewRequest(http.MethodGet, s1.BaseURL()+"api/v1/status", nil)
	reqIPv6.Host = fmt.Sprintf("[::1]:%d", s1.Port())
	rIPv6, err := cli1.Do(reqIPv6)
	if err != nil {
		t.Fatal(err)
	}
	_ = rIPv6.Body.Close()
	if rIPv6.StatusCode != http.StatusForbidden {
		t.Fatalf("IPv6 Host header: got %d, want 403", rIPv6.StatusCode)
	}

	// Unauthenticated SSE, CSRF endpoint, and static /app.js must return 401.
	for _, p := range []string{"api/v1/events", "api/v1/auth/csrf", "app.js"} {
		ru, err := http.Get(s2.BaseURL() + p)
		if err != nil {
			t.Fatal(err)
		}
		_ = ru.Body.Close()
		if ru.StatusCode != http.StatusUnauthorized {
			t.Fatalf("unauthenticated GET /%s: got %d, want 401", p, ru.StatusCode)
		}
	}
	_ = cli2

	// Close() before Serve() must release the bound TCP listener.
	root3 := t.TempDir()
	lid3, _ := lock.GenerateLaunchID()
	sup3, err := search.NewSupervisor(root3, "", lid3, 0)
	if err != nil {
		t.Fatal(err)
	}
	s3, err := New(Config{
		AppRoot:    root3,
		Supervisor: sup3,
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	boundPort := s3.Port()
	if err := s3.Close(); err != nil {
		t.Fatalf("Close before Serve: %v", err)
	}
	ln, err := net.Listen("tcp", fmt.Sprintf("127.0.0.1:%d", boundPort))
	if err != nil {
		t.Fatalf("listener leaked after Close() before Serve(): %v", err)
	}
	_ = ln.Close()
}

func TestRateLimitsAndConcurrencyGuards(t *testing.T) {
	root := t.TempDir()
	jobDir := filepath.Join(root, "data", "jobs", "job-act")
	if err := os.MkdirAll(jobDir, 0o700); err != nil {
		t.Fatal(err)
	}
	ckpt := filepath.Join(jobDir, "job.checkpoint")
	if err := os.WriteFile(ckpt, []byte("format = gramvanity-checkpoint\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	verifierDir := filepath.Join(root, "verify-go")
	if err := os.MkdirAll(verifierDir, 0o700); err != nil {
		t.Fatal(err)
	}
	vName := "w5addr"
	if runtime.GOOS == "windows" {
		vName += ".exe"
	}
	if err := os.WriteFile(filepath.Join(verifierDir, vName), []byte("stub"), 0o700); err != nil {
		t.Fatal(err)
	}

	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		Client:     &search.Client{BinPath: "stub"},
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	post := func(path string, payload any) *http.Response {
		b, _ := json.Marshal(payload)
		req, _ := http.NewRequest(http.MethodPost, base+path, bytes.NewReader(b))
		req.Header.Set("Origin", origin)
		req.Header.Set(csrfHeaderName, csrf)
		resp, err := cli.Do(req)
		if err != nil {
			t.Fatalf("POST %s: %v", path, err)
		}
		return resp
	}

	// 1. open-folder rate limit (5 per 10s -> 6th returns 429; use invalid path so OS file manager is never spawned).
	gotOpen429 := false
	for i := 0; i < 7; i++ {
		r := post("api/v1/open-folder", map[string]string{"path": filepath.Join(root, "config")})
		_ = r.Body.Close()
		if r.StatusCode == http.StatusTooManyRequests {
			gotOpen429 = true
			break
		}
	}
	if !gotOpen429 {
		t.Fatal("expected 429 on /api/v1/open-folder after exceeding rate limit")
	}

	// 2. doctor & selftest concurrency guards return 409 when already running.
	srv.mu.Lock()
	srv.doctorRunning = true
	srv.mu.Unlock()
	rDocBusy := post("api/v1/diagnostics/doctor", nil)
	_ = rDocBusy.Body.Close()
	srv.mu.Lock()
	srv.doctorRunning = false
	srv.mu.Unlock()
	if rDocBusy.StatusCode != http.StatusConflict {
		t.Fatalf("concurrent doctor: got %d, want 409", rDocBusy.StatusCode)
	}

	srv.mu.Lock()
	srv.selftestRunning = true
	srv.mu.Unlock()
	rST := post("api/v1/diagnostics/selftest", nil)
	_ = rST.Body.Close()
	srv.mu.Lock()
	srv.selftestRunning = false
	srv.mu.Unlock()
	if rST.StatusCode != http.StatusConflict {
		t.Fatalf("concurrent selftest: got %d, want 409", rST.StatusCode)
	}

	// 2b. End-to-end parallel selftest requests using a short-sleeping stub verify 200 + 409 + defer release under -race.
	stubSrc := filepath.Join(t.TempDir(), "slowstub.go")
	stubBin := filepath.Join(t.TempDir(), "slowstub")
	if runtime.GOOS == "windows" {
		stubBin += ".exe"
	}
	if err := os.WriteFile(stubSrc, []byte("package main\nimport (\"fmt\"; \"time\")\nfunc main(){ time.Sleep(250*time.Millisecond); fmt.Println(\"ok\") }\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	if out, err := exec.Command("go", "build", "-o", stubBin, stubSrc).CombinedOutput(); err != nil {
		t.Fatalf("build slowstub: %v\n%s", err, string(out))
	}
	srv.client = &search.Client{BinPath: stubBin}
	chST := make(chan int, 2)
	for i := 0; i < 2; i++ {
		go func() {
			r := post("api/v1/diagnostics/selftest", nil)
			_ = r.Body.Close()
			chST <- r.StatusCode
		}()
	}
	c1, c2 := <-chST, <-chST
	if !((c1 == http.StatusOK && c2 == http.StatusConflict) || (c1 == http.StatusConflict && c2 == http.StatusOK)) {
		t.Fatalf("parallel selftest statuses = (%d, %d), want one 200 and one 409", c1, c2)
	}
	// After both finish, defer must have released selftestRunning so a follow-up succeeds.
	rSTAfter := post("api/v1/diagnostics/selftest", nil)
	_ = rSTAfter.Body.Close()
	if rSTAfter.StatusCode != http.StatusOK {
		t.Fatalf("post-parallel selftest: got %d, want 200", rSTAfter.StatusCode)
	}
	srv.client = &search.Client{BinPath: "stub"}

	// 3. activate concurrency guard returns 409 when already running.
	srv.mu.Lock()
	srv.activateRunning = true
	srv.mu.Unlock()
	rActBusy := post("api/v1/activate", map[string]string{"checkpoint": ckpt, "index": "0", "action": "check"})
	_ = rActBusy.Body.Close()
	srv.mu.Lock()
	srv.activateRunning = false
	srv.mu.Unlock()
	if rActBusy.StatusCode != http.StatusConflict {
		t.Fatalf("concurrent activate: got %d, want 409", rActBusy.StatusCode)
	}

	// 4. activate rate limit (10/min -> exceeds and returns 429).
	gotAct429 := false
	for i := 0; i < 12; i++ {
		r := post("api/v1/activate", map[string]string{"checkpoint": filepath.Join(root, "config", "x"), "index": "0", "action": "check"})
		_ = r.Body.Close()
		if r.StatusCode == http.StatusTooManyRequests {
			gotAct429 = true
			break
		}
	}
	if !gotAct429 {
		t.Fatal("expected 429 on /api/v1/activate after exceeding rate limit")
	}
}

func TestMintBootstrapURLSingleUseAndCap(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	// Consume the initial bootstrap URL first.
	_, _ = testBootstrapAuth(t, srv, nil)

	// Mint a fresh URL (simulating Tray "Open" after browser restart with a brand new empty cookie jar).
	minted := srv.MintBootstrapURL()
	if minted == srv.BootstrapURL() || !strings.Contains(minted, "?t=") {
		t.Fatalf("unexpected minted URL: %q", minted)
	}
	jar2, _ := cookiejar.New(nil)
	noRedir := &http.Client{Jar: jar2, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	r1, err := noRedir.Get(minted)
	if err != nil {
		t.Fatal(err)
	}
	_ = r1.Body.Close()
	if r1.StatusCode != http.StatusFound {
		t.Fatalf("minted bootstrap exchange: got %d, want 302", r1.StatusCode)
	}
	// Replay of minted URL must fail (single-use).
	rReplay, err := noRedir.Get(minted)
	if err != nil {
		t.Fatal(err)
	}
	_ = rReplay.Body.Close()
	if rReplay.StatusCode != http.StatusUnauthorized {
		t.Fatalf("minted bootstrap replay: got %d, want 401", rReplay.StatusCode)
	}

	// Minting > 8 tokens evicts the oldest token so memory stays bounded.
	first := srv.MintBootstrapURL()
	for i := 0; i < 8; i++ {
		_ = srv.MintBootstrapURL()
	}
	rEvicted, err := noRedir.Get(first)
	if err != nil {
		t.Fatal(err)
	}
	_ = rEvicted.Body.Close()
	if rEvicted.StatusCode != http.StatusUnauthorized {
		t.Fatalf("evicted oldest bootstrap token: got %d, want 401", rEvicted.StatusCode)
	}
}

func TestResumePriorityValidation(t *testing.T) {
	root := t.TempDir()
	jobDir := filepath.Join(root, "data", "jobs", "job-resume-prio")
	if err := os.MkdirAll(jobDir, 0o700); err != nil {
		t.Fatal(err)
	}
	ckpt := filepath.Join(jobDir, "job.checkpoint")
	if err := os.WriteFile(ckpt, []byte("stub"), 0o600); err != nil {
		t.Fatal(err)
	}
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	body, _ := json.Marshal(map[string]any{"checkpoint": ckpt, "priority": "realtime"})
	req, _ := http.NewRequest(http.MethodPost, base+"api/v1/jobs/resume", bytes.NewReader(body))
	req.Header.Set("Origin", origin)
	req.Header.Set(csrfHeaderName, csrf)
	resp, err := cli.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusBadRequest {
		t.Fatalf("resume with priority=realtime: got %d, want 400", resp.StatusCode)
	}
}

func TestMultiLanguageSettingsAndEngineNormalization(t *testing.T) {
	// 1. Unit check for normalizeEngineLang helper.
	if got := normalizeEngineLang(""); got != "" {
		t.Fatalf("normalizeEngineLang(\"\") = %q, want \"\"", got)
	}
	if got := normalizeEngineLang("ru"); got != "ru" {
		t.Fatalf("normalizeEngineLang(\"ru\") = %q, want \"ru\"", got)
	}
	for _, code := range []string{"en", "uk", "zh-CN", "es", "tr", "pt-BR", "fa", "ar"} {
		if got := normalizeEngineLang(code); got != "en" {
			t.Fatalf("normalizeEngineLang(%q) = %q, want \"en\"", code, got)
		}
	}
	if got := normalizeEngineLang("xx-YY"); got != "xx-YY" {
		t.Fatalf("normalizeEngineLang(\"xx-YY\") = %q, want passthrough \"xx-YY\"", got)
	}

	// 2. HTTP tests: PUT /api/v1/settings accepts all 9 UI locales and rejects invalid ones;
	// /api/v1/search/start & /api/v1/jobs/resume normalize valid UI locales (no "unsupported lang")
	// while still rejecting unknown codes with 400.
	root := t.TempDir()
	jobDir := filepath.Join(root, "data", "jobs", "job-lang-resume")
	if err := os.MkdirAll(jobDir, 0o700); err != nil {
		t.Fatal(err)
	}
	ckpt := filepath.Join(jobDir, "job.checkpoint")
	if err := os.WriteFile(ckpt, []byte("stub"), 0o600); err != nil {
		t.Fatal(err)
	}
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	store := config.NewStore(root)
	srv, err := New(Config{
		AppRoot:     root,
		Supervisor:  sup,
		ConfigStore: store,
		WebFS:       fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:     "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimRight(base, "/")

	allLangs := []string{"en", "ru", "uk", "zh-CN", "es", "tr", "pt-BR", "fa", "ar"}
	for _, code := range allLangs {
		cfg := config.DefaultSettings()
		cfg.Lang = code
		raw, _ := json.Marshal(cfg)
		req, _ := http.NewRequest(http.MethodPut, base+"api/v1/settings", bytes.NewReader(raw))
		req.Header.Set("Origin", origin)
		req.Header.Set(csrfHeaderName, csrf)
		resp, err := cli.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		var saved config.Settings
		_ = json.NewDecoder(resp.Body).Decode(&saved)
		_ = resp.Body.Close()
		if resp.StatusCode != http.StatusOK || saved.Lang != code {
			t.Fatalf("PUT settings lang=%q: status=%d saved.Lang=%q", code, resp.StatusCode, saved.Lang)
		}
	}
	badCfg := config.DefaultSettings()
	badCfg.Lang = "xx-YY"
	rawBad, _ := json.Marshal(badCfg)
	reqBad, _ := http.NewRequest(http.MethodPut, base+"api/v1/settings", bytes.NewReader(rawBad))
	reqBad.Header.Set("Origin", origin)
	reqBad.Header.Set(csrfHeaderName, csrf)
	respBad, err := cli.Do(reqBad)
	if err != nil {
		t.Fatal(err)
	}
	_ = respBad.Body.Close()
	if respBad.StatusCode != http.StatusBadRequest {
		t.Fatalf("PUT settings lang=xx-YY: got %d, want 400", respBad.StatusCode)
	}

	// /api/v1/search/start: "fa" normalizes to "en" (does not fail with "unsupported lang");
	// "xx-YY" fails with 400 "unsupported lang".
	for _, tc := range []struct {
		lang       string
		wantUnsupp bool
	}{
		{lang: "fa", wantUnsupp: false},
		{lang: "zh-CN", wantUnsupp: false},
		{lang: "xx-YY", wantUnsupp: true},
	} {
		payload, _ := json.Marshal(map[string]any{
			"mode":    "tg-wallet",
			"form":    "uq",
			"net":     "mainnet",
			"power":   65,
			"lang":    tc.lang,
			"targets": []map[string]any{{"suffixes": []string{"TON"}, "count": 1}},
		})
		req, _ := http.NewRequest(http.MethodPost, base+"api/v1/search/start", bytes.NewReader(payload))
		req.Header.Set("Origin", origin)
		req.Header.Set(csrfHeaderName, csrf)
		resp, err := cli.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		var errBody map[string]any
		_ = json.NewDecoder(resp.Body).Decode(&errBody)
		_ = resp.Body.Close()
		errStr, _ := errBody["error"].(string)
		hasUnsupp := strings.Contains(errStr, "unsupported lang")
		if hasUnsupp != tc.wantUnsupp {
			t.Fatalf("start lang=%q: status=%d error=%q wantUnsupp=%v", tc.lang, resp.StatusCode, errStr, tc.wantUnsupp)
		}
	}

	// /api/v1/jobs/resume: "uk" normalizes to "en"; "xx-YY" fails with "unsupported lang".
	for _, tc := range []struct {
		lang       string
		wantUnsupp bool
	}{
		{lang: "uk", wantUnsupp: false},
		{lang: "xx-YY", wantUnsupp: true},
	} {
		payload, _ := json.Marshal(map[string]any{
			"checkpoint": ckpt,
			"power":      65,
			"lang":       tc.lang,
		})
		req, _ := http.NewRequest(http.MethodPost, base+"api/v1/jobs/resume", bytes.NewReader(payload))
		req.Header.Set("Origin", origin)
		req.Header.Set(csrfHeaderName, csrf)
		resp, err := cli.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		var errBody map[string]any
		_ = json.NewDecoder(resp.Body).Decode(&errBody)
		_ = resp.Body.Close()
		errStr, _ := errBody["error"].(string)
		hasUnsupp := strings.Contains(errStr, "unsupported lang")
		if hasUnsupp != tc.wantUnsupp {
			t.Fatalf("resume lang=%q: status=%d error=%q wantUnsupp=%v", tc.lang, resp.StatusCode, errStr, tc.wantUnsupp)
		}
	}
}

func TestSSEClientCapAndUITargetsOutDirRejected(t *testing.T) {
	root := t.TempDir()
	lid, _ := lock.GenerateLaunchID()
	sup, err := search.NewSupervisor(root, "", lid, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer sup.Shutdown()

	srv, err := New(Config{
		AppRoot:    root,
		Supervisor: sup,
		WebFS:      fstest.MapFS{"index.html": &fstest.MapFile{Data: []byte("ok")}},
		Version:    "test",
	})
	if err != nil {
		t.Fatal(err)
	}
	go func() { _ = srv.Serve() }()
	defer func() { _ = srv.Close() }()

	cli, csrf := testBootstrapAuth(t, srv, nil)
	base := srv.BaseURL()
	origin := strings.TrimSuffix(base, "/")

	// 1. SSE client cap: when sseClients == maxSSEClients, next GET /api/v1/events returns 429.
	srv.sseClients.Store(maxSSEClients)
	respSSE, err := cli.Get(base + "api/v1/events")
	srv.sseClients.Store(0)
	if err != nil {
		t.Fatal(err)
	}
	_ = respSSE.Body.Close()
	if respSSE.StatusCode != http.StatusTooManyRequests {
		t.Fatalf("SSE over cap status = %d, want 429", respSSE.StatusCode)
	}

	// 2. ui_targets[0].out_dir must be rejected on /api/v1/search/start.
	payload, _ := json.Marshal(map[string]any{
		"mode":       "tg-wallet",
		"form":       "uq",
		"net":        "mainnet",
		"power":      65,
		"targets":    []map[string]any{{"suffixes": []string{"gram"}, "count": 1}},
		"ui_targets": []map[string]any{{"suffixes": []string{"gram"}, "count": 1, "out_dir": "C:/tmp/escape"}},
	})
	req, _ := http.NewRequest(http.MethodPost, base+"api/v1/search/start", bytes.NewReader(payload))
	req.Header.Set("Origin", origin)
	req.Header.Set(csrfHeaderName, csrf)
	resp, err := cli.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	_ = resp.Body.Close()
	if resp.StatusCode != http.StatusBadRequest {
		t.Fatalf("ui_targets with out_dir status = %d, want 400", resp.StatusCode)
	}

	// 3. resolveLogSessionPath must reject non-regular files (e.g. a directory named ui-fake.log).
	logsDir := filepath.Join(root, "logs")
	if err := os.MkdirAll(filepath.Join(logsDir, "ui-fake-dir.log"), 0o700); err != nil {
		t.Fatal(err)
	}
	if _, code, err := srv.resolveLogSessionPath("ui-fake-dir.log"); err == nil || code != http.StatusBadRequest {
		t.Fatalf("resolveLogSessionPath(dir): code=%d err=%v, want 400 error", code, err)
	}
}
