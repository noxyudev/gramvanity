// Package diag implements --doctor environment checks and benchmark output parsing
// without ever reading or emitting secrets, phrases, or tokens.
package diag

import (
	"context"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"strconv"
	"strings"
	"time"

	"gramvanity/ui/internal/config"
	"gramvanity/ui/internal/i18n"
	"gramvanity/ui/internal/lock"
	"gramvanity/ui/internal/search"
)

// CheckItem is one diagnostic check in DoctorReport.
type CheckItem struct {
	Name       string            `json:"name"`
	Status     string            `json:"status"` // "ok" | "warn" | "fail"
	Detail     string            `json:"detail"`
	DetailKey  string            `json:"detail_key,omitempty"`
	DetailArgs map[string]string `json:"detail_args,omitempty"`
}

// DoctorReport is the redacted diagnostic summary (never contains phrases, keys, or tokens).
type DoctorReport struct {
	V         int                 `json:"v"`
	OK        bool                `json:"ok"`
	Timestamp string              `json:"timestamp"`
	Version   string              `json:"version"`
	OS        string              `json:"os"`
	Arch      string              `json:"arch"`
	AppRoot   string              `json:"app_root"`
	RootASCII bool                `json:"root_ascii"`
	Checks    []CheckItem              `json:"checks"`
	Devices   []search.DeviceInfo      `json:"devices"`
	EnvReport *search.ProbeEnvResponse `json:"env_report,omitempty"`
}

var (
	benchRatePrimaryRe  = regexp.MustCompile(`(?i)bench\s+\S+:\s*([0-9]+(?:\.[0-9]+)?)\s*(?:phrases/s|фраз/с)`)
	benchRateFallbackRe = regexp.MustCompile(`(?i)([0-9]+(?:\.[0-9]+)?)\s*(?:phrases/s|фраз/с)`)
	// Matches C's init_gpu_and_selftest line: "Device <name> [<backend>, <runtime>]; self-test OK ..."
	// Uses greedy (.+) so GPU names containing brackets (e.g. "Radeon [R5]") parse cleanly,
	// and allows empty runtimeVer after the comma.
	benchDeviceRe = regexp.MustCompile(`(?m)^(?:Device|Устройство)\s+(.+)\s+\[([a-zA-Z0-9_+-]+),\s*([^\]]*)\];\s*(?:self-test\s+OK|self-test\s+пройден)`)
)

// ParseBenchDevice extracts the actual device name, backend, and runtime version reported by
// C's --bench output (after any auto-fallback between backends or devices).
func ParseBenchDevice(output string) (name, backend, runtimeVer string, ok bool) {
	matches := benchDeviceRe.FindAllStringSubmatch(output, -1)
	if len(matches) == 0 {
		return "", "", "", false
	}
	// Use the last self-test OK line in case an earlier device/backend printed diagnostics.
	m := matches[len(matches)-1]
	name = strings.TrimSpace(m[1])
	backend = strings.ToLower(strings.TrimSpace(m[2]))
	runtimeVer = strings.TrimSpace(m[3])
	if name == "" || backend == "" {
		return "", "", "", false
	}
	return name, backend, runtimeVer, true
}

// ParseBenchRate extracts the measured phrases/s from C's --bench stdout/stderr (EN or RU).
func ParseBenchRate(output string) (float64, bool) {
	m := benchRatePrimaryRe.FindStringSubmatch(output)
	if len(m) < 2 {
		m = benchRateFallbackRe.FindStringSubmatch(output)
	}
	if len(m) < 2 {
		return 0, false
	}
	v, err := strconv.ParseFloat(m[1], 64)
	if err != nil || v <= 0 {
		return 0, false
	}
	return v, true
}

func checkDirWritable(dir string) error {
	if err := lock.EnsureDir(dir, true); err != nil {
		return err
	}
	rnd, err := lock.GenerateHexToken(4)
	if err != nil {
		return err
	}
	probe := filepath.Join(dir, ".doctor-write-probe-"+rnd)
	f, err := os.OpenFile(probe, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0o600)
	if err != nil {
		return err
	}
	_ = f.Close()
	_ = os.Remove(probe)
	return nil
}

