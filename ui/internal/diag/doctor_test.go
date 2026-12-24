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
}
