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
				"--power", "65", "--device", "0", "--verify",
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
				"--power", "100", "--device", "0", "--no-verify",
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
				"--power", "50", "--device", "0", "--verify",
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
				"--power", "65", "--device", "0", "--verify",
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
				"--power", "65", "--device", "0", "--verify",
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
				"--power", "70", "--device", "0", "--verify",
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
				"--power", "65", "--device", "0", "--verify",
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
				"--power", "65", "--device", "0", "--verify",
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
