package config

import (
	"sync"
	"testing"
)

func TestSettingsRoundTripAndDefaults(t *testing.T) {
	st := NewStore(t.TempDir())
	got, err := st.LoadSettings()
	if err != nil {
		t.Fatalf("LoadSettings default: %v", err)
	}
	if got.Lang != "en" || got.Theme != "auto" || got.SoundEnabled || !got.DefaultVerify || got.DefaultPower != 65 || got.SoundVolume != 65 || got.AnimationLevel != "full" {
		t.Fatalf("unexpected defaults: %+v", got)
	}

	got.Lang = "ru"
	got.Theme = "dark"
	got.DefaultPower = 80
	got.SoundEnabled = true
	got.SoundVolume = 42
	got.AnimationLevel = "fast"
	saved, err := st.SaveSettings(got)
	if err != nil {
		t.Fatalf("SaveSettings: %v", err)
	}
	if saved.Lang != "ru" || saved.DefaultPower != 80 || !saved.SoundEnabled || saved.SoundVolume != 42 || saved.AnimationLevel != "fast" {
		t.Fatalf("unexpected saved: %+v", saved)
	}

	reloaded, err := st.LoadSettings()
	if err != nil {
		t.Fatalf("LoadSettings reload: %v", err)
	}
	if reloaded.Lang != "ru" || reloaded.Theme != "dark" || reloaded.DefaultPower != 80 || reloaded.SoundVolume != 42 || reloaded.AnimationLevel != "fast" {
		t.Fatalf("reloaded mismatch: %+v", reloaded)
	}

	// Volume 0, animation_level "off", and theme "light" are valid.
	reloaded.SoundVolume = 0
	reloaded.AnimationLevel = "off"
	reloaded.Theme = "light"
	if savedZero, err := st.SaveSettings(reloaded); err != nil || savedZero.SoundVolume != 0 || savedZero.AnimationLevel != "off" || savedZero.Theme != "light" {
		t.Fatalf("expected volume=0, anim=off, theme=light to save, got %+v err=%v", savedZero, err)
	}
	if reloadedLight, err := st.LoadSettings(); err != nil || reloadedLight.Theme != "light" {
		t.Fatalf("expected reloaded theme=light, got %+v err=%v", reloadedLight, err)
	}

	// Reject invalid power, theme, sound_volume, and animation_level.
	bad := reloaded
	bad.DefaultPower = 150
	if _, err := st.SaveSettings(bad); err == nil {
		t.Fatal("expected error for power=150")
	}
	bad2 := reloaded
	bad2.Theme = "neon"
	if _, err := st.SaveSettings(bad2); err == nil {
		t.Fatal("expected error for invalid theme")
	}
	bad3 := reloaded
	bad3.SoundVolume = 101
	if _, err := st.SaveSettings(bad3); err == nil {
		t.Fatal("expected error for sound_volume=101")
	}
	bad4 := reloaded
	bad4.SoundVolume = -1
	if _, err := st.SaveSettings(bad4); err == nil {
		t.Fatal("expected error for sound_volume=-1")
	}
	bad5 := reloaded
	bad5.AnimationLevel = "turbo"
	if _, err := st.SaveSettings(bad5); err == nil {
		t.Fatal("expected error for invalid animation_level")
	}

	// All 9 supported UI languages validate and persist; unknown codes fail.
	for _, code := range []string{"en", "ru", "uk", "zh-CN", "es", "tr", "pt-BR", "fa", "ar"} {
		cand := reloaded
		cand.Lang = code
		savedLang, err := st.SaveSettings(cand)
		if err != nil || savedLang.Lang != code {
			t.Fatalf("expected lang %q to save, got %+v err=%v", code, savedLang, err)
		}
	}
	badLang := reloaded
	badLang.Lang = "xx-YY"
	if _, err := st.SaveSettings(badLang); err == nil {
		t.Fatal("expected error for unsupported lang xx-YY")
	}
}

