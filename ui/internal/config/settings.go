// Package config manages atomic owner-only persistence of Control Center settings
// and benchmark speed profiles under <app_root>/config/.
package config

import (
	"encoding/json"
	"errors"
	"fmt"
	"math"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"time"

	"gramvanity/ui/internal/lock"
)

// BenchProfile stores a measured search rate keyed by GPU + OpenCL/driver + workload parameters
// (plan section 10.4).
type BenchProfile struct {
	Key        string  `json:"key"`
	GPU        string  `json:"gpu"`
	Backend    string  `json:"backend,omitempty"`
	Driver     string  `json:"driver,omitempty"`
	OpenCL     string  `json:"opencl,omitempty"`
	Mode       string  `json:"mode"`
	Form       string  `json:"form"`
	Power      int     `json:"power"`
	Threads    int     `json:"threads"`
	Device     int     `json:"device"`
	Verify     bool    `json:"verify"`
	Rate       float64 `json:"rate"`
	MeasuredAt string  `json:"measured_at"`
}

// BenchQuery specifies the parameters to match against saved benchmark profiles.
type BenchQuery struct {
	GPU     string
	Backend string
	Driver  string
	OpenCL  string
	Mode    string
	Form    string
	Power   int
	Threads int
	Device  int
	Verify  bool
}

func normalizeProfileBackend(b string) string {
	b = strings.TrimSpace(strings.ToLower(b))
	if b == "" {
		return "opencl"
	}
	return b
}

// ProfileKey builds the canonical benchmark profile key per plan section 10.4.
// Empty backends (legacy profiles saved before multi-backend support) normalize to "opencl"
// so CUDA and OpenCL measurements on the same physical card never mix.
func ProfileKey(q BenchQuery) string {
	return fmt.Sprintf("%s|%s|%s|%s|%s|%s|p%d|t%d|d%d|v%t",
		strings.TrimSpace(q.GPU),
		normalizeProfileBackend(q.Backend),
		strings.TrimSpace(q.Driver),
		strings.TrimSpace(q.OpenCL),
		q.Mode,
		q.Form,
		q.Power,
		q.Threads,
		q.Device,
		q.Verify,
	)
}

func profileCanonicalKey(p BenchProfile) string {
	return ProfileKey(BenchQuery{
		GPU:     p.GPU,
		Backend: p.Backend,
		Driver:  p.Driver,
		OpenCL:  p.OpenCL,
		Mode:    p.Mode,
		Form:    p.Form,
		Power:   p.Power,
		Threads: p.Threads,
		Device:  p.Device,
		Verify:  p.Verify,
	})
}

func isValidRate(r float64) bool {
	return r > 0 && !math.IsNaN(r) && !math.IsInf(r, 0)
}

// MatchBenchProfile finds the best benchmark profile following the honest fallback order:
//   1. "exact"           — exact canonical full-key match
//   2. "different_power" — same GPU, mode, form at a different power
//   3. "rough"           — same GPU and mode (different form/threads/verify/driver/device)
//   4. "unknown"         — no matching profile (never substitutes an unrelated GPU or mode)
func MatchBenchProfile(profiles []BenchProfile, q BenchQuery) (*BenchProfile, string) {
	qGPU := strings.TrimSpace(q.GPU)
	if len(profiles) == 0 || qGPU == "" || q.Mode == "" {
		return nil, "unknown"
	}
	wantKey := ProfileKey(q)
	for i := range profiles {
		p := profiles[i]
		if !isValidRate(p.Rate) {
			continue
		}
		if profileCanonicalKey(p) == wantKey {
			cp := p
			cp.Key = wantKey
			return &cp, "exact"
		}
	}
	var diffPower *BenchProfile
	var rough *BenchProfile
	for i := range profiles {
		p := profiles[i]
		if !isValidRate(p.Rate) {
			continue
		}
		if strings.EqualFold(strings.TrimSpace(p.GPU), qGPU) &&
			normalizeProfileBackend(p.Backend) == normalizeProfileBackend(q.Backend) &&
			p.Mode == q.Mode {
			if p.Form == q.Form && p.Power != q.Power && diffPower == nil {
				cp := p
				cp.Key = profileCanonicalKey(p)
				diffPower = &cp
			}
			if rough == nil {
				cp := p
				cp.Key = profileCanonicalKey(p)
				rough = &cp
			}
		}
	}
	if diffPower != nil {
		return diffPower, "different_power"
	}
	if rough != nil {
		return rough, "rough"
	}
	return nil, "unknown"
}

