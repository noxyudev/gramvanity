package search

import (
	"reflect"
	"slices"
	"strings"
	"testing"
)

func TestBuildSearchArgsGolden(t *testing.T) {
	cases := []struct {
		name    string
		spec    SearchSpec
		want    []string
		wantErr string
	}{
		{
			name: "1_basic_tg_wallet",
			spec: SearchSpec{
				Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Device: 0, Verify: true,
				OutDir: "D:/jobs/job-1", StatusPath: "D:/jobs/job-1/status.json", StatusInterval: 2000,
				ControlPath: "D:/jobs/job-1/control-a1.txt",
				Targets:     []TargetSpec{{Label: "HELLO", Suffixes: []string{"HELLO"}, Count: 1}},
			},
			want: []string{
				"--mode", "tg-wallet", "--form", "uq", "--net", "mainnet",
				"--out", "D:/jobs/job-1",
				"--power", "65", "--verify",
				"--status", "D:/jobs/job-1/status.json", "--status-interval", "2000",
				"--control", "D:/jobs/job-1/control-a1.txt",
				"--target", "HELLO", "--suffix", "HELLO", "--count", "1",
			},
		},
		{
			name: "2_defaults_fill_mode_form_net",
			spec: SearchSpec{
				Power: 100, Verify: false,
				Targets: []TargetSpec{{Suffixes: []string{"777"}}},
			},
			want: []string{
				"--mode", "tg-wallet", "--form", "uq", "--net", "mainnet",
				"--power", "100", "--no-verify",
				"--target", "--suffix", "777",
			},
		},
		{
			name: "3_multiple_targets_all_options",
			spec: SearchSpec{
				Mode: "bip39-12", Form: "eq", Net: "mainnet", Power: 80, Threads: 8, Device: 1, Verify: true,
				OutDir: "D:/my jobs/job 2", Tries: 500000, CheckpointInterval: 60, Lang: "ru",
				Targets: []TargetSpec{
					{Label: "T1", Prefixes: []string{"A", "B"}, Suffixes: []string{"X1"}, IgnoreCase: true, Match: "or", Count: 3, AllPatterns: true},
					{Label: "T2", Suffixes: []string{"YZ"}, OutDir: "D:/my jobs/t2"},
				},
			},
			want: []string{
				"--lang", "ru",
				"--mode", "bip39-12", "--form", "eq", "--net", "mainnet",
				"--out", "D:/my jobs/job 2", "--tries", "500000",
				"--power", "80", "--threads", "8", "--device", "1", "--verify",
				"--checkpoint-interval", "60",
				"--target", "T1", "--prefix", "A", "--prefix", "B", "--suffix", "X1",
				"--ignore-case", "--match", "or", "--all-patterns", "--count", "3",
				"--target", "T2", "--suffix", "YZ", "--out", "D:/my jobs/t2",
			},
		},
		{
			name: "4_bip39_24",
			spec: SearchSpec{
				Mode: "bip39-24", Form: "uq", Net: "mainnet", Power: 50, Verify: true,
				Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
			},
			want: []string{
				"--mode", "bip39-24", "--form", "uq", "--net", "mainnet",
				"--power", "50", "--verify",
				"--target", "--suffix", "TON",
			},
		},
		{
			name: "5_ton_24_with_start_offset_and_stop_after",
			spec: SearchSpec{
				Mode: "ton-24", Power: 65, StartOffset: 1000, StopAfter: 5000, Verify: true,
				Targets: []TargetSpec{{Prefixes: []string{"[A-D]TON"}}},
			},
			want: []string{
				"--mode", "ton-24", "--form", "uq", "--net", "mainnet",
				"--start-offset", "1000", "--stop-after", "5000",
				"--power", "65", "--verify",
				"--target", "--prefix", "[A-D]TON",
			},
		},
		{
			name: "6_tg_wallet_testnet_allowed",
			spec: SearchSpec{
				Mode: "tg-wallet", Net: "testnet", Power: 65, Verify: true,
				Targets: []TargetSpec{{Suffixes: []string{"TEST"}}},
			},
			want: []string{
				"--mode", "tg-wallet", "--form", "uq", "--net", "testnet",
				"--power", "65", "--verify",
				"--target", "--suffix", "TEST",
			},
		},
		{
			name: "7_resume_omits_patterns_and_targets",
			spec: SearchSpec{
				Mode: "tg-wallet", Power: 70, Device: 0, Verify: true,
				ResumeFile: "D:/jobs/job-1/job.checkpoint", Tries: 100000, ResumeCount: 5,
				StatusPath: "D:/jobs/job-1/status.json", ControlPath: "D:/jobs/job-1/control-2.txt",
				Targets: []TargetSpec{{Label: "SHOULD_NOT_APPEAR", Suffixes: []string{"NOPE"}}},
			},
			want: []string{
				"--resume", "D:/jobs/job-1/job.checkpoint", "--tries", "100000", "--count", "5",
				"--power", "70", "--verify",
				"--status", "D:/jobs/job-1/status.json", "--status-interval", "2000",
				"--control", "D:/jobs/job-1/control-2.txt",
			},
		},
		{
			name: "8_paths_with_spaces",
			spec: SearchSpec{
				Power: 65, Verify: true,
				OutDir: "C:/Program Data/My Jobs/job 1", StatusPath: "C:/Program Data/My Jobs/job 1/status.json",
				ControlPath: "C:/Program Data/My Jobs/job 1/control-1.txt",
				Targets:     []TargetSpec{{Suffixes: []string{"OK"}}},
			},
			want: []string{
				"--mode", "tg-wallet", "--form", "uq", "--net", "mainnet",
				"--out", "C:/Program Data/My Jobs/job 1",
				"--power", "65", "--verify",
				"--status", "C:/Program Data/My Jobs/job 1/status.json", "--status-interval", "2000",
				"--control", "C:/Program Data/My Jobs/job 1/control-1.txt",
				"--target", "--suffix", "OK",
			},
		},
		{
			name: "9_explicit_checkpoint_path",
			spec: SearchSpec{
				Power: 65, Verify: true, CheckpointPath: "D:/ckpts/a.checkpoint",
				Targets: []TargetSpec{{Suffixes: []string{"AA"}}},
			},
			want: []string{
				"--mode", "tg-wallet", "--form", "uq", "--net", "mainnet",
				"--checkpoint", "D:/ckpts/a.checkpoint",
				"--power", "65", "--verify",
				"--target", "--suffix", "AA",
			},
		},
		{
			name: "10_reject_cyrillic_label_v1",
			spec: SearchSpec{
				Power: 65, Verify: true,
				Targets: []TargetSpec{{Label: "Паша", Suffixes: []string{"PASHA"}}},
			},
			wantErr: "ASCII",
		},
		{
			name: "11_reject_non_ascii_out_dir",
			spec: SearchSpec{
				Power: 65, Verify: true, OutDir: "D:/папка/job1",
				Targets: []TargetSpec{{Suffixes: []string{"AA"}}},
			},
			wantErr: "ASCII",
		},
		{
			name: "12_reject_non_ascii_status_path",
			spec: SearchSpec{
				Power: 65, Verify: true, StatusPath: "D:/папка/status.json",
				Targets: []TargetSpec{{Suffixes: []string{"AA"}}},
			},
			wantErr: "ASCII",
		},
		{
			name: "13_reject_non_ascii_control_path",
			spec: SearchSpec{
				Power: 65, Verify: true, ControlPath: "D:/папка/ctrl.txt",
				Targets: []TargetSpec{{Suffixes: []string{"AA"}}},
			},
			wantErr: "ASCII",
		},
		{
			name: "14_reject_non_ascii_resume",
			spec: SearchSpec{
				Power: 65, Verify: true, ResumeFile: "D:/папка/job.checkpoint",
			},
			wantErr: "ASCII",
		},
		{
			name: "15_reject_testnet_for_bip39",
			spec: SearchSpec{
				Mode: "bip39-12", Net: "testnet", Power: 65,
				Targets: []TargetSpec{{Suffixes: []string{"AA"}}},
			},
			wantErr: "testnet",
		},
		{
			name: "16_reject_power_out_of_range",
			spec: SearchSpec{
				Power: 0, Targets: []TargetSpec{{Suffixes: []string{"AA"}}},
			},
			wantErr: "power",
		},
		{
			name: "17_reject_status_interval_without_status",
			spec: SearchSpec{
				Power: 65, StatusInterval: 500,
				Targets: []TargetSpec{{Suffixes: []string{"AA"}}},
			},
			wantErr: "status_interval",
		},
		{
			name: "18_reject_status_interval_too_small",
			spec: SearchSpec{
				Power: 65, StatusPath: "D:/s.json", StatusInterval: 50,
				Targets: []TargetSpec{{Suffixes: []string{"AA"}}},
			},
			wantErr: "status_interval",
		},
		{
			name: "19_reject_empty_targets",
			spec: SearchSpec{Power: 65},
			wantErr: "at least one target",
		},
		{
			name: "20_reject_target_without_patterns",
			spec: SearchSpec{Power: 65, Targets: []TargetSpec{{Label: "EMPTY"}}},
			wantErr: "at least one prefix or suffix",
		},
		{
			name: "21_reject_label_starting_with_dash",
			spec: SearchSpec{Power: 65, Targets: []TargetSpec{{Label: "--bad", Suffixes: []string{"AA"}}}},
			wantErr: "start with '-'",
		},
		{
			name: "22_reject_invalid_mode",
			spec: SearchSpec{Mode: "solana", Power: 65, Targets: []TargetSpec{{Suffixes: []string{"AA"}}}},
			wantErr: "invalid mode",
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			got, err := BuildSearchArgs(tc.spec)
			if tc.wantErr != "" {
				if err == nil {
					t.Fatalf("expected error containing %q, got args %v", tc.wantErr, got)
				}
				if !strings.Contains(err.Error(), tc.wantErr) {
					t.Fatalf("error %q does not contain %q", err.Error(), tc.wantErr)
				}
				return
			}
			if err != nil {
				t.Fatalf("unexpected error: %v", err)
			}
			if !reflect.DeepEqual(got, tc.want) {
				t.Fatalf("argv mismatch:\n got: %#v\nwant: %#v", got, tc.want)
			}
			// Invariant: UI never emits --derive or --random.
			if slices.Contains(got, "--derive") || slices.Contains(got, "--random") {
				t.Fatalf("forbidden flag --derive or --random appeared in %v", got)
			}
		})
	}
}