func TestBenchProfileMatchingFallbackOrder(t *testing.T) {
	st := NewStore(t.TempDir())
	_, err := st.UpsertBenchProfile(BenchProfile{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Driver: "560.94", OpenCL: "OpenCL 3.0",
		Mode: "tg-wallet", Form: "uq", Power: 100, Threads: 16, Device: 0, Verify: true,
		Rate: 620000,
	})
	if err != nil {
		t.Fatalf("UpsertBenchProfile: %v", err)
	}
	s, err := st.LoadSettings()
	if err != nil {
		t.Fatal(err)
	}

	// 1. Exact match.
	p, q := MatchBenchProfile(s.BenchProfiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Driver: "560.94", OpenCL: "OpenCL 3.0",
		Mode: "tg-wallet", Form: "uq", Power: 100, Threads: 16, Device: 0, Verify: true,
	})
	if q != "exact" || p == nil || p.Rate != 620000 {
		t.Fatalf("exact match failed: q=%q p=%+v", q, p)
	}

	// 2. Different power on same GPU + mode + form.
	p, q = MatchBenchProfile(s.BenchProfiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Driver: "560.94", OpenCL: "OpenCL 3.0",
		Mode: "tg-wallet", Form: "uq", Power: 65, Threads: 16, Device: 0, Verify: true,
	})
	if q != "different_power" || p == nil {
		t.Fatalf("different_power fallback failed: q=%q p=%+v", q, p)
	}

	// 3. Same power + different threads/verify -> "rough", NOT "different_power".
	p, q = MatchBenchProfile(s.BenchProfiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Driver: "560.94", OpenCL: "OpenCL 3.0",
		Mode: "tg-wallet", Form: "uq", Power: 100, Threads: 4, Device: 0, Verify: true,
	})
	if q != "rough" || p == nil {
		t.Fatalf("same-power different-threads should be rough, got q=%q p=%+v", q, p)
	}

	// 4. Rough match (same GPU + mode, different form).
	p, q = MatchBenchProfile(s.BenchProfiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Mode: "tg-wallet", Form: "eq", Power: 65,
	})
	if q != "rough" || p == nil {
		t.Fatalf("rough fallback failed: q=%q p=%+v", q, p)
	}

	// 5. Forged p.Key must NOT match exact for an unrelated GPU/mode.
	forged := []BenchProfile{{
		Key:  ProfileKey(BenchQuery{GPU: "NVIDIA RTX 4070 Ti SUPER", Mode: "tg-wallet", Form: "uq", Power: 100, Threads: 16, Device: 0, Verify: true}),
		GPU:  "Other GPU", Mode: "ton-24", Form: "uq", Power: 100, Rate: 1000,
	}}
	p, q = MatchBenchProfile(forged, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Mode: "tg-wallet", Form: "uq", Power: 100, Threads: 16, Device: 0, Verify: true,
	})
	if q != "unknown" || p != nil {
		t.Fatalf("forged key must not match: q=%q p=%+v", q, p)
	}

	// 6. Unrelated GPU or mode -> honest "unknown" (never substitute!).
	p, q = MatchBenchProfile(s.BenchProfiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Mode: "ton-24", Form: "uq", Power: 65,
	})
	if q != "unknown" || p != nil {
		t.Fatalf("expected unknown for different mode, got q=%q p=%+v", q, p)
	}
	p, q = MatchBenchProfile(s.BenchProfiles, BenchQuery{
		GPU: "AMD gfx1036", Mode: "tg-wallet", Form: "uq", Power: 65,
	})
	if q != "unknown" || p != nil {
		t.Fatalf("expected unknown for different GPU, got q=%q p=%+v", q, p)
	}

	// 7. "both" form is valid and falls back to rough when only a "uq" profile exists.
	sb := DefaultSettings()
	sb.DefaultForm = "both"
	sb.BenchProfiles = []BenchProfile{{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Mode: "tg-wallet", Form: "both", Power: 65, Rate: 1234,
	}}
	if err := sb.Validate(); err != nil {
		t.Fatalf("DefaultForm/BenchProfile both should be valid: %v", err)
	}
	p, q = MatchBenchProfile(s.BenchProfiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Mode: "tg-wallet", Form: "both", Power: 65,
	})
	if q != "rough" || p == nil {
		t.Fatalf("both query against uq profile should be rough, got q=%q p=%+v", q, p)
	}

	// 8. Legacy empty backend normalizes to "opencl" and does not match "cuda".
	p, q = MatchBenchProfile(s.BenchProfiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Backend: "cuda", Mode: "tg-wallet", Form: "uq", Power: 65,
	})
	if q != "unknown" || p != nil {
		t.Fatalf("cuda query must not mix with opencl/legacy profile, got q=%q p=%+v", q, p)
	}
	if _, err := st.UpsertBenchProfile(BenchProfile{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Backend: "cuda", Mode: "tg-wallet", Form: "uq", Power: 65, Rate: 680000,
	}); err != nil {
		t.Fatalf("UpsertBenchProfile(cuda): %v", err)
	}
	s2, err := st.LoadSettings()
	if err != nil || len(s2.BenchProfiles) != 2 {
		t.Fatalf("expected 2 distinct backend profiles, got %d err=%v", len(s2.BenchProfiles), err)
	}
	p, q = MatchBenchProfile(s2.BenchProfiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti SUPER", Backend: "cuda", Mode: "tg-wallet", Form: "uq", Power: 65,
	})
	if q != "exact" || p == nil || p.Rate != 680000 {
		t.Fatalf("expected exact cuda profile, got q=%q p=%+v", q, p)
	}
}

