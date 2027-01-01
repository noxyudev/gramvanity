// Package search builds validated CLI arguments for opencl/gramvanity,
// decodes status.json/run.lock/JSON utility responses, and supervises
// the detached search process without pipes.
package search

import (
	"errors"
	"fmt"
	"strconv"
	"strings"

	"gramvanity/ui/internal/lock"
)

// TargetSpec describes one vanity target block in a SearchSpec.
type TargetSpec struct {
	Label       string   `json:"label"`
	Prefixes    []string `json:"prefixes"`
	Suffixes    []string `json:"suffixes"`
	Excludes    []string `json:"excludes,omitempty"` // excluded "prefix:suffix" pairs (AND targets only)
	IgnoreCase  bool     `json:"ignore_case"`
	Match       string   `json:"match"` // "and" | "or"
	Count       uint64   `json:"count"` // 0 means default (1); positive values emit --count N
	Unlimited   bool     `json:"unlimited,omitempty"`
	AllPatterns bool     `json:"all_patterns"`
	OutDir      string   `json:"out_dir,omitempty"`
	Group       *int     `json:"group,omitempty"` // optional UI target group index (UI metadata only, never sent to C)
}

// SearchSpec is the UI's job configuration translated into gramvanity CLI argv.
// Random mode and --derive are intentionally absent from v1 UI specs.
type SearchSpec struct {
	Mode               string       `json:"mode"` // tg-wallet | bip39-12 | bip39-24 | ton-24
	Form               string       `json:"form"` // uq | eq | both
	Net                string       `json:"net"`  // mainnet | testnet
	Power              int          `json:"power"`
	Priority           string       `json:"priority,omitempty"` // below | normal | above | high
	Threads            int          `json:"threads"`
	Device             int          `json:"device"`
	Devices            []int        `json:"devices,omitempty"`
	CPUThreads         int          `json:"cpu_threads,omitempty"`
	Backend            string       `json:"backend,omitempty"` // auto | cuda | opencl | cpu
	Verify             bool         `json:"verify"`
	OutDir             string       `json:"out_dir"`
	StatusPath         string       `json:"status_path"`
	StatusInterval     int          `json:"status_interval"`
	ControlPath        string       `json:"control_path"`
	TargetsFilePath    string       `json:"targets_file_path,omitempty"`
	CheckpointPath     string       `json:"checkpoint_path,omitempty"`
	CheckpointInterval int          `json:"checkpoint_interval,omitempty"`
	Tries              uint64       `json:"tries,omitempty"`
	StopAfter          uint64       `json:"stop_after,omitempty"`
	StartOffset        uint64       `json:"start_offset,omitempty"`
	ResumeFile         string       `json:"resume_file,omitempty"`
	ResumeCount        uint64       `json:"resume_count,omitempty"`
	Lang               string       `json:"lang,omitempty"`
	Targets            []TargetSpec `json:"targets,omitempty"`
	UITargets          []TargetSpec `json:"ui_targets,omitempty"` // original unexpanded UI targets (UI metadata only, never sent to C)
}

var validModes = map[string]bool{
	"tg-wallet": true,
	"bip39-12":  true,
	"bip39-24":  true,
	"ton-24":    true,
}

func validateASCIIPath(p, name string) error {
	if p == "" {
		return nil
	}
	if !lock.IsASCII(p) {
		return fmt.Errorf("%s must be an ASCII path in v1: %q", name, p)
	}
	if lock.HasControlASCII(p) {
		return fmt.Errorf("%s contains control characters", name)
	}
	return nil
}

func validatePatternList(list []string, kind string) error {
	for _, pat := range list {
		if pat == "" {
			return fmt.Errorf("empty %s pattern", kind)
		}
		if !lock.IsASCII(pat) {
			return fmt.Errorf("non-ASCII %s pattern: %q", kind, pat)
		}
		if lock.HasControlASCII(pat) {
			return fmt.Errorf("%s pattern contains control characters", kind)
		}
		if strings.ContainsAny(pat, " \t\r\n,") {
			return fmt.Errorf("invalid whitespace or comma in %s pattern: %q", kind, pat)
		}
	}
	return nil
}