// RunDoctor inspects binaries, ASCII root, directory writability, config validity,
// and OpenCL devices. Works cleanly without a GPU and without a browser.
func RunDoctor(ctx context.Context, appRoot, searchBin, verifierBin, version string) DoctorReport {
	absRoot, err := filepath.Abs(appRoot)
	if err == nil {
		appRoot = absRoot
	}
	rep := DoctorReport{
		V:         1,
		OK:        true,
		Timestamp: time.Now().UTC().Format(time.RFC3339),
		Version:   version,
		OS:        runtime.GOOS,
		Arch:      runtime.GOARCH,
		AppRoot:   appRoot,
		RootASCII: lock.IsASCII(appRoot),
		Checks:    []CheckItem{},
		Devices:   []search.DeviceInfo{},
	}

	add := func(name, status, detail string) {
		if status == "fail" {
			rep.OK = false
		}
		rep.Checks = append(rep.Checks, CheckItem{Name: name, Status: status, Detail: detail})
	}
	addLoc := func(name, status, detail, key string, args map[string]string) {
		if status == "fail" {
			rep.OK = false
		}
		rep.Checks = append(rep.Checks, CheckItem{Name: name, Status: status, Detail: detail, DetailKey: key, DetailArgs: args})
	}

	// 1. ASCII application root
	if rep.RootASCII {
		add("app_root_ascii", "ok", appRoot)
	} else {
		addLoc("app_root_ascii", "fail", "non-ASCII application root is not supported in v1: "+appRoot,
			"doc_detail_root_non_ascii", map[string]string{"path": appRoot})
	}

	// 2. Search binary (opencl/gramvanity)
	searchFound := false
	if fi, err := os.Stat(searchBin); err == nil && !fi.IsDir() {
		searchFound = true
		add("search_binary", "ok", fmt.Sprintf("%s (%d bytes)", searchBin, fi.Size()))
	} else {
		addLoc("search_binary", "fail", "missing search binary: "+searchBin,
			"doc_detail_search_missing", map[string]string{"path": searchBin})
	}

	// 3. Verifier binary (verify-go/w5addr)
	if fi, err := os.Stat(verifierBin); err == nil && !fi.IsDir() {
		if runtime.GOOS != "windows" && fi.Mode()&0o111 == 0 {
			addLoc("verifier_binary", "warn", "w5addr verifier is not executable: "+verifierBin,
				"doc_detail_verifier_not_exec", map[string]string{"path": verifierBin})
		} else {
			add("verifier_binary", "ok", fmt.Sprintf("%s (%d bytes)", verifierBin, fi.Size()))
		}
	} else {
		addLoc("verifier_binary", "warn", "missing w5addr verifier (hits will be marked UNVERIFIED): "+verifierBin,
			"doc_detail_verifier_missing", map[string]string{"path": verifierBin})
	}

	// 4. Writable directories (config/, data/, logs/) — skip creating dirs under non-ASCII root.
	if !rep.RootASCII {
		addLoc("writable_dirs", "warn", "skipped because application root is non-ASCII", "doc_detail_dirs_skipped_ascii", nil)
	} else {
		var badDirs []string
		for _, sub := range []string{"config", "data", "logs"} {
			if err := checkDirWritable(filepath.Join(appRoot, sub)); err != nil {
				badDirs = append(badDirs, fmt.Sprintf("%s: %v", sub, err))
			}
		}
		if len(badDirs) == 0 {
			addLoc("writable_dirs", "ok", "config/, data/, logs/ are writable", "doc_detail_dirs_writable", nil)
		} else {
			add("writable_dirs", "fail", strings.Join(badDirs, "; "))
		}
	}

	// 5. Settings config validity
	store := config.NewStore(appRoot)
	if _, err := store.LoadSettings(); err != nil {
		addLoc("config_settings", "warn", "settings.json invalid: "+err.Error(),
			"doc_detail_settings_invalid", map[string]string{"err": err.Error()})
	} else {
		add("config_settings", "ok", store.SettingsPath())
	}

	// 6. Single-pass hardware & runtime probe (--probe-env --json includes devices[]),
	// falling back to --list-devices --json only if the binary does not support --probe-env.
	if searchFound {
		cli := &search.Client{BinPath: searchBin}
		var devList []search.DeviceInfo
		var listErr error
		gotDevices := false

		envRep, envErr := cli.ProbeEnv(ctx)
		if envErr == nil && envRep != nil {
			rep.EnvReport = envRep
			if len(envRep.MissingDeps) == 0 {
				addLoc("env_probe", "ok",
					fmt.Sprintf("PCI GPUs: %d, ICDs: %d, SIMD: %s", len(envRep.PCIGPUs), envRep.ICDCount, envRep.CPU.BestSIMD),
					"doc_detail_env_ok",
					map[string]string{
						"gpus": strconv.Itoa(len(envRep.PCIGPUs)),
						"icds": strconv.Itoa(envRep.ICDCount),
						"simd": envRep.CPU.BestSIMD,
					})
			} else {
				var warnCodes, infoCodes []string
				for _, d := range envRep.MissingDeps {
					if d.Severity == "warn" || d.Severity == "error" {
						warnCodes = append(warnCodes, d.Code)
					} else {
						infoCodes = append(infoCodes, d.Code)
					}
				}
				if len(warnCodes) > 0 {
					add("env_probe", "warn", strings.Join(warnCodes, ", "))
				} else {
					addLoc("env_probe", "ok",
						fmt.Sprintf("PCI GPUs: %d; info: %s", len(envRep.PCIGPUs), strings.Join(infoCodes, ", ")),
						"doc_detail_env_info",
						map[string]string{
							"gpus": strconv.Itoa(len(envRep.PCIGPUs)),
							"info": strings.Join(infoCodes, ", "),
						})
				}
			}
			if envRep.Devices != nil {
				devList = envRep.Devices
				gotDevices = true
			}
		} else if envErr != nil {
			addLoc("env_probe", "warn", "probe-env unavailable, using list-devices fallback: "+envErr.Error(),
				"doc_detail_env_fallback", map[string]string{"err": envErr.Error()})
		}

		if !gotDevices {
			devs, err := cli.ListDevices(ctx)
			listErr = err
			if err == nil && devs != nil {
				devList = devs.Devices
			}
		}

		if listErr != nil {
			addLoc("compute_devices", "warn", "could not query compute devices: "+listErr.Error(),
				"doc_detail_devices_error", map[string]string{"err": listErr.Error()})
		} else if len(devList) == 0 {
			addLoc("compute_devices", "warn", "no compute devices detected", "doc_detail_no_devices", nil)
		} else {
			rep.Devices = devList
			names := make([]string, 0, len(devList))
			for _, d := range devList {
				be := d.Backend
				if len(d.Backends) > 0 {
					be = strings.Join(d.Backends, ",")
				}
				if be != "" {
					names = append(names, fmt.Sprintf("[%d] %s (%s, %d CU)", d.Index, d.Name, be, d.ComputeUnits))
				} else {
					names = append(names, fmt.Sprintf("[%d] %s (%d CU)", d.Index, d.Name, d.ComputeUnits))
				}
			}
			add("compute_devices", "ok", strings.Join(names, "; "))
		}
	} else {
		addLoc("compute_devices", "warn", "skipped because search binary is missing", "doc_detail_devices_skipped", nil)
	}

	return rep
}