func TestStoreConcurrentAccess(t *testing.T) {
	st := NewStore(t.TempDir())
	var wg sync.WaitGroup
	for i := 0; i < 8; i++ {
		wg.Add(1)
		go func(idx int) {
			defer wg.Done()
			s := DefaultSettings()
			s.DefaultPower = 50 + idx
			_, _ = st.SaveSettings(s)
			_, _ = st.LoadSettings()
		}(i)
	}
	wg.Wait()
}

func TestDefaultDevicesAndCPUThreads(t *testing.T) {
	st := NewStore(t.TempDir())
	s := DefaultSettings()
	s.DefaultDevices = []string{"uuid:aaaa", "cpu:host", "uuid:aaaa"}
	s.DefaultCPUThreads = 8
	s.DefaultBackend = "cuda"
	saved, err := st.SaveSettings(s)
	if err != nil {
		t.Fatalf("SaveSettings: %v", err)
	}
	if len(saved.DefaultDevices) != 2 || saved.DefaultDevices[0] != "uuid:aaaa" || saved.DefaultDevices[1] != "cpu:host" {
		t.Fatalf("unexpected dedup DefaultDevices: %v", saved.DefaultDevices)
	}
	if saved.DefaultCPUThreads != 8 || saved.DefaultBackend != "cuda" {
		t.Fatalf("unexpected cpu_threads/backend: %d %q", saved.DefaultCPUThreads, saved.DefaultBackend)
	}
	// Non-ASCII key rejected.
	bad := DefaultSettings()
	bad.DefaultDevices = []string{"cpu:хост"}
	if err := bad.Validate(); err == nil {
		t.Fatal("expected error for non-ASCII default_devices key")
	}
}

func TestBenchProfileDedupAndDelete(t *testing.T) {
	st := NewStore(t.TempDir())
	p1, err := st.UpsertBenchProfile(BenchProfile{
		GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Driver: "560.1",
		Mode: "tg-wallet", Form: "uq", Power: 65, Threads: 8, Device: 0, Verify: true,
		Rate: 500000, Source: "bench",
	})
	if err != nil {
		t.Fatalf("Upsert 1: %v", err)
	}
	if p1.Source != "bench" {
		t.Fatalf("expected source=bench, got %q", p1.Source)
	}

	// Same GPU/Backend/Mode/Device/Power with empty Driver preserves existing Driver & recomputes Key.
	p2, err := st.UpsertBenchProfile(BenchProfile{
		GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Driver: "",
		Mode: "tg-wallet", Form: "eq", Power: 65, Threads: 16, Device: 0, Verify: true,
		Rate: 515000, Source: "search",
	})
	if err != nil {
		t.Fatalf("Upsert 2: %v", err)
	}
	if p2.Source != "search" || p2.Driver != "560.1" {
		t.Fatalf("expected source=search and preserved driver=560.1, got %+v", p2)
	}
	if p2.Key != profileCanonicalKey(p2) {
		t.Fatalf("expected recomputed canonical key %q, got %q", profileCanonicalKey(p2), p2.Key)
	}
	s, err := st.LoadSettings()
	if err != nil {
		t.Fatal(err)
	}
	if len(s.BenchProfiles) != 1 || s.BenchProfiles[0].Rate != 515000 {
		t.Fatalf("expected 1 deduped profile at 515000, got %+v", s.BenchProfiles)
	}

	// DeleteBenchProfile removes the profile cleanly.
	after, err := st.DeleteBenchProfile(p2.Key)
	if err != nil {
		t.Fatalf("DeleteBenchProfile: %v", err)
	}
	if len(after.BenchProfiles) != 0 {
		t.Fatalf("expected 0 profiles after delete, got %+v", after.BenchProfiles)
	}
}