func TestUtilityArgBuildersNeverEmitDeriveOrStatusOnBench(t *testing.T) {
	rev, err := BuildRevealArgs("D:/jobs/job-1/job.checkpoint", "42")
	if err != nil {
		t.Fatalf("BuildRevealArgs: %v", err)
	}
	if slices.Contains(rev, "--derive") {
		t.Fatalf("BuildRevealArgs must never emit --derive: %v", rev)
	}
	if !reflect.DeepEqual(rev, []string{"--reveal", "D:/jobs/job-1/job.checkpoint", "42", "--json"}) {
		t.Fatalf("unexpected reveal args: %v", rev)
	}
	if _, err := BuildRevealArgs("D:/jobs/job-1/job.checkpoint", "notanumber"); err == nil {
		t.Fatal("expected error for non-numeric reveal index")
	}
}

func TestBuildSearchArgsIgnoresUITargetsAndGroupMetadata(t *testing.T) {
	grp0 := 0
	spec := SearchSpec{
		Mode:   "tg-wallet",
		Form:   "uq",
		Net:    "mainnet",
		Power:  65,
		Verify: true,
		Targets: []TargetSpec{
			{Label: "XXXX", Suffixes: []string{"XXXX"}, Count: 1, Group: &grp0},
			{Label: "YYYY", Suffixes: []string{"YYYY"}, Count: 1, Group: &grp0},
		},
		UITargets: []TargetSpec{
			{Label: "XXXX", Suffixes: []string{"XXXX", "YYYY"}, Count: 1, AllPatterns: true},
		},
	}
	got, err := BuildSearchArgs(spec)
	if err != nil {
		t.Fatalf("BuildSearchArgs: %v", err)
	}
	for _, a := range got {
		if strings.Contains(a, "group") || strings.Contains(a, "ui_targets") {
			t.Fatalf("UI metadata leaked into C argv: %v", got)
		}
	}
	// Ensure both expanded targets are emitted and UITargets does not add extra --target flags.
	targetCount := 0
	for _, a := range got {
		if a == "--target" {
			targetCount++
		}
	}
	if targetCount != 2 {
		t.Fatalf("expected 2 --target flags, got %d in %v", targetCount, got)
	}

	bench, err := BuildBenchArgs("tg-wallet", "uq", "mainnet", 60, 100, 8, 0)
	if err != nil {
		t.Fatalf("BuildBenchArgs: %v", err)
	}
	if slices.Contains(bench, "--status") || slices.Contains(bench, "--control") {
		t.Fatalf("BuildBenchArgs must never emit --status or --control: %v", bench)
	}

	pi, err := BuildPatternInfoArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Tries: 1000, OutDir: "D:/ignored",
		StatusPath: "D:/s.json", ControlPath: "D:/c.txt",
		Targets: []TargetSpec{{Label: "H", Suffixes: []string{"HELLO"}}},
	})
	if err != nil {
		t.Fatalf("BuildPatternInfoArgs: %v", err)
	}
	for _, forbidden := range []string{"--tries", "--out", "--status", "--control", "--power"} {
		if slices.Contains(pi, forbidden) {
			t.Fatalf("BuildPatternInfoArgs emitted forbidden flag %s: %v", forbidden, pi)
		}
	}
}

