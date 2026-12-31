package search

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"os/exec"
	"strings"
	"time"
)

// Client invokes one-shot CPU-only and diagnostic commands of opencl/gramvanity.
type Client struct {
	BinPath string
}

func (c *Client) runJSON(ctx context.Context, args []string) ([]byte, error) {
	cmd := exec.CommandContext(ctx, c.BinPath, args...)
	configureDetached(cmd)
	var stdout, stderr bytes.Buffer
	cmd.Stdout = &stdout
	cmd.Stderr = &stderr
	if err := cmd.Run(); err != nil {
		msg := strings.TrimSpace(stderr.String())
		if msg == "" {
			msg = err.Error()
		}
		return nil, fmt.Errorf("%s", msg)
	}
	return bytes.TrimSpace(stdout.Bytes()), nil
}

// PatternInfo runs --pattern-info (CPU-only, no GPU lock).
func (c *Client) PatternInfo(ctx context.Context, spec SearchSpec) (*PatternInfoResponse, error) {
	args, err := BuildPatternInfoArgs(spec)
	if err != nil {
		return nil, err
	}
	ctx, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	out, err := c.runJSON(ctx, args)
	if err != nil {
		return nil, err
	}
	var resp PatternInfoResponse
	if err := json.Unmarshal(out, &resp); err != nil {
		return nil, fmt.Errorf("decode pattern-info: %w", err)
	}
	return &resp, nil
}

// ListDevices runs --list-devices --json (no GPU lock, no context).
func (c *Client) ListDevices(ctx context.Context) (*DevicesResponse, error) {
	ctx, cancel := context.WithTimeout(ctx, 20*time.Second)
	defer cancel()
	out, err := c.runJSON(ctx, BuildListDevicesArgs())
	if err != nil {
		return nil, err
	}
	var resp DevicesResponse
	if err := json.Unmarshal(out, &resp); err != nil {
		return nil, fmt.Errorf("decode list-devices: %w", err)
	}
	return &resp, nil
}

// ProbeEnv runs --probe-env --json (no GPU lock, no files written, zero secrets).
func (c *Client) ProbeEnv(ctx context.Context) (*ProbeEnvResponse, error) {
	ctx, cancel := context.WithTimeout(ctx, 20*time.Second)
	defer cancel()
	out, err := c.runJSON(ctx, BuildProbeEnvArgs())
	if err != nil {
		return nil, err
	}
	var resp ProbeEnvResponse
	if err := json.Unmarshal(out, &resp); err != nil {
		return nil, fmt.Errorf("decode probe-env: %w", err)
	}
	return &resp, nil
}

// CheckpointInfo runs --checkpoint-info FILE --json (CPU-only).
func (c *Client) CheckpointInfo(ctx context.Context, path string) (*CheckpointInfoResponse, error) {
	args, err := BuildCheckpointInfoArgs(path)
	if err != nil {
		return nil, err
	}
	ctx, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	out, err := c.runJSON(ctx, args)
	if err != nil {
		return nil, err
	}
	var resp CheckpointInfoResponse
	if err := json.Unmarshal(out, &resp); err != nil {
		return nil, fmt.Errorf("decode checkpoint-info: %w", err)
	}
	return &resp, nil
}

// Reveal runs --reveal FILE INDEX --json in memory without logging the secret output
// and scrubs the raw stdout buffer before returning.
func (c *Client) Reveal(ctx context.Context, checkpointPath, index string) (*RevealResponse, error) {
	args, err := BuildRevealArgs(checkpointPath, index)
	if err != nil {
		return nil, err
	}
	ctx, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, c.BinPath, args...)
	configureDetached(cmd)
	var stdout, stderr bytes.Buffer
	stdout.Grow(4096)
	cmd.Stdout = &stdout
	cmd.Stderr = &stderr
	defer func() {
		b := stdout.Bytes()
		clear(b[:cap(b)])
		stdout.Reset()
	}()
	if err := cmd.Run(); err != nil {
		msg := strings.TrimSpace(stderr.String())
		if msg == "" {
			msg = err.Error()
		}
		return nil, fmt.Errorf("%s", msg)
	}
	out := bytes.TrimSpace(stdout.Bytes())
	var resp RevealResponse
	if err := json.Unmarshal(out, &resp); err != nil {
		return nil, fmt.Errorf("decode reveal: %w", err)
	}
	return &resp, nil
}

// MergeCheckpoints runs --checkpoint-merge --in ... [--out DIR].
func (c *Client) MergeCheckpoints(ctx context.Context, inputs []string, outDir string) (string, error) {
	args, err := BuildMergeArgs(inputs, outDir)
	if err != nil {
		return "", err
	}
	ctx, cancel := context.WithTimeout(ctx, 15*time.Second)
	defer cancel()
	out, err := c.runJSON(ctx, args)
	if err != nil {
		return "", err
	}
	return string(out), nil
}

// SelftestDet runs --selftest-det (CPU-only).
func (c *Client) SelftestDet(ctx context.Context) (string, error) {
	ctx, cancel := context.WithTimeout(ctx, 60*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, c.BinPath, BuildSelftestArgs()...)
	configureDetached(cmd)
	out, err := cmd.CombinedOutput()
	return string(out), err
}

// RunBench runs --bench without --status or --control and returns combined output.
func (c *Client) RunBench(ctx context.Context, mode, form, net string, sec, power, threads, device int) (string, error) {
	return c.RunBenchWithBackend(ctx, mode, form, net, sec, power, threads, device, "")
}

// RunBenchWithBackend runs --bench with an optional backend selector.
func (c *Client) RunBenchWithBackend(ctx context.Context, mode, form, net string, sec, power, threads, device int, backend string) (string, error) {
	args, err := BuildBenchArgsWithBackend(mode, form, net, sec, power, threads, device, backend)
	if err != nil {
		return "", err
	}
	cmd := exec.CommandContext(ctx, c.BinPath, args...)
	configureDetached(cmd)
	out, err := cmd.CombinedOutput()
	return string(out), err
}