func TestBenchProfileBIP39SharingPowerScalingAndBackendIsolation(t *testing.T) {
	profiles := []BenchProfile{
		{
			GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: "tg-wallet",
			Form: "uq", Power: 50, Device: 0, Verify: true, Rate: 300000,
			MeasuredAt: "2026-12-01T10:00:00Z",
		},
		{
			GPU: "NVIDIA RTX 4070 Ti", Backend: "opencl", Mode: "bip39-24",
			Form: "uq", Power: 65, Device: 0, Verify: true, Rate: 260000,
			MeasuredAt: "2026-12-01T10:05:00Z",
		},
		{
			GPU: "Host CPU", Backend: "cpu", Mode: "bip39-12",
			Form: "uq", Power: 50, Threads: 8, Device: 1, Verify: true, Rate: 12000,
			MeasuredAt: "2026-12-01T10:10:00Z",
		},
		{
			GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: "ton-24",
			Form: "uq", Power: 50, Device: 0, Verify: true, Rate: 9000,
			MeasuredAt: "2026-12-01T10:15:00Z",
		},
	}

	// 1. BIP-39 family shares across tg-wallet, bip39-12, bip39-24 at same power (50% -> 300k).
	for _, wantMode := range []string{"tg-wallet", "bip39-12", "bip39-24"} {
		p, q := MatchBenchProfile(profiles, BenchQuery{
			GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: wantMode,
			Form: "uq", Power: 50, Device: 0, Verify: true,
		})
		if p == nil || p.Rate != 300000 {
			t.Fatalf("mode=%s at 50%%: expected 300000, got p=%+v q=%q", wantMode, p, q)
		}
	}

	// 2. Proportional power scaling for all 3 BIP-39 modes: 50% (300k) -> 100% (600k).
	for _, wantMode := range []string{"tg-wallet", "bip39-12", "bip39-24"} {
		p, q := MatchBenchProfile(profiles, BenchQuery{
			GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: wantMode,
			Form: "uq", Power: 100, Device: 0, Verify: true,
		})
		if p == nil || q != "different_power" || p.Rate != 600000 {
			t.Fatalf("mode=%s at 100%% (cuda): expected 600000/different_power, got p=%+v q=%q", wantMode, p, q)
		}
	}

	// 3. Backend isolation: OpenCL uses its own 65% (260k) -> 100% (400k), never CUDA's 300k!
	p, q := MatchBenchProfile(profiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti", Backend: "opencl", Mode: "tg-wallet",
		Form: "uq", Power: 100, Device: 0, Verify: true,
	})
	if p == nil || q != "different_power" || p.Rate != 400000 {
		t.Fatalf("opencl tg-wallet at 100%%: expected 400000/different_power, got p=%+v q=%q", p, q)
	}

	// 4. Backend isolation when target backend has no profile: must be unknown.
	p, q = MatchBenchProfile([]BenchProfile{profiles[0]}, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti", Backend: "opencl", Mode: "tg-wallet",
		Form: "uq", Power: 100, Device: 0, Verify: true,
	})
	if p != nil || q != "unknown" {
		t.Fatalf("opencl with only cuda profile must be unknown, got p=%+v q=%q", p, q)
	}

	// 5. CPU shares across BIP-39 modes but does NOT scale by GPU power.
	p, q = MatchBenchProfile(profiles, BenchQuery{
		GPU: "Host CPU", Backend: "cpu", Mode: "bip39-24",
		Form: "uq", Power: 100, Threads: 8, Device: 1, Verify: true,
	})
	if p == nil || p.Rate != 12000 {
		t.Fatalf("cpu bip39-24 must share without power scaling: got p=%+v q=%q", p, q)
	}

	// 6. ton-24 does NOT share with BIP-39 and does NOT power-scale.
	p, q = MatchBenchProfile(profiles, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: "ton-24",
		Form: "uq", Power: 100, Device: 0, Verify: true,
	})
	if p == nil || q != "different_power" || p.Rate != 9000 {
		t.Fatalf("ton-24 must not power-scale: got p=%+v q=%q", p, q)
	}
	p, q = MatchBenchProfile([]BenchProfile{profiles[3]}, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: "tg-wallet",
		Form: "uq", Power: 50, Device: 0, Verify: true,
	})
	if p != nil || q != "unknown" {
		t.Fatalf("ton-24 must not match tg-wallet: got p=%+v q=%q", p, q)
	}

	// 7. Closest power wins when multiple powers exist (even across different form); same power beats scaled different power.
	multi := []BenchProfile{
		{GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: "tg-wallet", Form: "uq", Power: 50, Rate: 300000},
		{GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: "bip39-12", Form: "eq", Power: 80, Rate: 496000},
	}
	p, q = MatchBenchProfile(multi, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: "bip39-24", Form: "uq", Power: 80,
	})
	if p == nil || p.Rate != 496000 {
		t.Fatalf("same-power sibling should win without scaling: got p=%+v q=%q", p, q)
	}
	p, q = MatchBenchProfile(multi, BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: "bip39-24", Form: "uq", Power: 100,
	})
	if p == nil || p.Rate != 620000 { // 496000 * 100 / 80 = 620000 (closest power 80% wins over 50% even with form=eq)
		t.Fatalf("closest power (80%% -> 100%%) expected 620000, got p=%+v q=%q", p, q)
	}
	// 8. Out-of-range target power >100 is clamped to 100%.
	p, q = MatchBenchProfile(multi[:1], BenchQuery{
		GPU: "NVIDIA RTX 4070 Ti", Backend: "cuda", Mode: "tg-wallet", Form: "uq", Power: 200,
	})
	if p == nil || p.Rate != 600000 {
		t.Fatalf("power=200 should clamp to 100%% (600000), got p=%+v q=%q", p, q)
	}
}