// IsValidBackend reports whether b is a supported backend selector.
func IsValidBackend(b string) bool {
	return b == "auto" || b == "cuda" || b == "opencl" || b == "cpu"
}

// IsValidForm reports whether f is a supported address form selector.
func IsValidForm(f string) bool {
	return f == "uq" || f == "eq" || f == "both"
}

// IsValidPriority reports whether p is a supported OS process priority selector.
func IsValidPriority(p string) bool {
	return p == "below" || p == "normal" || p == "above" || p == "high"
}

// FormatLiveTargets validates and serializes targets into the strict "gramvanity-targets" v1
// text format read by opencl/gramvanity --targets-file during live hot-reload.
func FormatLiveTargets(targets []TargetSpec) ([]byte, error) {
	if len(targets) == 0 {
		return nil, errors.New("at least one target is required")
	}
	var b strings.Builder
	b.WriteString("format = gramvanity-targets\nversion = 1\n")
	for i, t := range targets {
		if err := validateTarget(t, true); err != nil {
			return nil, fmt.Errorf("target %d: %w", i+1, err)
		}
		b.WriteString("\n[target]\n")
		if t.Label != "" {
			b.WriteString("label = ")
			b.WriteString(t.Label)
			b.WriteByte('\n')
		}
		for _, p := range t.Prefixes {
			b.WriteString("prefix = ")
			b.WriteString(p)
			b.WriteByte('\n')
		}
		for _, s := range t.Suffixes {
			b.WriteString("suffix = ")
			b.WriteString(s)
			b.WriteByte('\n')
		}
		for _, ex := range t.Excludes {
			b.WriteString("exclude = ")
			b.WriteString(ex)
			b.WriteByte('\n')
		}
		if t.IgnoreCase {
			b.WriteString("ignore_case = 1\n")
		} else {
			b.WriteString("ignore_case = 0\n")
		}
		if t.Match == "or" {
			b.WriteString("match = or\n")
		} else {
			b.WriteString("match = and\n")
		}
		if t.AllPatterns {
			b.WriteString("all_patterns = 1\n")
		} else {
			b.WriteString("all_patterns = 0\n")
		}
		if t.Unlimited {
			b.WriteString("count = 0\n")
		} else {
			c := t.Count
			if c == 0 {
				c = 1
			}
			b.WriteString("count = ")
			b.WriteString(strconv.FormatUint(c, 10))
			b.WriteByte('\n')
		}
		if t.OutDir != "" {
			b.WriteString("out = ")
			b.WriteString(t.OutDir)
			b.WriteByte('\n')
		}
	}
	return []byte(b.String()), nil
}

func validateTarget(t TargetSpec, allowUnlimited bool) error {
	if t.Label != "" {
		if !lock.IsASCII(t.Label) {
			return fmt.Errorf("target label must be ASCII in v1 UI: %q", t.Label)
		}
		if strings.HasPrefix(t.Label, "-") {
			return fmt.Errorf("target label cannot start with '-': %q", t.Label)
		}
		if lock.HasControlASCII(t.Label) {
			return fmt.Errorf("target label contains control characters")
		}
		if len(t.Label) >= 64 {
			return fmt.Errorf("target label too long (%d bytes, max 63)", len(t.Label))
		}
	}
	if len(t.Prefixes) == 0 && len(t.Suffixes) == 0 {
		return errors.New("target requires at least one prefix or suffix pattern")
	}
	if err := validatePatternList(t.Prefixes, "prefix"); err != nil {
		return err
	}
	if err := validatePatternList(t.Suffixes, "suffix"); err != nil {
		return err
	}
	if len(t.Excludes) > 0 {
		if len(t.Prefixes) == 0 || len(t.Suffixes) == 0 || t.Match == "or" || t.AllPatterns {
			return errors.New("excludes require both prefixes and suffixes with match=and and all_patterns=false")
		}
		for _, ex := range t.Excludes {
			parts := strings.Split(ex, ":")
			if len(parts) != 2 || parts[0] == "" || parts[1] == "" {
				return fmt.Errorf("invalid exclude pair (expected prefix:suffix): %q", ex)
			}
			if err := validatePatternList([]string{parts[0]}, "exclude prefix"); err != nil {
				return err
			}
			if err := validatePatternList([]string{parts[1]}, "exclude suffix"); err != nil {
				return err
			}
		}
	}
	if t.Match != "" && t.Match != "and" && t.Match != "or" {
		return fmt.Errorf("invalid target match mode: %q", t.Match)
	}
	if t.Unlimited {
		if !allowUnlimited {
			return errors.New("unlimited target count is not supported by gramvanity CLI; specify a positive count")
		}
		if t.Count > 0 {
			return errors.New("cannot set both unlimited=true and positive count")
		}
	}
	if err := validateASCIIPath(t.OutDir, "target out_dir"); err != nil {
		return err
	}
	return nil
}

