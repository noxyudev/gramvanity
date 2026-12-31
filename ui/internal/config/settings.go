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
	Source     string  `json:"source,omitempty"` // "bench" | "search"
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
	if b == "" || b == "auto" {
		return "opencl"
	}
	return b
}

// ProfileKey builds the canonical benchmark profile key per plan section 10.4.
// Empty backends (legacy profiles saved before multi-backend support) normalize to "opencl"
// so CUDA and OpenCL measurements on the same physical card never mix.
func ProfileKey(q BenchQuery) string {
	be := normalizeProfileBackend(q.Backend)
	pwr := q.Power
	if be == "cpu" {
		pwr = 100
	} else if pwr > 100 {
		pwr = 100
	}
	return fmt.Sprintf("%s|%s|%s|%s|%s|%s|p%d|t%d|d%d|v%t",
		strings.TrimSpace(q.GPU),
		be,
		strings.TrimSpace(q.Driver),
		strings.TrimSpace(q.OpenCL),
		q.Mode,
		q.Form,
		pwr,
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

// IsBIP39SpeedFamily reports whether mode belongs to the shared BIP-39 speed family
// (tg-wallet, bip39-12, bip39-24), which share PBKDF2-2048 + SLIP-10 throughput.
func IsBIP39SpeedFamily(mode string) bool {
	switch mode {
	case "tg-wallet", "bip39-12", "bip39-24":
		return true
	default:
		return false
	}
}

// ModesShareSpeed reports whether two wallet modes share benchmark speed measurements.
func ModesShareSpeed(a, b string) bool {
	if a == "" || b == "" {
		return false
	}
	if a == b {
		return true
	}
	return IsBIP39SpeedFamily(a) && IsBIP39SpeedFamily(b)
}

func scaleRateForPower(rate float64, mode, backend string, measuredPower, targetPower int) float64 {
	if !IsBIP39SpeedFamily(mode) || normalizeProfileBackend(backend) == "cpu" {
		return rate
	}
	if measuredPower > 0 && targetPower > 0 {
		if targetPower > 100 {
			targetPower = 100
		}
		if measuredPower != targetPower {
			return rate * (float64(targetPower) / float64(measuredPower))
		}
	}
	return rate
}

func absInt(v int) int {
	if v < 0 {
		return -v
	}
	return v
}

// MatchBenchProfile finds the best benchmark profile following the honest fallback order:
//   1. "exact"           — exact canonical full-key match
//   2. "different_power" — same GPU, backend, compatible mode, same form at a different power
//   3. "rough"           — same GPU, backend, and compatible mode (different form/threads/verify/driver/device)
//   4. "unknown"         — no matching profile (never substitutes an unrelated GPU, backend, or incompatible mode)
//
// EN: tg-wallet, bip39-12, and bip39-24 share speed measurements within the same GPU and backend,
// and non-CPU power differences are scaled proportionally (rate * targetPower / measuredPower).
// The returned copy has Rate set to the effective (possibly scaled) rate for q.Power while Power
// preserves the originally measured power percentage.
// RU: tg-wallet, bip39-12 и bip39-24 делят замеры скорости в рамках одного GPU и движка,
// а отличие мощности на GPU пересчитывается строго по пропорции (rate * targetPower / measuredPower).
// В возвращённой копии Rate содержит итоговую скорость для q.Power, а Power — исходную мощность замера.
func MatchBenchProfile(profiles []BenchProfile, q BenchQuery) (*BenchProfile, string) {
	qGPU := strings.TrimSpace(q.GPU)
	if len(profiles) == 0 || qGPU == "" || q.Mode == "" {
		return nil, "unknown"
	}
	qBackend := normalizeProfileBackend(q.Backend)
	qPower := q.Power
	if qPower > 100 {
		qPower = 100
	}
	wantKey := ProfileKey(q)
	var exactMatch *BenchProfile
	for i := range profiles {
		p := profiles[i]
		if !isValidRate(p.Rate) {
			continue
		}
		if profileCanonicalKey(p) == wantKey {
			cp := p
			cp.Key = wantKey
			exactMatch = &cp
			break
		}
	}

	var best *BenchProfile
	bestQuality := ""
	bestPowerDiff := math.MaxInt
	bestSameForm := false
	bestExactMode := false
	bestMeasuredAt := ""

	var tierSum float64
	tierCount := 0
	tierMinDiff := math.MaxInt

	for i := range profiles {
		p := profiles[i]
		if !isValidRate(p.Rate) {
			continue
		}
		if !strings.EqualFold(strings.TrimSpace(p.GPU), qGPU) ||
			normalizeProfileBackend(p.Backend) != qBackend ||
			!ModesShareSpeed(p.Mode, q.Mode) {
			continue
		}

		samePower := qBackend == "cpu" || qPower <= 0 || p.Power == qPower
		sameForm := p.Form == q.Form
		exactMode := p.Mode == q.Mode
		powerDiff := 0
		if qBackend != "cpu" && qPower > 0 {
			if p.Power > 0 {
				powerDiff = absInt(p.Power - qPower)
			} else {
				powerDiff = math.MaxInt - 1
			}
		}

		scaled := scaleRateForPower(p.Rate, q.Mode, qBackend, p.Power, qPower)
		if powerDiff < tierMinDiff {
			tierMinDiff = powerDiff
			tierSum = scaled
			tierCount = 1
		} else if powerDiff == tierMinDiff {
			tierSum += scaled
			tierCount++
		}

		// Prefer closest power first (same power = 0 beats any scaled power, and closer power
		// beats distant power regardless of UQ/EQ form), then same form, exact mode, newest.
		// Quality remains "different_power" when form matches and power differs, otherwise "rough".
		qual := "rough"
		if sameForm && !samePower {
			qual = "different_power"
		}

		better := false
		if best == nil {
			better = true
		} else if powerDiff != bestPowerDiff {
			better = powerDiff < bestPowerDiff
		} else if sameForm != bestSameForm {
			better = sameForm
		} else if exactMode != bestExactMode {
			better = exactMode
		} else if p.MeasuredAt > bestMeasuredAt {
			better = true
		}

		if better {
			cp := p
			cp.Key = profileCanonicalKey(p)
			cp.Rate = scaled
			best = &cp
			bestQuality = qual
			bestPowerDiff = powerDiff
			bestSameForm = sameForm
			bestExactMode = exactMode
			bestMeasuredAt = p.MeasuredAt
		}
	}

	if exactMatch != nil {
		if tierCount > 0 {
			exactMatch.Rate = tierSum / float64(tierCount)
		}
		return exactMatch, "exact"
	}
	if best != nil {
		if tierCount > 0 {
			best.Rate = tierSum / float64(tierCount)
		}
		return best, bestQuality
	}
	return nil, "unknown"
}

// IsValidUILang reports whether lang is a supported Web UI localization code.
func IsValidUILang(lang string) bool {
	switch lang {
	case "en", "ru", "uk", "zh-CN", "es", "tr", "pt-BR", "fa", "ar":
		return true
	default:
		return false
	}
}

// Settings holds persisted user preferences (never secrets).
type Settings struct {
	V                    int            `json:"v"`
	Lang                 string         `json:"lang"`   // "en" | "ru" | "uk" | "zh-CN" | "es" | "tr" | "pt-BR" | "fa" | "ar"
	Theme                string         `json:"theme"`  // "auto" | "dark" | "light"
	DefaultMode          string         `json:"default_mode"`
	DefaultForm          string         `json:"default_form"`
	DefaultNet           string         `json:"default_net"`
	DefaultPower         int            `json:"default_power"`
	DefaultPriority      string         `json:"default_priority,omitempty"` // "below" | "normal" | "above" | "high"
	DefaultThreads       int            `json:"default_threads"`
	DefaultDevice        int            `json:"default_device"`
	DefaultDevices       []string       `json:"default_devices,omitempty"` // stable device_key list for multi-device
	DefaultCPUThreads    int            `json:"default_cpu_threads,omitempty"`
	DefaultBackend       string         `json:"default_backend,omitempty"` // "auto" | "cuda" | "opencl" | "cpu"
	DefaultVerify        bool           `json:"default_verify"`
	NotificationsEnabled bool           `json:"notifications_enabled"`
	SoundEnabled         bool           `json:"sound_enabled"` // default false per plan 11.1
	SoundVolume          int            `json:"sound_volume"`  // 0..100, default 65
	AnimationLevel       string         `json:"animation_level"` // "full" | "fast" | "off", default "full"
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
		DefaultPriority:      "normal",
		DefaultThreads:       0,
		DefaultDevice:        0,
		DefaultBackend:       "auto",
		DefaultVerify:        true,
		NotificationsEnabled: false,
		SoundEnabled:         false,
		SoundVolume:          65,
		AnimationLevel:       "full",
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
	if !IsValidUILang(s.Lang) {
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
	if s.DefaultPriority == "" {
		s.DefaultPriority = "normal"
	}
	switch s.DefaultPriority {
	case "below", "normal", "above", "high":
	default:
		return fmt.Errorf("unsupported default_priority: %q", s.DefaultPriority)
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
	if s.AnimationLevel == "" {
		s.AnimationLevel = "full"
	}
	switch s.AnimationLevel {
	case "full", "fast", "off":
	default:
		return fmt.Errorf("unsupported animation_level: %q", s.AnimationLevel)
	}
	if s.SoundVolume < 0 || s.SoundVolume > 100 {
		return fmt.Errorf("sound_volume must be 0..100, got %d", s.SoundVolume)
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
	raw, err := lock.ReadFileShared(st.SettingsPath())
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
// Profiles for the same physical device, backend, mode, index and power are updated in place
// so changing address form (UQ/EQ), CPU threads, or driver version never accumulates duplicates.
func (st *Store) UpsertBenchProfile(p BenchProfile) (BenchProfile, error) {
	p.GPU = strings.TrimSpace(p.GPU)
	if p.GPU == "" || p.Mode == "" || !isValidRate(p.Rate) {
		return BenchProfile{}, errors.New("invalid benchmark profile: gpu, mode, and finite positive rate are required")
	}
	if p.Form == "" {
		p.Form = "uq"
	}
	p.Backend = normalizeProfileBackend(p.Backend)
	if p.Backend == "cpu" {
		// CPU throughput is independent of GPU power %, so normalize to 100 to prevent duplicate CPU rows.
		p.Power = 100
	}
	if p.Power < 1 || p.Power > 100 {
		return BenchProfile{}, fmt.Errorf("invalid benchmark profile power: %d", p.Power)
	}
	if p.Source != "search" {
		p.Source = "bench"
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
	deduped := make([]BenchProfile, 0, len(cur.BenchProfiles)+1)
	for i := range cur.BenchProfiles {
		existing := cur.BenchProfiles[i]
		samePowerSlot := existing.Power == p.Power || p.Backend == "cpu"
		sameSlot := existing.Key == p.Key || (strings.EqualFold(strings.TrimSpace(existing.GPU), p.GPU) &&
			normalizeProfileBackend(existing.Backend) == p.Backend &&
			existing.Mode == p.Mode &&
			existing.Device == p.Device &&
			samePowerSlot)
		if sameSlot {
			if !replaced {
				if p.Driver == "" && existing.Driver != "" {
					p.Driver = existing.Driver
				}
				if p.OpenCL == "" && existing.OpenCL != "" {
					p.OpenCL = existing.OpenCL
				}
				p.Key = profileCanonicalKey(p)
				deduped = append(deduped, p)
				replaced = true
			}
			continue
		}
		deduped = append(deduped, existing)
	}
	if !replaced {
		deduped = append(deduped, p)
	}
	cur.BenchProfiles = deduped
	if err := st.writeSettingsLocked(cur); err != nil {
		return BenchProfile{}, err
	}
	return p, nil
}

// DeleteBenchProfile removes one saved speed profile by canonical key atomically.
func (st *Store) DeleteBenchProfile(key string) (Settings, error) {
	key = strings.TrimSpace(key)
	if key == "" {
		return Settings{}, errors.New("profile key is required")
	}
	st.mu.Lock()
	defer st.mu.Unlock()
	cur, err := st.loadSettingsLocked()
	if err != nil {
		return Settings{}, err
	}
	kept := make([]BenchProfile, 0, len(cur.BenchProfiles))
	for _, p := range cur.BenchProfiles {
		if p.Key == key || profileCanonicalKey(p) == key {
			continue
		}
		kept = append(kept, p)
	}
	cur.BenchProfiles = kept
	if err := st.writeSettingsLocked(cur); err != nil {
		return Settings{}, err
	}
	return cur, nil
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
