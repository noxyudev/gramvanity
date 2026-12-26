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
	if got.Lang != "en" || got.Theme != "auto" || got.SoundEnabled || !got.DefaultVerify || got.DefaultPower != 65 {
		t.Fatalf("unexpected defaults: %+v", got)
	}

	got.Lang = "ru"
	got.Theme = "dark"
	got.DefaultPower = 80
	got.SoundEnabled = true
	saved, err := st.SaveSettings(got)
	if err != nil {
		t.Fatalf("SaveSettings: %v", err)
	}
	if saved.Lang != "ru" || saved.DefaultPower != 80 || !saved.SoundEnabled {
		t.Fatalf("unexpected saved: %+v", saved)
	}

	reloaded, err := st.LoadSettings()
	if err != nil {
		t.Fatalf("LoadSettings reload: %v", err)
	}
	if reloaded.Lang != "ru" || reloaded.Theme != "dark" || reloaded.DefaultPower != 80 {
		t.Fatalf("reloaded mismatch: %+v", reloaded)
	}

	// Reject invalid power and theme.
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