func TestFormBothArgs(t *testing.T) {
	sa, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "both", Net: "mainnet", Power: 65, Device: 0, Verify: true,
		Targets: []TargetSpec{{Label: "H", Suffixes: []string{"HELLO"}}},
	})
	if err != nil {
		t.Fatalf("BuildSearchArgs(both): %v", err)
	}
	if !slices.Contains(sa, "both") {
		t.Fatalf("expected --form both in search args: %v", sa)
	}
	pi, err := BuildPatternInfoArgs(SearchSpec{
		Mode: "tg-wallet", Form: "both", Net: "mainnet", Power: 65,
		Targets: []TargetSpec{{Label: "H", Suffixes: []string{"HELLO"}}},
	})
	if err != nil {
		t.Fatalf("BuildPatternInfoArgs(both): %v", err)
	}
	if !slices.Contains(pi, "both") {
		t.Fatalf("expected --form both in pattern-info args: %v", pi)
	}
	bench, err := BuildBenchArgs("tg-wallet", "both", "mainnet", 15, 65, 0, 0)
	if err != nil {
		t.Fatalf("BuildBenchArgs(both): %v", err)
	}
	if !slices.Contains(bench, "both") {
		t.Fatalf("expected --form both in bench args: %v", bench)
	}
	if _, err := BuildBenchArgs("tg-wallet", "invalid", "mainnet", 15, 65, 0, 0); err == nil {
		t.Fatal("expected error for invalid form")
	}
}

