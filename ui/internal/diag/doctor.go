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
	Name   string `json:"name"`
	Status string `json:"status"` // "ok" | "warn" | "fail"
	Detail string `json:"detail"`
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
	Checks    []CheckItem         `json:"checks"`
	Devices   []search.DeviceInfo `json:"devices"`
}

var (
	benchRatePrimaryRe  = regexp.MustCompile(`(?i)bench\s+\S+:\s*([0-9]+(?:\.[0-9]+)?)\s*(?:phrases/s|фраз/с)`)
	benchRateFallbackRe = regexp.MustCompile(`(?i)([0-9]+(?:\.[0-9]+)?)\s*(?:phrases/s|фраз/с)`)
)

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

	// 1. ASCII application root
	if rep.RootASCII {
		add("app_root_ascii", "ok", appRoot)
	} else {
		add("app_root_ascii", "fail", "non-ASCII application root is not supported in v1: "+appRoot)
	}

	// 2. Search binary (opencl/gramvanity)
	searchFound := false
	if fi, err := os.Stat(searchBin); err == nil && !fi.IsDir() {
		searchFound = true
		add("search_binary", "ok", fmt.Sprintf("%s (%d bytes)", searchBin, fi.Size()))
	} else {
		add("search_binary", "fail", "missing search binary: "+searchBin)
	}

	// 3. Verifier binary (verify-go/w5addr)
	if fi, err := os.Stat(verifierBin); err == nil && !fi.IsDir() {
		add("verifier_binary", "ok", fmt.Sprintf("%s (%d bytes)", verifierBin, fi.Size()))
	} else {
		add("verifier_binary", "warn", "missing w5addr verifier (hits will be marked UNVERIFIED): "+verifierBin)
	}

	// 4. Writable directories (config/, data/, logs/) — skip creating dirs under non-ASCII root.
	if !rep.RootASCII {
		add("writable_dirs", "warn", "skipped because application root is non-ASCII")
	} else {
		var badDirs []string
		for _, sub := range []string{"config", "data", "logs"} {
			if err := checkDirWritable(filepath.Join(appRoot, sub)); err != nil {
				badDirs = append(badDirs, fmt.Sprintf("%s: %v", sub, err))
			}
		}
		if len(badDirs) == 0 {
			add("writable_dirs", "ok", "config/, data/, logs/ are writable")
		} else {
			add("writable_dirs", "fail", strings.Join(badDirs, "; "))
		}
	}

	// 5. Settings config validity
	store := config.NewStore(appRoot)
	if _, err := store.LoadSettings(); err != nil {
		add("config_settings", "warn", "settings.json invalid: "+err.Error())
	} else {
		add("config_settings", "ok", store.SettingsPath())
	}

	// 6. OpenCL devices (non-fatal if no GPU is present)
	if searchFound {
		cli := &search.Client{BinPath: searchBin}
		devs, err := cli.ListDevices(ctx)
		if err != nil {
			add("opencl_devices", "warn", "could not query OpenCL devices: "+err.Error())
		} else if len(devs.Devices) == 0 {
			add("opencl_devices", "warn", "no OpenCL GPU devices detected")
		} else {
			rep.Devices = devs.Devices
			names := make([]string, 0, len(devs.Devices))
			for _, d := range devs.Devices {
				names = append(names, fmt.Sprintf("[%d] %s (%d CU)", d.Index, d.Name, d.ComputeUnits))
			}
			add("opencl_devices", "ok", strings.Join(names, "; "))
		}
	} else {
		add("opencl_devices", "warn", "skipped because search binary is missing")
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
	if rep.OK {
		fmt.Fprintf(&b, "%s\n", lang.Tr("Doctor: OK", "Диагностика: OK"))
	} else {
		fmt.Fprintf(&b, "%s\n", lang.Tr("Doctor: ISSUES FOUND", "Диагностика: НАЙДЕНЫ ПРОБЛЕМЫ"))
	}
	return b.String()
}
