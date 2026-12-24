// fakesearch is a deterministic stub for opencl/gramvanity used in GPU-free Go tests.
package main

import (
	"encoding/json"
	"fmt"
	"os"
	"os/signal"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"time"

	"gramvanity/ui/internal/lock"
)

func main() {
	var (
		outDir      string
		statusPath  string
		controlPath string
		resumeFile  string
		patternInfo     bool
		listDevices     bool
		selftestDet     bool
		checkpointMerge bool
		mergeInputs     []string
		jsonOut         bool
		benchSec    int
		tries       uint64
		mode        = "tg-wallet"
		form        = "uq"
		net         = "mainnet"
		power       = 65
		device      = 0
		suffixes    []string
	)

	args := os.Args[1:]
	for i := 0; i < len(args); i++ {
		next := func() string {
			if i+1 < len(args) {
				i++
				return args[i]
			}
			return ""
		}
		switch args[i] {
		case "--out":
			outDir = next()
		case "--status":
			statusPath = next()
		case "--status-interval":
			_ = next()
		case "--control":
			controlPath = next()
		case "--resume":
			resumeFile = next()
		case "--mode":
			mode = next()
		case "--form":
			form = next()
		case "--net":
			net = next()
		case "--power":
			power, _ = strconv.Atoi(next())
		case "--device":
			device, _ = strconv.Atoi(next())
		case "--threads":
			_ = next()
		case "--tries":
			tries, _ = strconv.ParseUint(next(), 10, 64)
		case "--suffix":
			suffixes = append(suffixes, next())
		case "--prefix", "--target", "--count", "--match", "--checkpoint", "--checkpoint-interval", "--lang":
			_ = next()
		case "--pattern-info":
			patternInfo = true
		case "--list-devices":
			listDevices = true
		case "--selftest-det":
			selftestDet = true
		case "--json":
			jsonOut = true
		case "--bench":
			benchSec, _ = strconv.Atoi(next())
		case "--reveal":
			_ = next()
			idx := next()
			fmt.Printf(`{"v":1,"mode":"tg-wallet","index":"%s","phrase":"abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about letter advice cage absurd amount doctor acoustic avoid letter advice cage above","pub":"0000000000000000000000000000000000000000000000000000000000000000","spub":"1111111111111111111111111111111111111111111111111111111111111111","uq":"UQD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmKz_L","eq":"EQD4d2pzr-W4jzh1wOd52HrsH7rRagzkSUPC3_jCgMxmK8i8","net":"mainnet"}`+"\n", idx)
			return
		case "--checkpoint-info":
			_ = next()
			fmt.Println(`{"v":1,"mode":"tg-wallet","form":"uq","net":"mainnet","job_dir":null,"start":"0","next":"1000","s1_next":"1000","end":null,"done":"1000","unique_hits":"1","verified":"1","targets":[{"id":"t1","label":"HELLO","count":"1","hits":"1","out":null,"ignore_case":false,"match":"and","all_patterns":false,"prefix":[],"suffix":[{"pattern":"HELLO","hits":"1"}]}]}`)
			return
		case "--checkpoint-merge":
			checkpointMerge = true
		case "--in":
			mergeInputs = append(mergeInputs, next())
		}
	}

	if checkpointMerge {
		if len(mergeInputs) == 0 || outDir == "" {
			fmt.Fprintln(os.Stderr, "fakesearch: --checkpoint-merge requires --in and --out")
			os.Exit(1)
		}
		if _, err := os.Stat(filepath.Join(outDir, "job.checkpoint")); err == nil {
			fmt.Fprintln(os.Stderr, "fakesearch: output checkpoint already exists")
			os.Exit(1)
		}
		if err := os.MkdirAll(outDir, 0o700); err != nil {
			fmt.Fprintf(os.Stderr, "fakesearch: mkdir merge out: %v\n", err)
			os.Exit(1)
		}
		ckpt := filepath.Join(outDir, "job.checkpoint")
		if err := lock.WriteFileAtomic(ckpt, []byte("format = gramvanity-checkpoint\nversion = 1\n"), true); err != nil {
			fmt.Fprintf(os.Stderr, "fakesearch: write merged checkpoint: %v\n", err)
			os.Exit(1)
		}
		fmt.Printf("checkpoint merged: %s (%d inputs)\n", ckpt, len(mergeInputs))
		return
	}

	if selftestDet {
		fmt.Println("deterministic-search self-test passed: 0 failure(s)")
		return
	}
	if listDevices {
		if jsonOut {
			fmt.Println(`{"v":1,"devices":[{"index":0,"name":"Fake GPU 4090","version":"OpenCL 3.0 Fake","compute_units":64,"device_key":"uuid:0123456789abcdef0123456789abcdef","lock_file":"gpu-0123456789abcdef0123456789abcdef.lock"}]}`)
		} else {
			fmt.Println("[0] Fake GPU 4090, 64 compute units, OpenCL 3.0 Fake")
		}
		return
	}
	if patternInfo {
		suf := "HELLO"
		if len(suffixes) > 0 {
			suf = suffixes[0]
		}
		fmt.Printf(`{"ok":true,"v":1,"mode":"%s","form":"%s","net":"%s","targets":[{"id":"t1","label":"t1","prefix":[],"suffix":["%s"],"ignore_case":false,"match":"and","possible":true,"probability":1e-6,"expected":1000000}],"combined_expected":1000000}`+"\n", mode, form, net, suf)
		return
	}
	if benchSec > 0 {
		fmt.Printf("bench %s: 500000 phrases/s over %d s (batch 16384, power %d%%)\n", mode, benchSec, power)
		return
	}

	if outDir == "" && resumeFile != "" {
		outDir = filepath.Dir(resumeFile)
	}
	if outDir == "" {
		fmt.Fprintln(os.Stderr, "fakesearch: missing --out")
		os.Exit(1)
	}
	if err := os.MkdirAll(outDir, 0o700); err != nil {
		fmt.Fprintf(os.Stderr, "fakesearch: mkdir: %v\n", err)
		os.Exit(1)
	}

	runID, _ := lock.GenerateLaunchID()
	procTok, _ := lock.CurrentProcStart()
	pid := os.Getpid()

	// Write diagnostic run.lock
	rl := map[string]any{
		"v":          1,
		"pid":        pid,
		"proc_start": procTok,
		"run":        runID,
		"started":    float64(time.Now().UnixMilli()) / 1000.0,
		"mode":       mode,
		"form":       form,
		"net":        net,
		"device":     device,
		"device_key": "uuid:0123456789abcdef0123456789abcdef",
		"gpu":        "Fake GPU 4090",
		"job_dir":    outDir,
		"control":    nil,
	}
	if controlPath != "" {
		rl["control"] = controlPath
	}
	rlBytes, _ := json.Marshal(rl)
	rlPath := filepath.Join(outDir, "run.lock")
	_ = lock.WriteFileAtomic(rlPath, rlBytes, false)

	// Write fake checkpoint
	ckptPath := filepath.Join(outDir, "job.checkpoint")
	_ = lock.WriteFileAtomic(ckptPath, []byte("format = gramvanity-checkpoint\nversion = 1\n"), true)

	noStatus := os.Getenv("FAKESEARCH_NO_STATUS") == "1"
	writeStatus := func(state string, reason any, phrases uint64) {
		if statusPath == "" || noStatus {
			return
		}
		doc := map[string]any{
			"v":                1,
			"ts":               float64(time.Now().UnixMilli()) / 1000.0,
			"run":              runID,
			"pid":              pid,
			"state":            state,
			"reason":           reason,
			"message":          "",
			"job_dir":          outDir,
			"mode":             mode,
			"form":             form,
			"net":              net,
			"power":            power,
			"threads":          4,
			"device":           device,
			"gpu":              "Fake GPU 4090",
			"opencl":           "OpenCL 3.0 Fake",
			"verify":           true,
			"phrases":          strconv.FormatUint(phrases, 10),
			"rate":             420000.0,
			"hits":             0,
			"verified":         0,
			"skipped":          0,
			"index":            strconv.FormatUint(phrases, 10),
			"confirmed":        strconv.FormatUint(phrases, 10),
			"start":            "0",
			"end":              nil,
			"pct":              nil,
			"checkpoint":       ckptPath,
			"checkpoint_age_s": 1,
			"expected_phrases": 1000000,
			"chance":           0.01,
			"targets":          []any{},
			"targets_truncated": false,
			"recent_hits":      []any{},
		}
		if tries > 0 {
			doc["end"] = strconv.FormatUint(tries, 10)
			doc["pct"] = float64(phrases) * 100.0 / float64(tries)
		}
		b, _ := json.Marshal(doc)
		_ = lock.WriteFileAtomic(statusPath, b, false)
	}

	writeStatus("starting", nil, 0)
	fmt.Println("fakesearch started")

	ignoreStop := os.Getenv("FAKESEARCH_IGNORE_STOP") == "1"
	if ignoreStop {
		signal.Ignore(syscall.SIGTERM)
	}
	var done uint64
	for {
		writeStatus("searching", nil, done)
		if controlPath != "" && !ignoreStop {
			if b, err := os.ReadFile(controlPath); err == nil {
				tok := strings.ToLower(strings.TrimSpace(string(b)))
				if tok == "stop" {
					writeStatus("stopping", "control", done)
					time.Sleep(50 * time.Millisecond)
					_ = os.Remove(rlPath)
					writeStatus("stopped", "control", done)
					fmt.Println("stopped: control")
					return
				}
			}
		}
		if tries > 0 && done >= tries {
			_ = os.Remove(rlPath)
			writeStatus("completed", "tries_exhausted", done)
			fmt.Println("completed: range complete")
			return
		}
		time.Sleep(50 * time.Millisecond)
		done += 1000
	}
}