func TestBuildArgsBackend(t *testing.T) {
	args, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Device: 0, Backend: "cuda",
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	})
	if err != nil {
		t.Fatalf("BuildSearchArgs(cuda): %v", err)
	}
	if !slices.Contains(args, "--backend") || !slices.Contains(args, "cuda") {
		t.Fatalf("expected --backend cuda in args: %v", args)
	}
	if _, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Device: 0, Backend: "bogus",
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	}); err == nil {
		t.Fatal("expected error for invalid backend")
	}
	bench, err := BuildBenchArgsWithBackend("tg-wallet", "uq", "mainnet", 15, 65, 0, 0, "cpu")
	if err != nil {
		t.Fatalf("BuildBenchArgsWithBackend(cpu): %v", err)
	}
	if !slices.Contains(bench, "--backend") || !slices.Contains(bench, "cpu") {
		t.Fatalf("expected --backend cpu in bench args: %v", bench)
	}
	if slices.Contains(bench, "--device") {
		t.Fatalf("BuildBenchArgsWithBackend(device=0, cpu) must omit --device so C auto-remaps to Host CPU: %v", bench)
	}
	cpuSearch, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Device: 0, Backend: "cpu",
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	})
	if err != nil {
		t.Fatalf("BuildSearchArgs(cpu): %v", err)
	}
	if slices.Contains(cpuSearch, "--device") {
		t.Fatalf("BuildSearchArgs(device=0, cpu) must omit --device so C auto-remaps to Host CPU: %v", cpuSearch)
	}
	cpuSearchExplicit, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Device: 1, Backend: "cpu",
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	})
	if err != nil {
		t.Fatalf("BuildSearchArgs(device=1, cpu): %v", err)
	}
	if !slices.Contains(cpuSearchExplicit, "--device") || !slices.Contains(cpuSearchExplicit, "1") {
		t.Fatalf("BuildSearchArgs(device=1, cpu) must keep explicit --device 1: %v", cpuSearchExplicit)
	}
	cpuSearchExplicit0, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Devices: []int{0}, Backend: "cpu",
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	})
	if err != nil {
		t.Fatalf("BuildSearchArgs(Devices:[0], cpu): %v", err)
	}
	if !slices.Contains(cpuSearchExplicit0, "--device") || !slices.Contains(cpuSearchExplicit0, "0") {
		t.Fatalf("BuildSearchArgs(Devices:[0], cpu) must keep explicit --device 0: %v", cpuSearchExplicit0)
	}
	benchCPU1, err := BuildBenchArgsWithBackend("tg-wallet", "uq", "mainnet", 15, 65, 0, 1, "cpu")
	if err != nil || !slices.Contains(benchCPU1, "--device") || !slices.Contains(benchCPU1, "1") {
		t.Fatalf("BuildBenchArgsWithBackend(device=1, cpu) must keep --device 1: %v (err=%v)", benchCPU1, err)
	}
	benchCuda0, err := BuildBenchArgsWithBackend("tg-wallet", "uq", "mainnet", 15, 65, 0, 0, "cuda")
	if err != nil || slices.Contains(benchCuda0, "--device") {
		t.Fatalf("BuildBenchArgsWithBackend(device=0, cuda) must omit default --device 0 so C selects first CUDA device: %v (err=%v)", benchCuda0, err)
	}
	benchAuto0, err := BuildBenchArgsWithBackend("tg-wallet", "uq", "mainnet", 15, 65, 0, 0, "auto")
	if err != nil || slices.Contains(benchAuto0, "--device") {
		t.Fatalf("BuildBenchArgsWithBackend(device=0, auto) must omit default --device 0 to preserve cross-device fallback: %v (err=%v)", benchAuto0, err)
	}
	autoSearch, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Device: 0, Backend: "auto",
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	})
	if err != nil || slices.Contains(autoSearch, "--device") {
		t.Fatalf("BuildSearchArgs(device=0, auto) must omit --device 0 to preserve C cross-device fallback: %v (err=%v)", autoSearch, err)
	}
	pinned0, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Devices: []int{0}, Backend: "auto",
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	})
	if err != nil || !slices.Contains(pinned0, "--device") || !slices.Contains(pinned0, "0") {
		t.Fatalf("BuildSearchArgs(Devices:[0], auto) must pin --device 0: %v (err=%v)", pinned0, err)
	}
}

