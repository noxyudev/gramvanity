package diag

import (
	"context"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"gramvanity/ui/internal/i18n"
)

func TestParseBenchRateENAndRU(t *testing.T) {
	cases := []struct {
		in   string
		want float64
		ok   bool
	}{
		{"GPU RTX 4070; self-test OK\nbench tg-wallet: 645609 phrases/s over 600 s (batch 16384, power 100%)", 645609, true},
		{"bench tg-wallet: 405437 фраз/с за 600 с (пакет 16384, мощность 65%)", 405437, true},
		{"bench ton-24: 3557.5 phrases/s over 300 s", 3557.5, true},
		{"bench tg-wallet: no batch finished in 5 s", 0, false},
		{"", 0, false},
	}
	for _, tc := range cases {
		got, ok := ParseBenchRate(tc.in)
		if ok != tc.ok || got != tc.want {
			t.Fatalf("ParseBenchRate(%q) = (%v, %v), want (%v, %v)", tc.in, got, ok, tc.want, tc.ok)
		}
	}
}

func TestRunDoctorWithoutGPUAndZeroSecrets(t *testing.T) {
	root := t.TempDir()
	searchBin := filepath.Join(root, "opencl", "gramvanity")
	verifierBin := filepath.Join(root, "verify-go", "w5addr")
	if err := os.MkdirAll(filepath.Dir(searchBin), 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(searchBin, []byte("stub"), 0o700); err != nil {
		t.Fatal(err)
	}

	rep := RunDoctor(context.Background(), root, searchBin, verifierBin, "1.3.0-test")
	if !rep.OK {
		t.Fatalf("expected doctor OK (missing verifier/GPU are warnings, not fatal): %+v", rep)
	}
	if !rep.RootASCII {
		t.Fatal("expected RootASCII=true")
	}
	txt := FormatDoctorText(rep, i18n.EN)
	if !strings.Contains(txt, "Doctor: OK") {
		t.Fatalf("unexpected doctor text:\n%s", txt)
	}
	txtRU := FormatDoctorText(rep, i18n.RU)
	if !strings.Contains(txtRU, "Диагностика: OK") {
		t.Fatalf("unexpected RU doctor text:\n%s", txtRU)
	}
	if strings.Contains(strings.ToLower(txt), "phrase") || strings.Contains(strings.ToLower(txt), "token") {
		t.Fatalf("doctor output must never contain secrets: %s", txt)
	}
	wantKeys := map[string]string{
		"writable_dirs":   "doc_detail_dirs_writable",
		"verifier_binary": "doc_detail_verifier_missing",
	}
	for name, wantKey := range wantKeys {
		found := false
		for _, c := range rep.Checks {
			if c.Name == name && c.DetailKey == wantKey {
				found = true
				break
			}
		}
		if !found {
			t.Fatalf("expected check %q to carry detail_key %q, got %+v", name, wantKey, rep.Checks)
		}
	}
}

func TestRunDoctorWithMockProbeEnv(t *testing.T) {
	// Skip on Windows where shell scripts aren't directly executable via os/exec.
	if os.PathSeparator == '\\' {
		t.Skip("shell stub test runs on POSIX only")
	}
	root := t.TempDir()
	searchBin := filepath.Join(root, "opencl", "gramvanity")
	verifierBin := filepath.Join(root, "verify-go", "w5addr")
	if err := os.MkdirAll(filepath.Dir(searchBin), 0o700); err != nil {
		t.Fatal(err)
	}
	// Make --list-devices fail to prove RunDoctor skips the second probe when devices[] is present.
	stub := `#!/bin/sh
if [ "$1" = "--probe-env" ]; then
  echo '{"v":1,"os":"linux","cpu":{"cores":8,"best_simd":"avx2","simd_mask":2},"pci_gpus":[{"vendor_id":4098,"device_id":5710,"vendor":"amd","name":"amd PCI 1002:164e","slot":"0000:0a:00.0","basic_adapter":false}],"icd_count":0,"dri_permission_denied":false,"w5addr":{"ok":false,"path":""},"probes":{},"device_count":1,"devices":[{"index":0,"name":"Host CPU","version":"CPU AVX2","compute_units":8,"device_key":"cpu:host","backend":"cpu"}],"missing_deps":[{"code":"opencl_icd_loader_missing","severity":"warn","packages":{"apt":"ocl-icd-libopencl1","dnf":"ocl-icd","pacman":"ocl-icd","zypper":"libOpenCL1"},"url":"","command":"","summary":"OpenCL ICD loader missing"}]}'
  exit 0
fi
echo "list-devices must not be called when probe-env includes devices[]" >&2
exit 1
`
	if err := os.WriteFile(searchBin, []byte(stub), 0o700); err != nil {
		t.Fatal(err)
	}
	rep := RunDoctor(context.Background(), root, searchBin, verifierBin, "1.3.0-test")
	if !rep.OK {
		t.Fatalf("expected doctor OK: %+v", rep)
	}
	if rep.EnvReport == nil || len(rep.EnvReport.MissingDeps) != 1 || rep.EnvReport.MissingDeps[0].Code != "opencl_icd_loader_missing" {
		t.Fatalf("expected parsed EnvReport, got %+v", rep.EnvReport)
	}
	if len(rep.Devices) != 1 || rep.Devices[0].Name != "Host CPU" {
		t.Fatalf("expected devices from probe-env, got %+v", rep.Devices)
	}
	foundWarn := false
	for _, c := range rep.Checks {
		if c.Name == "env_probe" && c.Status == "warn" && strings.Contains(c.Detail, "opencl_icd_loader_missing") {
			foundWarn = true
		}
	}
	if !foundWarn {
		t.Fatalf("expected env_probe warn check, got %+v", rep.Checks)
	}
}

func TestRunDoctorFallbackWhenProbeEnvUnsupported(t *testing.T) {
	if os.PathSeparator == '\\' {
		t.Skip("shell stub test runs on POSIX only")
	}
	root := t.TempDir()
	searchBin := filepath.Join(root, "opencl", "gramvanity")
	verifierBin := filepath.Join(root, "verify-go", "w5addr")
	if err := os.MkdirAll(filepath.Dir(searchBin), 0o700); err != nil {
		t.Fatal(err)
	}
	stub := `#!/bin/sh
if [ "$1" = "--probe-env" ]; then
  echo "unknown flag --probe-env" >&2
  exit 1
fi
if [ "$1" = "--list-devices" ]; then
  echo '{"v":1,"devices":[{"index":0,"name":"Legacy CPU","version":"CPU","compute_units":4,"device_key":"cpu:host","backend":"cpu"}]}'
  exit 0
fi
exit 1
`
	if err := os.WriteFile(searchBin, []byte(stub), 0o700); err != nil {
		t.Fatal(err)
	}
	rep := RunDoctor(context.Background(), root, searchBin, verifierBin, "1.3.0-test")
	if !rep.OK {
		t.Fatalf("expected doctor OK on fallback: %+v", rep)
	}
	if len(rep.Devices) != 1 || rep.Devices[0].Name != "Legacy CPU" {
		t.Fatalf("expected fallback device list, got %+v", rep.Devices)
	}
}

func TestParseBenchDevice(t *testing.T) {
	cases := []struct {
		name    string
		out     string
		wantN   string
		wantBe  string
		wantVer string
		wantOK  bool
	}{
		{
			name:    "gpu_cuda",
			out:     "Device NVIDIA GeForce RTX 4070 Ti SUPER [cuda, CUDA 13.1]; self-test OK (PBKDF2) in 0.4 s\nbench tg-wallet: 210000 phrases/s\n",
			wantN:   "NVIDIA GeForce RTX 4070 Ti SUPER",
			wantBe:  "cuda",
			wantVer: "CUDA 13.1",
			wantOK:  true,
		},
		{
			name:    "brackets_in_name_and_empty_runtime",
			out:     "Device AMD Radeon [R5] Graphics [opencl, ]; self-test OK in 0.9 s\n",
			wantN:   "AMD Radeon [R5] Graphics",
			wantBe:  "opencl",
			wantVer: "",
			wantOK:  true,
		},
		{
			name:    "fallback_to_cpu",
			out:     "warning: device 0 failed, trying fallback device 1\nDevice Host CPU [cpu, CPU AVX-512F (16 threads)]; self-test OK in 0.2 s\nbench tg-wallet: 4200 phrases/s\n",
			wantN:   "Host CPU",
			wantBe:  "cpu",
			wantVer: "CPU AVX-512F (16 threads)",
			wantOK:  true,
		},
		{
			name:    "ru_output",
			out:     "Устройство Host CPU [cpu, CPU AVX2 (8 threads)]; self-test пройден за 0.3 с\n",
			wantN:   "Host CPU",
			wantBe:  "cpu",
			wantVer: "CPU AVX2 (8 threads)",
			wantOK:  true,
		},
		{
			name:   "missing_line",
			out:    "bench tg-wallet: 12345 phrases/s\n",
			wantOK: false,
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			n, be, ver, ok := ParseBenchDevice(tc.out)
			if ok != tc.wantOK || n != tc.wantN || be != tc.wantBe || ver != tc.wantVer {
				t.Fatalf("ParseBenchDevice = (%q, %q, %q, %v), want (%q, %q, %q, %v)",
					n, be, ver, ok, tc.wantN, tc.wantBe, tc.wantVer, tc.wantOK)
			}
		})
	}
}
