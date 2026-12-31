package activate

import (
	"context"
	"encoding/json"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"

	"gramvanity/ui/internal/search"
)

func buildStubBin(t *testing.T, src, name string) string {
	t.Helper()
	dir := t.TempDir()
	goFile := filepath.Join(dir, "main.go")
	if err := os.WriteFile(goFile, []byte(src), 0o600); err != nil {
		t.Fatal(err)
	}
	exe := filepath.Join(dir, name)
	if runtime.GOOS == "windows" {
		exe += ".exe"
	}
	cmd := exec.Command("go", "build", "-o", exe, goFile)
	if out, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("build %s: %v\n%s", name, err, string(out))
	}
	return exe
}

func TestActionTimeout(t *testing.T) {
	if got := actionTimeout("check"); got != 45*time.Second {
		t.Fatalf("actionTimeout(check) = %v, want 45s", got)
	}
	if got := actionTimeout("send"); got != 240*time.Second {
		t.Fatalf("actionTimeout(send) = %v, want 240s", got)
	}
}

func TestActivatePipesPhraseViaStdinOnlyAndNeverReturnsPhrase(t *testing.T) {
	// Build fakesearch
	fakeSearch := filepath.Join(t.TempDir(), "fakesearch")
	if runtime.GOOS == "windows" {
		fakeSearch += ".exe"
	}
	cmd := exec.Command("go", "build", "-o", fakeSearch, "../../testdata/fakesearch")
	if out, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("build fakesearch: %v\n%s", err, string(out))
	}

	// Build fake w5addr that asserts --phrase - is used, phrase is NOT in argv, and reads phrase from stdin.
	fakeW5Src := `package main
import (
	"fmt"
	"io"
	"os"
	"strings"
)
func main() {
	for _, a := range os.Args[1:] {
		if strings.Contains(a, "abandon") {
			fmt.Fprintln(os.Stderr, "SECURITY VIOLATION: phrase in argv")
			os.Exit(2)
		}
	}
	b, _ := io.ReadAll(os.Stdin)
	words := strings.Fields(string(b))
	if len(words) != 24 {
		fmt.Fprintf(os.Stderr, "expected 24 words on stdin, got %d\n", len(words))
		os.Exit(3)
	}
	fmt.Printf("activate %s OK (stdin words=%d)\n", strings.Join(os.Args[1:], " "), len(words))
}
`
	fakeW5 := buildStubBin(t, fakeW5Src, "fakew5addr")
	ckpt := filepath.Join(t.TempDir(), "job.checkpoint")
	if err := os.WriteFile(ckpt, []byte("format = gramvanity-checkpoint\n"), 0o600); err != nil {
		t.Fatal(err)
	}

	cli := &search.Client{BinPath: fakeSearch}

	// 1. --send without ConfirmFunded must be rejected.
	if _, err := Run(context.Background(), cli, fakeW5, Request{
		Checkpoint: ckpt, Index: "0", Action: "send", ConfirmFunded: false,
	}); err == nil {
		t.Fatal("expected send without ConfirmFunded to be rejected")
	}

	// 2. --check passes phrase via stdin, never in argv, and response JSON never contains phrase.
	res, err := Run(context.Background(), cli, fakeW5, Request{
		Checkpoint: ckpt, Index: "0", Action: "check",
	})
	if err != nil {
		t.Fatalf("Run check: %v", err)
	}
	if !res.OK || !strings.Contains(res.Output, "--phrase -") || !strings.Contains(res.Output, "stdin words=24") {
		t.Fatalf("unexpected activate result: %+v", res)
	}
	rawJSON, _ := json.Marshal(res)
	if strings.Contains(string(rawJSON), "abandon") {
		t.Fatalf("activate JSON response MUST NEVER contain seed phrase: %s", string(rawJSON))
	}

	// 3. Requesting testnet on a mainnet checkpoint must be rejected (prevents address/network mismatch).
	if _, err := Run(context.Background(), cli, fakeW5, Request{
		Checkpoint: ckpt, Index: "0", Action: "check", Net: "testnet",
	}); err == nil || !strings.Contains(err.Error(), "does not match checkpoint network") {
		t.Fatalf("expected network mismatch error, got %v", err)
	}
}