func TestBuildArgsMultiDevice(t *testing.T) {
	// Single element in Devices emits --device N.
	single, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Devices: []int{2},
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	})
	if err != nil {
		t.Fatalf("single Devices: %v", err)
	}
	if !slices.Contains(single, "--device") || slices.Contains(single, "--devices") {
		t.Fatalf("expected --device 2, got %v", single)
	}

	// Multiple elements emit --devices and optional --cpu-threads.
	multi, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Devices: []int{0, 1}, CPUThreads: 8,
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	})
	if err != nil {
		t.Fatalf("multi Devices: %v", err)
	}
	if !slices.Contains(multi, "--devices") || !slices.Contains(multi, "0,1") ||
		!slices.Contains(multi, "--cpu-threads") || !slices.Contains(multi, "8") {
		t.Fatalf("unexpected multi-device args: %v", multi)
	}

	// Duplicates and negative indices rejected.
	if _, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Devices: []int{0, 0},
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	}); err == nil {
		t.Fatal("expected error for duplicate device index")
	}
	if _, err := BuildSearchArgs(SearchSpec{
		Mode: "tg-wallet", Form: "uq", Net: "mainnet", Power: 65, Devices: []int{-1, 0},
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	}); err == nil {
		t.Fatal("expected error for negative device index")
	}
}

func TestBuildProbeEnvArgs(t *testing.T) {
	got := BuildProbeEnvArgs()
	want := []string{"--probe-env", "--json"}
	if !reflect.DeepEqual(got, want) {
		t.Fatalf("BuildProbeEnvArgs() = %v, want %v", got, want)
	}
}