// BuildSearchArgs validates spec and builds the exact CLI argv for opencl/gramvanity.
// Never emits --derive or --random. On --resume, omits patterns and target blocks.
func BuildSearchArgs(spec SearchSpec) ([]string, error) {
	if spec.Lang != "" && spec.Lang != "en" && spec.Lang != "ru" {
		return nil, fmt.Errorf("unsupported lang: %q", spec.Lang)
	}
	if spec.Power < 1 || spec.Power > 100 {
		return nil, fmt.Errorf("power must be 1..100, got %d", spec.Power)
	}
	if spec.Priority != "" && !IsValidPriority(spec.Priority) {
		return nil, fmt.Errorf("invalid priority: %q", spec.Priority)
	}
	if spec.Threads < 0 {
		return nil, fmt.Errorf("threads must be >= 0, got %d", spec.Threads)
	}
	if spec.Device < 0 {
		return nil, fmt.Errorf("device must be >= 0, got %d", spec.Device)
	}
	if spec.CPUThreads < 0 || spec.CPUThreads > 1024 {
		return nil, fmt.Errorf("cpu_threads must be 0..1024, got %d", spec.CPUThreads)
	}
	if len(spec.Devices) > 32 {
		return nil, fmt.Errorf("too many devices selected (max 32), got %d", len(spec.Devices))
	}
	if len(spec.Devices) > 0 {
		seenDev := make(map[int]bool, len(spec.Devices))
		for _, d := range spec.Devices {
			if d < 0 {
				return nil, fmt.Errorf("devices entry must be >= 0, got %d", d)
			}
			if seenDev[d] {
				return nil, fmt.Errorf("duplicate device index in devices: %d", d)
			}
			seenDev[d] = true
		}
	}
	if spec.Backend != "" && !IsValidBackend(spec.Backend) {
		return nil, fmt.Errorf("invalid backend: %q", spec.Backend)
	}
	if spec.StatusPath != "" {
		if err := validateASCIIPath(spec.StatusPath, "status_path"); err != nil {
			return nil, err
		}
		iv := spec.StatusInterval
		if iv == 0 {
			iv = 2000
		}
		if iv < 100 || iv > 3600000 {
			return nil, fmt.Errorf("status_interval must be 100..3600000, got %d", iv)
		}
	} else if spec.StatusInterval != 0 {
		return nil, errors.New("status_interval requires status_path")
	}
	if err := validateASCIIPath(spec.ControlPath, "control_path"); err != nil {
		return nil, err
	}
	if err := validateASCIIPath(spec.TargetsFilePath, "targets_file_path"); err != nil {
		return nil, err
	}
	if spec.TargetsFilePath != "" && spec.ControlPath == "" {
		return nil, errors.New("targets_file_path requires control_path")
	}
	if err := validateASCIIPath(spec.OutDir, "out_dir"); err != nil {
		return nil, err
	}
	if err := validateASCIIPath(spec.CheckpointPath, "checkpoint_path"); err != nil {
		return nil, err
	}
	if err := validateASCIIPath(spec.ResumeFile, "resume_file"); err != nil {
		return nil, err
	}

	var args []string
	if spec.Lang != "" {
		args = append(args, "--lang", spec.Lang)
	}

	if spec.ResumeFile != "" {
		// Resume mode: checkpoint owns mode/form/net/targets/patterns; do NOT resend them.
		args = append(args, "--resume", spec.ResumeFile)
		if spec.Tries > 0 {
			args = append(args, "--tries", strconv.FormatUint(spec.Tries, 10))
		}
		if spec.StopAfter > 0 {
			args = append(args, "--stop-after", strconv.FormatUint(spec.StopAfter, 10))
		}
		if spec.ResumeCount > 0 {
			args = append(args, "--count", strconv.FormatUint(spec.ResumeCount, 10))
		}
		if spec.OutDir != "" {
			args = append(args, "--out", spec.OutDir)
		}
		if spec.CheckpointPath != "" {
			args = append(args, "--checkpoint", spec.CheckpointPath)
		}
	} else {
		mode := spec.Mode
		if mode == "" {
			mode = "tg-wallet"
		}
		if !validModes[mode] {
			return nil, fmt.Errorf("invalid mode: %q", mode)
		}
		form := spec.Form
		if form == "" {
			form = "uq"
		}
		if !IsValidForm(form) {
			return nil, fmt.Errorf("invalid form: %q", form)
		}
		net := spec.Net
		if net == "" {
			net = "mainnet"
		}
		if net != "mainnet" && net != "testnet" {
			return nil, fmt.Errorf("invalid net: %q", net)
		}
		if net == "testnet" && mode != "tg-wallet" {
			return nil, errors.New("testnet is only supported for tg-wallet mode")
		}
		if len(spec.Targets) == 0 {
			return nil, errors.New("at least one target is required")
		}
		for i, t := range spec.Targets {
			if err := validateTarget(t, false); err != nil {
				return nil, fmt.Errorf("target %d: %w", i+1, err)
			}
		}

		args = append(args, "--mode", mode, "--form", form, "--net", net)
		if spec.OutDir != "" {
			args = append(args, "--out", spec.OutDir)
		}
		if spec.CheckpointPath != "" {
			args = append(args, "--checkpoint", spec.CheckpointPath)
		}
		if spec.StartOffset > 0 {
			args = append(args, "--start-offset", strconv.FormatUint(spec.StartOffset, 10))
		}
		if spec.Tries > 0 {
			args = append(args, "--tries", strconv.FormatUint(spec.Tries, 10))
		}
		if spec.StopAfter > 0 {
			args = append(args, "--stop-after", strconv.FormatUint(spec.StopAfter, 10))
		}
	}

	// Common runtime flags.
	args = append(args, "--power", strconv.Itoa(spec.Power))
	if spec.Priority != "" && spec.Priority != "normal" {
		args = append(args, "--priority", spec.Priority)
	}
	if spec.Threads > 0 {
		args = append(args, "--threads", strconv.Itoa(spec.Threads))
	}
	if len(spec.Devices) > 1 {
		parts := make([]string, len(spec.Devices))
		for i, d := range spec.Devices {
			parts[i] = strconv.Itoa(d)
		}
		args = append(args, "--devices", strings.Join(parts, ","))
	} else if len(spec.Devices) == 1 {
		args = append(args, "--device", strconv.Itoa(spec.Devices[0]))
	} else if spec.Device > 0 {
		// Omit default --device 0 when Devices is empty so C keeps cross-device fallback
		// (GPU -> GPU1 -> CPU in auto mode) and backend-aware default device selection
		// (cpu/opencl/cuda remap on hybrid hosts). Explicit single-device pinning uses Devices:[0].
		args = append(args, "--device", strconv.Itoa(spec.Device))
	}
	if spec.CPUThreads > 0 {
		args = append(args, "--cpu-threads", strconv.Itoa(spec.CPUThreads))
	}
	if spec.Backend != "" {
		args = append(args, "--backend", spec.Backend)
	}
	if spec.Verify {
		args = append(args, "--verify")
	} else {
		args = append(args, "--no-verify")
	}
	if spec.CheckpointInterval > 0 {
		args = append(args, "--checkpoint-interval", strconv.Itoa(spec.CheckpointInterval))
	}
	if spec.StatusPath != "" {
		iv := spec.StatusInterval
		if iv == 0 {
			iv = 2000
		}
		args = append(args, "--status", spec.StatusPath, "--status-interval", strconv.Itoa(iv))
	}
	if spec.ControlPath != "" {
		args = append(args, "--control", spec.ControlPath)
	}
	if spec.TargetsFilePath != "" {
		args = append(args, "--targets-file", spec.TargetsFilePath)
	}

	// Target blocks come AFTER global --out so target-level --out never replaces job_dir.
	if spec.ResumeFile == "" {
		for _, t := range spec.Targets {
			args = append(args, "--target")
			if t.Label != "" {
				args = append(args, t.Label)
			}
			for _, p := range t.Prefixes {
				args = append(args, "--prefix", p)
			}
			for _, s := range t.Suffixes {
				args = append(args, "--suffix", s)
			}
			for _, ex := range t.Excludes {
				args = append(args, "--exclude", ex)
			}
			if t.IgnoreCase {
				args = append(args, "--ignore-case")
			}
			if t.Match != "" {
				args = append(args, "--match", t.Match)
			}
			if t.AllPatterns {
				args = append(args, "--all-patterns")
			}
			if t.Count > 0 {
				args = append(args, "--count", strconv.FormatUint(t.Count, 10))
			}
			if t.OutDir != "" {
				args = append(args, "--out", t.OutDir)
			}
		}
	}

	return args, nil
}