// Settings holds persisted user preferences (never secrets).
type Settings struct {
	V                    int            `json:"v"`
	Lang                 string         `json:"lang"`   // "en" | "ru"
	Theme                string         `json:"theme"`  // "auto" | "dark" | "light"
	DefaultMode          string         `json:"default_mode"`
	DefaultForm          string         `json:"default_form"`
	DefaultNet           string         `json:"default_net"`
	DefaultPower         int            `json:"default_power"`
	DefaultThreads       int            `json:"default_threads"`
	DefaultDevice        int            `json:"default_device"`
	DefaultDevices       []string       `json:"default_devices,omitempty"` // stable device_key list for multi-device
	DefaultCPUThreads    int            `json:"default_cpu_threads,omitempty"`
	DefaultBackend       string         `json:"default_backend,omitempty"` // "auto" | "cuda" | "opencl" | "cpu"
	DefaultVerify        bool           `json:"default_verify"`
	NotificationsEnabled bool           `json:"notifications_enabled"`
	SoundEnabled         bool           `json:"sound_enabled"` // default false per plan 11.1
	TrayEnabled          bool           `json:"tray_enabled"`
	BenchProfiles        []BenchProfile `json:"bench_profiles"`
}

// DefaultSettings returns safe v1 defaults (English, auto theme, verify=true, sound=false).
func DefaultSettings() Settings {
	return Settings{
		V:                    1,
		Lang:                 "en",
		Theme:                "auto",
		DefaultMode:          "tg-wallet",
		DefaultForm:          "uq",
		DefaultNet:           "mainnet",
		DefaultPower:         65,
		DefaultThreads:       0,
		DefaultDevice:        0,
		DefaultBackend:       "auto",
		DefaultVerify:        true,
		NotificationsEnabled: false,
		SoundEnabled:         false,
		TrayEnabled:          runtime.GOOS == "windows",
		BenchProfiles:        []BenchProfile{},
	}
}

// Validate checks settings invariants and normalizes defaults where appropriate.
func (s *Settings) Validate() error {
	if s.V == 0 {
		s.V = 1
	}
	if s.Lang == "" {
		s.Lang = "en"
	}
	if s.Lang != "en" && s.Lang != "ru" {
		return fmt.Errorf("unsupported lang: %q", s.Lang)
	}
	if s.Theme == "" {
		s.Theme = "auto"
	}
	if s.Theme != "auto" && s.Theme != "dark" && s.Theme != "light" {
		return fmt.Errorf("unsupported theme: %q", s.Theme)
	}
	if s.DefaultMode == "" {
		s.DefaultMode = "tg-wallet"
	}
	switch s.DefaultMode {
	case "tg-wallet", "bip39-12", "bip39-24", "ton-24":
	default:
		return fmt.Errorf("unsupported default_mode: %q", s.DefaultMode)
	}
	if s.DefaultForm == "" {
		s.DefaultForm = "uq"
	}
	if s.DefaultForm != "uq" && s.DefaultForm != "eq" && s.DefaultForm != "both" {
		return fmt.Errorf("unsupported default_form: %q", s.DefaultForm)
	}
	if s.DefaultNet == "" {
		s.DefaultNet = "mainnet"
	}
	if s.DefaultNet != "mainnet" && s.DefaultNet != "testnet" {
		return fmt.Errorf("unsupported default_net: %q", s.DefaultNet)
	}
	if s.DefaultNet == "testnet" && s.DefaultMode != "tg-wallet" {
		s.DefaultNet = "mainnet"
	}
	if s.DefaultPower < 1 || s.DefaultPower > 100 {
		return fmt.Errorf("default_power must be 1..100, got %d", s.DefaultPower)
	}
	if s.DefaultThreads < 0 || s.DefaultThreads > 1024 {
		return fmt.Errorf("default_threads out of range: %d", s.DefaultThreads)
	}
	if s.DefaultDevice < 0 || s.DefaultDevice > 64 {
		return fmt.Errorf("default_device out of range: %d", s.DefaultDevice)
	}
	if s.DefaultCPUThreads < 0 || s.DefaultCPUThreads > 1024 {
		return fmt.Errorf("default_cpu_threads out of range: %d", s.DefaultCPUThreads)
	}
	if len(s.DefaultDevices) > 0 {
		seen := make(map[string]bool, len(s.DefaultDevices))
		cleaned := make([]string, 0, len(s.DefaultDevices))
		for _, k := range s.DefaultDevices {
			k = strings.TrimSpace(k)
			if k == "" || !lock.IsASCII(k) {
				return fmt.Errorf("invalid default_devices key: %q", k)
			}
			if !seen[k] {
				seen[k] = true
				cleaned = append(cleaned, k)
			}
		}
		s.DefaultDevices = cleaned
	}
	if s.DefaultBackend == "" {
		s.DefaultBackend = "auto"
	}
	switch s.DefaultBackend {
	case "auto", "cuda", "opencl", "cpu":
	default:
		return fmt.Errorf("unsupported default_backend: %q", s.DefaultBackend)
	}
	if s.BenchProfiles == nil {
		s.BenchProfiles = []BenchProfile{}
	}
	for i := range s.BenchProfiles {
		p := &s.BenchProfiles[i]
		p.GPU = strings.TrimSpace(p.GPU)
		if p.GPU == "" {
			return fmt.Errorf("bench_profiles[%d]: gpu is required", i)
		}
		switch p.Mode {
		case "tg-wallet", "bip39-12", "bip39-24", "ton-24":
		default:
			return fmt.Errorf("bench_profiles[%d]: unsupported mode %q", i, p.Mode)
		}
		if p.Form == "" {
			p.Form = "uq"
		}
		if p.Form != "uq" && p.Form != "eq" && p.Form != "both" {
			return fmt.Errorf("bench_profiles[%d]: unsupported form %q", i, p.Form)
		}
		if p.Power < 1 || p.Power > 100 {
			return fmt.Errorf("bench_profiles[%d]: power out of range: %d", i, p.Power)
		}
		p.Backend = normalizeProfileBackend(p.Backend)
		if !isValidRate(p.Rate) {
			return fmt.Errorf("bench_profiles[%d]: rate must be finite and positive", i)
		}
		p.Key = profileCanonicalKey(*p)
	}
	return nil
}