func TestValidateTargetLabelLengthControlsAndPatternInfoUnlimited(t *testing.T) {
	// 63-byte label is allowed; 64-byte label is rejected (C MAX_TARGET_NAME = 64 including NUL).
	ok63 := strings.Repeat("A", 63)
	if _, err := BuildSearchArgs(SearchSpec{
		Power: 65, Targets: []TargetSpec{{Label: ok63, Suffixes: []string{"TON"}}},
	}); err != nil {
		t.Fatalf("expected 63-byte label to pass, got %v", err)
	}
	bad64 := strings.Repeat("A", 64)
	if _, err := BuildSearchArgs(SearchSpec{
		Power: 65, Targets: []TargetSpec{{Label: bad64, Suffixes: []string{"TON"}}},
	}); err == nil {
		t.Fatal("expected 64-byte label to be rejected in BuildSearchArgs")
	}
	if _, err := BuildPatternInfoArgs(SearchSpec{
		Targets: []TargetSpec{{Label: bad64, Suffixes: []string{"TON"}}},
	}); err == nil {
		t.Fatal("expected 64-byte label to be rejected in BuildPatternInfoArgs")
	}
	if _, err := BuildPatternInfoArgs(SearchSpec{
		Targets: []TargetSpec{{Label: "-flag", Suffixes: []string{"TON"}}},
	}); err == nil {
		t.Fatal("expected label starting with '-' to be rejected in BuildPatternInfoArgs")
	}

	// Control bytes rejected in patterns, labels, and paths.
	for _, ctrl := range []string{"\x00", "\x1b", "\x7f", "\r", "\n"} {
		if _, err := BuildSearchArgs(SearchSpec{
			Power: 65, Targets: []TargetSpec{{Suffixes: []string{"TON" + ctrl}}},
		}); err == nil {
			t.Fatalf("expected control char %q in pattern to be rejected", ctrl)
		}
		if _, err := BuildSearchArgs(SearchSpec{
			Power: 65, Targets: []TargetSpec{{Label: "T" + ctrl, Suffixes: []string{"TON"}}},
		}); err == nil {
			t.Fatalf("expected control char %q in label to be rejected", ctrl)
		}
		if _, err := BuildSearchArgs(SearchSpec{
			Power: 65, OutDir: "D:/jobs/j" + ctrl, Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
		}); err == nil {
			t.Fatalf("expected control char %q in out_dir to be rejected", ctrl)
		}
	}

	// Unlimited is allowed in BuildPatternInfoArgs (does not emit --count), rejected in BuildSearchArgs.
	if _, err := BuildPatternInfoArgs(SearchSpec{
		Targets: []TargetSpec{{Label: "U", Suffixes: []string{"TON"}, Unlimited: true}},
	}); err != nil {
		t.Fatalf("expected Unlimited=true to pass BuildPatternInfoArgs, got %v", err)
	}
	if _, err := BuildSearchArgs(SearchSpec{
		Power: 65, Targets: []TargetSpec{{Label: "U", Suffixes: []string{"TON"}, Unlimited: true}},
	}); err == nil {
		t.Fatal("expected Unlimited=true to fail BuildSearchArgs")
	}
}

func TestPriorityAndTargetsFileArgsAndFormat(t *testing.T) {
	args, err := BuildSearchArgs(SearchSpec{
		Mode:            "tg-wallet",
		Form:            "uq",
		Net:             "mainnet",
		Power:           65,
		Priority:        "above",
		Verify:          true,
		ControlPath:     "D:/jobs/j1/ctrl.txt",
		TargetsFilePath: "D:/jobs/j1/live-targets.txt",
		Targets:         []TargetSpec{{Label: "Alpha", Suffixes: []string{"TON"}, Count: 2}},
	})
	if err != nil {
		t.Fatalf("BuildSearchArgs valid priority/targets-file: %v", err)
	}
	if !slices.Contains(args, "--priority") || !slices.Contains(args, "above") {
		t.Fatalf("expected --priority above in args: %v", args)
	}
	if !slices.Contains(args, "--targets-file") || !slices.Contains(args, "D:/jobs/j1/live-targets.txt") {
		t.Fatalf("expected --targets-file in args: %v", args)
	}

	// Reject invalid priority
	if _, err := BuildSearchArgs(SearchSpec{
		Power: 65, Priority: "realtime",
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	}); err == nil {
		t.Fatal("expected invalid priority realtime to fail")
	}
	// Reject targets_file_path without control_path
	if _, err := BuildSearchArgs(SearchSpec{
		Power: 65, TargetsFilePath: "D:/jobs/j1/live.txt",
		Targets: []TargetSpec{{Suffixes: []string{"TON"}}},
	}); err == nil {
		t.Fatal("expected targets_file_path without control_path to fail")
	}

	// FormatLiveTargets roundtrip format checks
	raw, err := FormatLiveTargets([]TargetSpec{
		{Label: "Alpha", Prefixes: []string{"ATON"}, Suffixes: []string{"_PRO", "_VIP"}, IgnoreCase: true, Match: "or", AllPatterns: true, Count: 3},
		{Label: "Beta", Suffixes: []string{"777"}, Unlimited: true},
	})
	if err != nil {
		t.Fatalf("FormatLiveTargets: %v", err)
	}
	txt := string(raw)
	for _, want := range []string{
		"format = gramvanity-targets\nversion = 1\n",
		"[target]\nlabel = Alpha\n",
		"prefix = ATON\n",
		"suffix = _PRO\nsuffix = _VIP\n",
		"ignore_case = 1\nmatch = or\nall_patterns = 1\ncount = 3\n",
		"[target]\nlabel = Beta\nsuffix = 777\nignore_case = 0\nmatch = and\nall_patterns = 0\ncount = 0\n",
	} {
		if !strings.Contains(txt, want) {
			t.Fatalf("FormatLiveTargets output missing %q:\n%s", want, txt)
		}
	}
	if _, err := FormatLiveTargets(nil); err == nil {
		t.Fatal("expected empty FormatLiveTargets to fail")
	}
}