// BuildPatternInfoArgs builds CPU-only --pattern-info argv (no run-only flags).
func BuildPatternInfoArgs(spec SearchSpec) ([]string, error) {
	mode := spec.Mode
	if mode == "" {
		mode = "tg-wallet"
	}
	if !validModes[mode] {
		return nil, fmt.Errorf("invalid mode: %q", mode)
	}
	form := spec.Form
	if form == "" {
		form = "uq"
	}
	if !IsValidForm(form) {
		return nil, fmt.Errorf("invalid form: %q", form)
	}
	net := spec.Net
	if net == "" {
		net = "mainnet"
	}
	if net != "mainnet" && net != "testnet" {
		return nil, fmt.Errorf("invalid net: %q", net)
	}
	if net == "testnet" && mode != "tg-wallet" {
		return nil, errors.New("testnet is only supported for tg-wallet mode")
	}
	if len(spec.Targets) == 0 {
		return nil, errors.New("at least one target is required")
	}
	args := []string{"--pattern-info", "--mode", mode, "--form", form, "--net", net}
	if spec.Lang == "en" || spec.Lang == "ru" {
		args = append(args, "--lang", spec.Lang)
	}
	for i, t := range spec.Targets {
		tNoOut := t
		tNoOut.OutDir = ""
		if err := validateTarget(tNoOut, true); err != nil {
			return nil, fmt.Errorf("target %d: %w", i+1, err)
		}
		args = append(args, "--target")
		if t.Label != "" {
			args = append(args, t.Label)
		}
		for _, p := range t.Prefixes {
			args = append(args, "--prefix", p)
		}
		for _, s := range t.Suffixes {
			args = append(args, "--suffix", s)
		}
		for _, ex := range t.Excludes {
			args = append(args, "--exclude", ex)
		}
		if t.IgnoreCase {
			args = append(args, "--ignore-case")
		}
		if t.Match != "" {
			args = append(args, "--match", t.Match)
		}
		if t.AllPatterns {
			args = append(args, "--all-patterns")
		}
	}
	return args, nil
}