// FormatDoctorText renders a human-readable CLI doctor report in EN or RU.
func FormatDoctorText(rep DoctorReport, lang i18n.Lang) string {
	var b strings.Builder
	fmt.Fprintf(&b, "gramvanity-ui %s (%s/%s)\n", rep.Version, rep.OS, rep.Arch)
	fmt.Fprintf(&b, "%s: %s\n", lang.Tr("App root", "Корень установки"), rep.AppRoot)
	for _, c := range rep.Checks {
		tag := strings.ToUpper(c.Status)
		fmt.Fprintf(&b, "  [%-4s] %-16s %s\n", tag, c.Name, c.Detail)
	}
	if rep.EnvReport != nil {
		er := rep.EnvReport
		fmt.Fprintf(&b, "  PCI GPUs: %d, OpenCL ICDs: %d, SIMD: %s, w5addr: %v\n",
			len(er.PCIGPUs), er.ICDCount, er.CPU.BestSIMD, er.W5Addr.OK)
		for _, d := range er.MissingDeps {
			fmt.Fprintf(&b, "    [%s] %s: %s\n", strings.ToUpper(d.Severity), d.Code, d.Summary)
			if d.Command != "" {
				fmt.Fprintf(&b, "      cmd: %s\n", d.Command)
			}
			if d.URL != "" {
				fmt.Fprintf(&b, "      url: %s\n", d.URL)
			}
		}
	}
	if rep.OK {
		fmt.Fprintf(&b, "%s\n", lang.Tr("Doctor: OK", "Диагностика: OK"))
	} else {
		fmt.Fprintf(&b, "%s\n", lang.Tr("Doctor: ISSUES FOUND", "Диагностика: НАЙДЕНЫ ПРОБЛЕМЫ"))
	}
	return b.String()
}