func TestBenchProfileCPUDedupAndTierAveraging(t *testing.T) {
	st := NewStore(t.TempDir())
	// CPU profiles recorded at different GPU power levels must deduplicate into one Power=100 slot.
	for _, pwr := range []int{65, 80, 100} {
		if _, err := st.UpsertBenchProfile(BenchProfile{
			GPU: "Host CPU", Backend: "cpu", Mode: "tg-wallet", Form: "uq",
			Power: pwr, Threads: 16, Device: 1, Verify: true, Rate: float64(10000 + pwr*10), Source: "search",
		}); err != nil {
			t.Fatalf("Upsert CPU power=%d: %v", pwr, err)
		}
	}
	saved, err := st.LoadSettings()
	if err != nil {
		t.Fatal(err)
	}
	if len(saved.BenchProfiles) != 1 || saved.BenchProfiles[0].Power != 100 {
		t.Fatalf("expected 1 deduped CPU profile with Power=100, got %+v", saved.BenchProfiles)
	}
	// Querying that CPU profile with any GPU power slider (65% or 80%) must still match "exact".
	for _, qPwr := range []int{65, 80, 100} {
		pc, qc := MatchBenchProfile(saved.BenchProfiles, BenchQuery{
			GPU: "Host CPU", Backend: "cpu", Mode: "tg-wallet", Form: "uq",
			Power: qPwr, Threads: 16, Device: 1, Verify: true,
		})
		if pc == nil || qc != "exact" {
			t.Fatalf("CPU query power=%d expected exact match, got q=%q p=%+v", qPwr, qc, pc)
		}
	}

	// Two profiles in the same closest power tier average their scaled rates (matching JS averageDeviceRate).
	pair := []BenchProfile{
		{GPU: "RTX", Backend: "cuda", Mode: "tg-wallet", Form: "uq", Power: 65, Device: 0, Verify: true, Rate: 400000},
		{GPU: "RTX", Backend: "cuda", Mode: "bip39-12", Form: "uq", Power: 65, Device: 0, Verify: true, Rate: 420000},
	}
	p, q := MatchBenchProfile(pair, BenchQuery{
		GPU: "RTX", Backend: "cuda", Mode: "tg-wallet", Form: "uq", Power: 65, Device: 0, Verify: true,
	})
	if p == nil || q != "exact" || p.Rate != 410000 {
		t.Fatalf("expected averaged exact rate 410000, got p=%+v q=%q", p, q)
	}
}

func TestSettingsDefaultPriorityValidation(t *testing.T) {
	s := DefaultSettings()
	if s.DefaultPriority != "normal" {
		t.Fatalf("expected default_priority=normal, got %q", s.DefaultPriority)
	}
	for _, okP := range []string{"", "below", "normal", "above", "high"} {
		cp := DefaultSettings()
		cp.DefaultPriority = okP
		if err := cp.Validate(); err != nil {
			t.Fatalf("priority %q unexpectedly failed: %v", okP, err)
		}
		if okP == "" && cp.DefaultPriority != "normal" {
			t.Fatalf("empty priority should normalize to normal, got %q", cp.DefaultPriority)
		}
	}
	for _, badP := range []string{"realtime", "idle", "HIGH", "0"} {
		cp := DefaultSettings()
		cp.DefaultPriority = badP
		if err := cp.Validate(); err == nil {
			t.Fatalf("priority %q should have failed validation", badP)
		}
	}
}