// Store persists settings.json atomically under <appRoot>/config/.
type Store struct {
	appRoot string
	mu      sync.Mutex
}

// NewStore creates a config store rooted at appRoot.
func NewStore(appRoot string) *Store {
	return &Store{appRoot: appRoot}
}

// SettingsPath returns <appRoot>/config/settings.json.
func (st *Store) SettingsPath() string {
	return filepath.Join(st.appRoot, "config", "settings.json")
}

// LoadSettings reads settings.json, returning DefaultSettings if missing.
func (st *Store) LoadSettings() (Settings, error) {
	st.mu.Lock()
	defer st.mu.Unlock()
	return st.loadSettingsLocked()
}

func (st *Store) loadSettingsLocked() (Settings, error) {
	def := DefaultSettings()
	raw, err := os.ReadFile(st.SettingsPath())
	if err != nil {
		if os.IsNotExist(err) {
			return def, nil
		}
		return def, err
	}
	out := def
	if err := json.Unmarshal(raw, &out); err != nil {
		return def, fmt.Errorf("parse settings.json: %w", err)
	}
	if err := out.Validate(); err != nil {
		return def, err
	}
	return out, nil
}

// SaveSettings validates and atomically writes settings.json (owner-only).
func (st *Store) SaveSettings(s Settings) (Settings, error) {
	if err := s.Validate(); err != nil {
		return Settings{}, err
	}
	st.mu.Lock()
	defer st.mu.Unlock()
	// Preserve existing bench profiles if caller omitted them (empty slice on partial PUT
	// only clears if caller explicitly passed non-nil slice? Keep caller's list if non-empty,
	// otherwise preserve saved profiles so editing UI prefs doesn't wipe benchmarks).
	if len(s.BenchProfiles) == 0 {
		if cur, err := st.loadSettingsLocked(); err == nil && len(cur.BenchProfiles) > 0 {
			s.BenchProfiles = cur.BenchProfiles
		}
	}
	if err := st.writeSettingsLocked(s); err != nil {
		return Settings{}, err
	}
	return s, nil
}

// UpsertBenchProfile records or updates a measured benchmark profile atomically.
func (st *Store) UpsertBenchProfile(p BenchProfile) (BenchProfile, error) {
	p.GPU = strings.TrimSpace(p.GPU)
	if p.GPU == "" || p.Mode == "" || !isValidRate(p.Rate) {
		return BenchProfile{}, errors.New("invalid benchmark profile: gpu, mode, and finite positive rate are required")
	}
	if p.Form == "" {
		p.Form = "uq"
	}
	p.Backend = normalizeProfileBackend(p.Backend)
	if p.Power < 1 || p.Power > 100 {
		return BenchProfile{}, fmt.Errorf("invalid benchmark profile power: %d", p.Power)
	}
	p.Key = profileCanonicalKey(p)
	if p.MeasuredAt == "" {
		p.MeasuredAt = time.Now().UTC().Format(time.RFC3339)
	}

	st.mu.Lock()
	defer st.mu.Unlock()
	cur, err := st.loadSettingsLocked()
	if err != nil {
		cur = DefaultSettings()
	}
	replaced := false
	for i := range cur.BenchProfiles {
		if cur.BenchProfiles[i].Key == p.Key {
			cur.BenchProfiles[i] = p
			replaced = true
			break
		}
	}
	if !replaced {
		cur.BenchProfiles = append(cur.BenchProfiles, p)
	}
	if err := st.writeSettingsLocked(cur); err != nil {
		return BenchProfile{}, err
	}
	return p, nil
}

func (st *Store) writeSettingsLocked(s Settings) error {
	if !lock.IsASCII(st.appRoot) {
		return fmt.Errorf("non-ASCII app root: %s", st.appRoot)
	}
	data, err := json.MarshalIndent(s, "", "  ")
	if err != nil {
		return err
	}
	data = append(data, '\n')
	return lock.WriteFileAtomic(st.SettingsPath(), data, true)
}