// BuildListDevicesArgs returns argv for --list-devices --json.
func BuildListDevicesArgs() []string {
	return []string{"--list-devices", "--json"}
}

// BuildCheckpointInfoArgs returns argv for --checkpoint-info FILE --json.
func BuildCheckpointInfoArgs(path string) ([]string, error) {
	if path == "" {
		return nil, errors.New("checkpoint path is required")
	}
	if err := validateASCIIPath(path, "checkpoint"); err != nil {
		return nil, err
	}
	return []string{"--checkpoint-info", path, "--json"}, nil
}

// BuildRevealArgs returns argv for --reveal FILE INDEX --json.
// The UI NEVER invokes --derive (its KEY argument would appear in argv).
func BuildRevealArgs(checkpointPath, index string) ([]string, error) {
	if checkpointPath == "" {
		return nil, errors.New("checkpoint path is required")
	}
	if err := validateASCIIPath(checkpointPath, "checkpoint"); err != nil {
		return nil, err
	}
	if _, err := strconv.ParseUint(index, 10, 64); err != nil {
		return nil, fmt.Errorf("invalid reveal index: %q", index)
	}
	return []string{"--reveal", checkpointPath, index, "--json"}, nil
}

// BuildMergeArgs returns argv for --checkpoint-merge --in ... [--out DIR].
func BuildMergeArgs(inputs []string, outDir string) ([]string, error) {
	if len(inputs) == 0 {
		return nil, errors.New("at least one checkpoint input is required")
	}
	if len(inputs) > 64 {
		return nil, errors.New("too many checkpoint inputs (max 64)")
	}
	args := []string{"--checkpoint-merge"}
	for _, in := range inputs {
		if in == "" {
			return nil, errors.New("empty checkpoint input")
		}
		if err := validateASCIIPath(in, "input"); err != nil {
			return nil, err
		}
		args = append(args, "--in", in)
	}
	if outDir != "" {
		if err := validateASCIIPath(outDir, "out_dir"); err != nil {
			return nil, err
		}
		args = append(args, "--out", outDir)
	}
	return args, nil
}

