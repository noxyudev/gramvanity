package httpapi

import (
	"bytes"
	"encoding/json"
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
	if csp := respBoot.Header.Get("Content-Security-Policy"); !strings.Contains(csp, "default-src 'self'") {
		t.Fatalf("missing strict CSP: %q", csp)
	}
	if rp := respBoot.Header.Get("Referrer-Policy"); rp != "no-referrer" {
		t.Fatalf("Referrer-Policy=%q, want no-referrer", rp)
	}
	var gotCookie *http.Cookie
	var gotCSRFCookie *http.Cookie
	for _, c := range respBoot.Cookies() {
		if c.Name == sessionCookieName {
			gotCookie = c
		}
		if c.Name == csrfCookieName {
			gotCSRFCookie = c
		}
	}
	if gotCookie == nil || !gotCookie.HttpOnly || gotCookie.SameSite != http.SameSiteStrictMode {
		t.Fatalf("invalid session cookie: %+v", gotCookie)
	}
	if gotCSRFCookie == nil || gotCSRFCookie.Value == "" || gotCSRFCookie.SameSite != http.SameSiteStrictMode {
		t.Fatalf("invalid csrf cookie: %+v", gotCSRFCookie)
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

	// 5. Session cookie grants access to /api/v1/status.
	authedClient := &http.Client{Jar: jar}
	respOK, err := authedClient.Get(baseURL + "api/v1/status")
	if err != nil {
		t.Fatal(err)
	}
	_ = respOK.Body.Close()
	if respOK.StatusCode != http.StatusOK {
		t.Fatalf("authenticated /api/v1/status: got %d, want 200", respOK.StatusCode)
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
	reqGoodOrigin.Header.Set(csrfHeaderName, gotCSRFCookie.Value)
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

	jar, _ := cookiejar.New(nil)
	noRedir := &http.Client{Jar: jar, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	rb, err := noRedir.Get(srv.BootstrapURL())
	if err != nil {
		t.Fatal(err)
	}
	_ = rb.Body.Close()
	var csrf string
	for _, c := range rb.Cookies() {
		if c.Name == csrfCookieName {
			csrf = c.Value
		}
	}
	cli := &http.Client{Jar: jar}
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

	// PUT /api/v1/settings updates atomically.
	got.Lang = "ru"
	got.DefaultPower = 85
	b, _ := json.Marshal(got)
	reqPut, _ := http.NewRequest(http.MethodPut, base+"api/v1/settings", bytes.NewReader(b))
	reqPut.Header.Set("Origin", origin)
	reqPut.Header.Set(csrfHeaderName, csrf)
	r2, err := cli.Do(reqPut)
	if err != nil {
		t.Fatal(err)
	}
	_ = r2.Body.Close()
	if r2.StatusCode != http.StatusOK {
		t.Fatalf("PUT /api/v1/settings: got %d, want 200", r2.StatusCode)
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

	jar, _ := cookiejar.New(nil)
	noRedir := &http.Client{Jar: jar, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	rb, err := noRedir.Get(srv.BootstrapURL())
	if err != nil {
		t.Fatal(err)
	}
	_ = rb.Body.Close()
	var csrf string
	for _, c := range rb.Cookies() {
		if c.Name == csrfCookieName {
			csrf = c.Value
		}
	}
	cli := &http.Client{Jar: jar}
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

	jar, _ := cookiejar.New(nil)
	noRedir := &http.Client{Jar: jar, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	rb, err := noRedir.Get(srv.BootstrapURL())
	if err != nil {
		t.Fatal(err)
	}
	_ = rb.Body.Close()
	var csrf string
	for _, c := range rb.Cookies() {
		if c.Name == csrfCookieName {
			csrf = c.Value
		}
	}
	cli := &http.Client{Jar: jar}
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

	// 2. Traversal outside data/ or results/ must be rejected (400).
	rTrav := post("api/v1/reveal", map[string]string{"checkpoint": filepath.Join(root, "config", "settings.json"), "index": "0"})
	_ = rTrav.Body.Close()
	if rTrav.StatusCode != http.StatusBadRequest {
		t.Fatalf("reveal traversal: got %d, want 400", rTrav.StatusCode)
	}

	// 3. Open-folder traversal outside data/ or results/ must be rejected (400).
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

	jar, _ := cookiejar.New(nil)
	noRedir := &http.Client{Jar: jar, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	rb, err := noRedir.Get(srv.BootstrapURL())
	if err != nil {
		t.Fatal(err)
	}
	_ = rb.Body.Close()
	var csrf string
	for _, c := range rb.Cookies() {
		if c.Name == csrfCookieName {
			csrf = c.Value
		}
	}
	cli := &http.Client{Jar: jar}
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

	jar, _ := cookiejar.New(nil)
	noRedir := &http.Client{Jar: jar, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	rb, err := noRedir.Get(srv.BootstrapURL())
	if err != nil {
		t.Fatal(err)
	}
	_ = rb.Body.Close()
	var csrf string
	for _, c := range rb.Cookies() {
		if c.Name == csrfCookieName {
			csrf = c.Value
		}
	}
	cli := &http.Client{Jar: jar}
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

	// 1. GET /api/v1/diagnostics/doctor
	rDoc, err := cli.Get(base + "api/v1/diagnostics/doctor")
	if err != nil {
		t.Fatal(err)
	}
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

	jar, _ := cookiejar.New(nil)
	noRedir := &http.Client{Jar: jar, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	rb, err := noRedir.Get(srv.BootstrapURL())
	if err != nil {
		t.Fatal(err)
	}
	_ = rb.Body.Close()
	var csrf string
	for _, c := range rb.Cookies() {
		if c.Name == csrfCookieName {
			csrf = c.Value
		}
	}
	cli := &http.Client{Jar: jar}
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
	name, ver, drv, eff := resolveDeviceForBackend(devs, 0, "auto")
	if name != devs[0].Name || eff != "cuda" || ver != "CUDA 13.1" || drv != "CUDA 13.1" {
		t.Fatalf("auto gpu: got (%q, %q, %q, %q)", name, ver, drv, eff)
	}

	// Explicit secondary backend on a dual-backend GPU must NOT attach CUDA version/driver_ver.
	name, ver, drv, eff = resolveDeviceForBackend(devs, 0, "opencl")
	if name != devs[0].Name || eff != "opencl" || ver != "" || drv != "" {
		t.Fatalf("opencl on dual-backend gpu: got (%q, %q, %q, %q), want empty version/driver", name, ver, drv, eff)
	}

	// Explicit cpu without device index remaps to Host CPU.
	name, ver, drv, eff = resolveDeviceForBackend(devs, 0, "cpu")
	if name != "Host CPU" || eff != "cpu" || drv != "" || ver != devs[1].Version {
		t.Fatalf("cpu remap: got (%q, %q, %q, %q)", name, ver, drv, eff)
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
}

func TestValidateDevicesBackend(t *testing.T) {
	devs := []search.DeviceInfo{
		{Index: 0, Name: "RTX", Type: "dgpu", Backend: "cuda", Backends: []string{"cuda", "opencl"}},
		{Index: 1, Name: "Host CPU", Type: "cpu", Backend: "cpu", Backends: []string{"cpu"}},
		{Index: 2, Name: "AMD GPU", Type: "igpu", Backend: "opencl", Backends: []string{"opencl"}},
	}
	// Mixed [0, 1] with auto is allowed.
	if err := validateDevicesBackend(devs, []int{0, 1}, "auto"); err != nil {
		t.Fatalf("mixed with auto: unexpected error: %v", err)
	}
	if err := validateDevicesBackend(devs, []int{0, 1}, ""); err != nil {
		t.Fatalf("mixed with empty backend: unexpected error: %v", err)
	}
	// Mixed [0, 1] with explicit cuda must fail (Host CPU does not support cuda).
	if err := validateDevicesBackend(devs, []int{0, 1}, "cuda"); err == nil {
		t.Fatalf("mixed [0, 1] with cuda: expected error, got nil")
	}
	// Homogeneous [0, 2] with opencl is allowed (both support opencl).
	if err := validateDevicesBackend(devs, []int{0, 2}, "opencl"); err != nil {
		t.Fatalf("[0, 2] with opencl: unexpected error: %v", err)
	}
	// Single device is not blocked by multi-device guard.
	if err := validateDevicesBackend(devs, []int{0}, "opencl"); err != nil {
		t.Fatalf("single device with opencl: unexpected error: %v", err)
	}
	// Unknown device index in multi-device explicit backend must fail.
	if err := validateDevicesBackend(devs, []int{0, 99}, "cuda"); err == nil {
		t.Fatalf("unknown device index 99: expected error, got nil")
	}
}