func TestTargetExcludesArgsAndFormat(t *testing.T) {
	spec := SearchSpec{
		Mode:   "tg-wallet",
		Form:   "uq",
		Net:    "mainnet",
		Power:  65,
		Verify: true,
		Targets: []TargetSpec{
			{Label: "T1", Prefixes: []string{"A", "B"}, Suffixes: []string{"XX", "YY"}, Excludes: []string{"B:YY"}, Match: "and", Count: 1},
		},
	}
	sa, err := BuildSearchArgs(spec)
	if err != nil {
		t.Fatalf("BuildSearchArgs(excludes): %v", err)
	}
	if !slices.Contains(sa, "--exclude") || !slices.Contains(sa, "B:YY") {
		t.Fatalf("expected --exclude B:YY in search args: %v", sa)
	}
	pi, err := BuildPatternInfoArgs(spec)
	if err != nil {
		t.Fatalf("BuildPatternInfoArgs(excludes): %v", err)
	}
	if !slices.Contains(pi, "--exclude") || !slices.Contains(pi, "B:YY") {
		t.Fatalf("expected --exclude B:YY in pattern-info args: %v", pi)
	}
	raw, err := FormatLiveTargets(spec.Targets)
	if err != nil {
		t.Fatalf("FormatLiveTargets(excludes): %v", err)
	}
	if !strings.Contains(string(raw), "exclude = B:YY\n") {
		t.Fatalf("FormatLiveTargets missing exclude line:\n%s", string(raw))
	}

	// Reject excludes with match=or or malformed pair
	for _, bad := range []TargetSpec{
		{Prefixes: []string{"A", "B"}, Suffixes: []string{"XX", "YY"}, Excludes: []string{"B:YY"}, Match: "or"},
		{Prefixes: []string{"A", "B"}, Suffixes: []string{"XX", "YY"}, Excludes: []string{"B:YY"}, Match: "and", AllPatterns: true},
		{Prefixes: []string{"A"}, Excludes: []string{"A:XX"}, Match: "and"},
		{Prefixes: []string{"A", "B"}, Suffixes: []string{"XX", "YY"}, Excludes: []string{"BYY"}, Match: "and"},
		{Prefixes: []string{"A", "B"}, Suffixes: []string{"XX", "YY"}, Excludes: []string{"B:"}, Match: "and"},
		{Prefixes: []string{"A", "B"}, Suffixes: []string{"XX", "YY"}, Excludes: []string{":YY"}, Match: "and"},
	} {
		if _, err := BuildSearchArgs(SearchSpec{Power: 65, Targets: []TargetSpec{bad}}); err == nil {
			t.Fatalf("expected invalid excludes target %+v to fail", bad)
		}
	}
	// Contradictory Unlimited=true with Count > 0 must be rejected in FormatLiveTargets and BuildPatternInfoArgs.
	if _, err := FormatLiveTargets([]TargetSpec{{Suffixes: []string{"gram"}, Unlimited: true, Count: 5}}); err == nil {
		t.Fatal("expected FormatLiveTargets to reject Unlimited=true with Count > 0")
	}
	if _, err := BuildPatternInfoArgs(SearchSpec{Targets: []TargetSpec{{Suffixes: []string{"gram"}, Unlimited: true, Count: 5}}}); err == nil {
		t.Fatal("expected BuildPatternInfoArgs to reject Unlimited=true with Count > 0")
	}
}