// BuildBenchArgs returns argv for --bench (never passes --status or --control).
func BuildBenchArgs(mode, form, net string, sec, power, threads, device int) ([]string, error) {
	return BuildBenchArgsWithBackend(mode, form, net, sec, power, threads, device, "")
}

// BuildBenchArgsWithBackend builds argv for --bench with an optional backend selector.
func BuildBenchArgsWithBackend(mode, form, net string, sec, power, threads, device int, backend string) ([]string, error) {
	if mode == "" {
		mode = "tg-wallet"
	}
	if !validModes[mode] {
		return nil, fmt.Errorf("invalid mode: %q", mode)
	}
	if form == "" {
		form = "uq"
	}
	if !IsValidForm(form) {
		return nil, fmt.Errorf("invalid form: %q", form)
	}
	if net == "" {
		net = "mainnet"
	}
	if net != "mainnet" && net != "testnet" {
		return nil, fmt.Errorf("invalid net: %q", net)
	}
	if net == "testnet" && mode != "tg-wallet" {
		return nil, errors.New("testnet is only supported for tg-wallet mode")
	}
	if sec < 1 || sec > 3600 {
		return nil, fmt.Errorf("bench duration must be 1..3600 seconds, got %d", sec)
	}
	if power < 1 || power > 100 {
		return nil, fmt.Errorf("power must be 1..100, got %d", power)
	}
	if device < 0 {
		return nil, fmt.Errorf("device must be >= 0, got %d", device)
	}
	if backend != "" && !IsValidBackend(backend) {
		return nil, fmt.Errorf("invalid backend: %q", backend)
	}
	args := []string{
		"--lang", "en",
		"--mode", mode,
		"--form", form,
		"--net", net,
		"--bench", strconv.Itoa(sec),
		"--power", strconv.Itoa(power),
	}
	if device > 0 {
		// Omit default --device 0 so C keeps cross-device fallback in auto mode and
		// backend-aware default device selection on hybrid hosts.
		args = append(args, "--device", strconv.Itoa(device))
	}
	if backend != "" {
		args = append(args, "--backend", backend)
	}
	if threads > 0 {
		args = append(args, "--threads", strconv.Itoa(threads))
	}
	return args, nil
}

// BuildSelftestArgs returns argv for --selftest-det.
func BuildSelftestArgs() []string {
	return []string{"--selftest-det"}
}

// BuildProbeEnvArgs returns argv for --probe-env --json.
func BuildProbeEnvArgs() []string {
	return []string{"--probe-env", "--json"}
}
