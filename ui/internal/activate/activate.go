// Package activate invokes verify-go/w5addr activate --phrase - by piping the revealed
// seed phrase strictly over stdin (never argv), wiping in-memory buffers immediately,
// and never returning the phrase to HTTP callers.
package activate

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"os/exec"
	"strings"
	"time"

	"gramvanity/ui/internal/search"
)

// Request configures one tg-wallet activation check or send operation.
type Request struct {
	Checkpoint    string `json:"checkpoint"`
	Index         string `json:"index"`
	Action        string `json:"action"` // "check" | "send"
	Net           string `json:"net"`    // "mainnet" | "testnet" (optional; defaults to checkpoint net)
	ConfirmFunded bool   `json:"confirm_funded"`
}

// Result is returned to the UI; it NEVER contains the seed phrase.
type Result struct {
	OK        bool   `json:"ok"`
	Action    string `json:"action"`
	Net       string `json:"net"`
	AddressUQ string `json:"address_uq"`
	AddressEQ string `json:"address_eq"`
	Output    string `json:"output"`
	Error     string `json:"error,omitempty"`
}

// Run reveals the phrase in Go memory, pipes it into `w5addr activate --phrase -`,
// wipes the phrase buffer, and returns the redacted activation output.
func Run(ctx context.Context, searchClient *search.Client, verifierBin string, req Request) (*Result, error) {
	if searchClient == nil || verifierBin == "" {
		return nil, errors.New("search client or w5addr verifier binary unavailable")
	}
	action := strings.ToLower(strings.TrimSpace(req.Action))
	if action != "check" && action != "send" {
		return nil, fmt.Errorf("invalid activate action %q (expected check or send)", req.Action)
	}
	if action == "send" && !req.ConfirmFunded {
		return nil, errors.New("sending activation requires explicit confirmation that the address is funded")
	}
	if req.Net != "" && req.Net != "mainnet" && req.Net != "testnet" {
		return nil, fmt.Errorf("invalid net %q (expected mainnet or testnet)", req.Net)
	}

	rev, err := searchClient.Reveal(ctx, req.Checkpoint, req.Index)
	if err != nil {
		return nil, fmt.Errorf("reveal phrase: %w", err)
	}
	phrase := strings.TrimSpace(rev.Phrase)
	// Clear string reference on struct ASAP.
	rev.Phrase = ""

	if rev.Mode != "tg-wallet" {
		return nil, fmt.Errorf("activation applies only to tg-wallet hits (got mode %q)", rev.Mode)
	}
	if phrase == "" {
		return nil, errors.New("revealed phrase is empty")
	}

	if req.Net != "" && rev.Net != "" && req.Net != rev.Net {
		return nil, fmt.Errorf("requested network %q does not match checkpoint network %q", req.Net, rev.Net)
	}
	net := req.Net
	if net == "" {
		net = rev.Net
	}
	if net == "" {
		net = "mainnet"
	}

	// Copy phrase into wipeable byte buffer for stdin ONLY (NEVER argv!).
	phraseBuf := []byte(phrase + "\n")
	defer func() {
		for i := range phraseBuf {
			phraseBuf[i] = 0
		}
	}()

	args := []string{"activate", "--phrase", "-", "--net", net}
	if action == "check" {
		args = append(args, "--check")
	} else {
		args = append(args, "--send")
	}

	runCtx, cancel := context.WithTimeout(ctx, actionTimeout(action))
	defer cancel()

	cmd := exec.CommandContext(runCtx, verifierBin, args...)
	configureHidden(cmd)
	cmd.Stdin = bytes.NewReader(phraseBuf)
	var combined bytes.Buffer
	cmd.Stdout = &combined
	cmd.Stderr = &combined

	runErr := cmd.Run()

	// Defense in depth: redact phrase if a tool ever echoed it back.
	outStr := strings.ReplaceAll(combined.String(), phrase, "[REDACTED]")
	res := &Result{
		OK:        runErr == nil,
		Action:    action,
		Net:       net,
		AddressUQ: rev.UQ,
		AddressEQ: rev.EQ,
		Output:    outStr,
	}
	if runErr != nil {
		res.Error = strings.ReplaceAll(runErr.Error(), phrase, "[REDACTED]")
	}
	return res, nil
}

// actionTimeout returns the execution budget for w5addr activate:
// --send polls on-chain confirmation for up to ~3 minutes in verify-go/tgactivate.go,
// so 240s avoids premature SIGKILL/context-deadline cancellation mid-broadcast.
func actionTimeout(action string) time.Duration {
	if action == "send" {
		return 240 * time.Second
	}
	return 45 * time.Second
}
