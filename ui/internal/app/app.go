// Package app wires dependencies, resolves the installation root, handles
// multi-instance CLI commands (--open, --stop, --list-instances, --doctor),
// and runs the sidecar lifecycle cleanly without terminating C searches on exit.
package app

import (
	"context"
	"encoding/json"
	"fmt"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"runtime"
	"sync"
	"syscall"
	"time"

	"gramvanity/ui/internal/config"
	"gramvanity/ui/internal/diag"
	"gramvanity/ui/internal/httpapi"
	"gramvanity/ui/internal/i18n"
	"gramvanity/ui/internal/lock"
	"gramvanity/ui/internal/search"
	"gramvanity/ui/internal/tray"
	"gramvanity/ui/web"
)

// Version is the gramvanity UI version string.
const Version = "1.3.0"

// Options holds parsed CLI options for gramvanity-ui.
type Options struct {
	AppRoot       string
	Port          int
	NoOpen        bool
	Background    bool
	Lang          i18n.Lang
	OpenExisting  bool
	StopInstances bool
	ListInstances bool
	Doctor        bool
	DoctorJSON    bool
	ExtraRoutes   httpapi.ExtraRoutesFunc
}

// ResolveAppRoot derives <app_root> from the running executable path
// (<app_root>/ui/gramvanity-ui(.exe)) without relying on CWD.
func ResolveAppRoot() (string, error) {
	exe, err := os.Executable()
	if err != nil {
		return "", err
	}
	if real, err := filepath.EvalSymlinks(exe); err == nil {
		exe = real
	}
	return filepath.Dir(filepath.Dir(exe)), nil
}

// SearchBinPath returns <app_root>/opencl/gramvanity(.exe).
func SearchBinPath(appRoot string) string {
	name := "gramvanity"
	if runtime.GOOS == "windows" {
		name += ".exe"
	}
	return filepath.Join(appRoot, "opencl", name)
}

// VerifierBinPath returns <app_root>/verify-go/w5addr(.exe).
func VerifierBinPath(appRoot string) string {
	name := "w5addr"
	if runtime.GOOS == "windows" {
		name += ".exe"
	}
	return filepath.Join(appRoot, "verify-go", name)
}

// OpenBrowser opens url in the user's default browser (best effort) and reaps the launcher.
func OpenBrowser(url string) error {
	var cmd *exec.Cmd
	switch runtime.GOOS {
	case "windows":
		cmd = exec.Command("rundll32", "url.dll,FileProtocolHandler", url)
	case "darwin":
		cmd = exec.Command("open", url)
	default:
		cmd = exec.Command("xdg-open", url)
	}
	if err := cmd.Start(); err != nil {
		return err
	}
	go func() { _ = cmd.Wait() }()
	return nil
}

// Run executes the gramvanity UI sidecar or one-shot instance command.
func Run(opts Options) error {
	root := opts.AppRoot
	if root == "" {
		var err error
		root, err = ResolveAppRoot()
		if err != nil {
			return fmt.Errorf("resolve app root: %w", err)
		}
	}
	absRoot, err := filepath.Abs(root)
	if err != nil {
		return fmt.Errorf("normalize app root: %w", err)
	}
	root = absRoot

	if opts.Doctor {
		return runDoctor(root, opts.Lang, opts.DoctorJSON)
	}

	if !lock.IsASCII(root) {
		return fmt.Errorf("%s: %s",
			opts.Lang.Tr("non-ASCII application root is not supported in v1",
				"не-ASCII путь установки не поддерживается в v1"), root)
	}

	if opts.ListInstances {
		return runListInstances(root, opts.Lang)
	}
	if opts.StopInstances {
		return runStopInstances(root, opts.Lang)
	}
	if opts.OpenExisting {
		live, err := lock.ListLiveInstances(root)
		if err == nil && len(live) > 0 {
			u := fmt.Sprintf("http://127.0.0.1:%d/", live[0].Port)
			fmt.Printf("%s: %s (pid=%d, launch=%s)\n",
				opts.Lang.Tr("Opening existing gramvanity UI instance",
					"Открываю существующий экземпляр gramvanity UI"),
				u, live[0].UIPID, live[0].LaunchID)
			if !opts.NoOpen && !opts.Background {
				_ = OpenBrowser(u)
			}
			return nil
		}
	}

	launchID, err := lock.GenerateLaunchID()
	if err != nil {
		return err
	}
	binPath := SearchBinPath(root)
	sup, err := search.NewSupervisor(root, binPath, launchID, 0)
	if err != nil {
		return err
	}
	client := &search.Client{BinPath: binPath}
	store := config.NewStore(root)

	srv, err := httpapi.New(httpapi.Config{
		AppRoot:     root,
		Supervisor:  sup,
		Client:      client,
		ConfigStore: store,
		WebFS:       web.FS(),
		Version:     Version,
		Port:        opts.Port,
		ExtraRoutes: opts.ExtraRoutes,
	})
	if err != nil {
		return err
	}
	sup.SetUIPort(srv.Port())

	// Write initial per-sidecar instance record (no raw tokens!).
	tok, err := lock.CurrentProcStart()
	if err != nil {
		_ = srv.Close()
		return err
	}
	if err := lock.SaveInstanceRecord(root, &lock.InstanceRecord{
		V:           1,
		LaunchID:    launchID,
		UIPID:       os.Getpid(),
		UIProcStart: tok,
		Port:        srv.Port(),
		Started:     float64(time.Now().UnixMilli()) / 1000.0,
	}); err != nil {
		fmt.Fprintf(os.Stderr, "warning: could not write instance record: %v\n", err)
	}

	// Adopt any live search from a previous sidecar or CLI run.
	if adopted, _ := sup.Adopt(); adopted {
		av := sup.View()
		fmt.Printf("%s: job=%s pid=%d read_only=%v\n",
			opts.Lang.Tr("Adopted live search", "Усыновлён живой поиск"),
			av.JobID, av.PID, av.ReadOnly)
	}
	sup.StartBackground()

	bootURL := srv.BootstrapURL()
	fmt.Printf("gramvanity UI %s\n", Version)
	fmt.Printf("%s: %s\n",
		opts.Lang.Tr("Open in browser (one-time link, 60s TTL)",
			"Откройте в браузере (одноразовая ссылка, TTL 60 с)"),
		bootURL)

	if !opts.NoOpen && !opts.Background {
		if err := OpenBrowser(bootURL); err != nil {
			fmt.Fprintf(os.Stderr, "%s: %v\n",
				opts.Lang.Tr("Could not launch browser automatically",
					"Не удалось автоматически открыть браузер"), err)
		}
	}

	sigCh := make(chan os.Signal, 2)
	signal.Notify(sigCh, os.Interrupt, syscall.SIGTERM)

	quitCh := make(chan struct{})
	var quitOnce sync.Once
	closeQuitOnce := func() { quitOnce.Do(func() { close(quitCh) }) }
	defer closeQuitOnce()

	var trayCtrl tray.Controller
	if cfg, cerr := store.LoadSettings(); cerr == nil && cfg.TrayEnabled {
		trayCtrl = tray.Start(tray.Callbacks{
			OnOpen: func() { _ = OpenBrowser(srv.BaseURL()) },
			OnStop: func() { _, _ = sup.Stop() },
			OnCopyLastAddr: func() {
				v := sup.View()
				if v.Status != nil && len(v.Status.RecentHits) > 0 {
					addr := v.Status.RecentHits[0].UQ
					if addr == "" {
						addr = v.Status.RecentHits[0].EQ
					}
					_ = tray.CopyClipboardText(addr)
				}
			},
			OnQuit: closeQuitOnce,
		})
	} else if runtime.GOOS != "windows" {
		// On Linux, keep notify-send controller active for background notifications.
		trayCtrl = tray.Start(tray.Callbacks{})
	}
	if trayCtrl != nil {
		defer trayCtrl.Close()
		subCh, unsub := sup.Subscribe()
		defer unsub()
		go func() {
			lastHits := -1
			lastRun := ""
			for {
				select {
				case <-quitCh:
					return
				case v, ok := <-subCh:
					if !ok {
						return
					}
					if v.Status == nil {
						continue
					}
					if v.Run != lastRun {
						lastRun = v.Run
						lastHits = v.Status.Hits
						continue
					}
					if lastHits >= 0 && v.Status.Hits > lastHits {
						trayCtrl.Notify("gramvanity",
							fmt.Sprintf("New vanity hit found (total: %d)", v.Status.Hits))
					}
					lastHits = v.Status.Hits
				}
			}
		}()
	}

	errCh := make(chan error, 1)
	go func() { errCh <- srv.Serve() }()

	select {
	case <-sigCh:
		fmt.Println(opts.Lang.Tr("\nShutting down gramvanity UI (running searches continue)...",
			"\nОстанавливаю gramvanity UI (запущенные поиски продолжают работу)..."))
	case <-quitCh:
		fmt.Println(opts.Lang.Tr("\nShutting down gramvanity UI from tray (running searches continue)...",
			"\nОстанавливаю gramvanity UI из трея (запущенные поиски продолжают работу)..."))
	case err := <-errCh:
		keepRec := sup.HasLiveOwnedJob()
		sup.Shutdown()
		if !keepRec {
			_ = lock.RemoveInstanceRecord(root, launchID)
		}
		return err
	}

	keepRec := sup.HasLiveOwnedJob()
	_ = srv.Close()
	sup.Shutdown()
	if !keepRec {
		_ = lock.RemoveInstanceRecord(root, launchID)
	}
	return nil
}

func runListInstances(root string, lang i18n.Lang) error {
	live, err := lock.ListLiveInstances(root)
	if err != nil {
		return err
	}
	if len(live) == 0 {
		fmt.Println(lang.Tr("No live gramvanity UI instances found.", "Живые экземпляры gramvanity UI не найдены."))
		return nil
	}
	for _, inst := range live {
		fmt.Printf("launch=%s pid=%d port=%d url=http://127.0.0.1:%d/\n",
			inst.LaunchID, inst.UIPID, inst.Port, inst.Port)
	}
	return nil
}

func runStopInstances(root string, lang i18n.Lang) error {
	live, err := lock.ListLiveInstances(root)
	if err != nil {
		return err
	}
	if len(live) == 0 {
		fmt.Println(lang.Tr("No live gramvanity UI instances to stop.", "Нет живых экземпляров gramvanity UI для остановки."))
		return nil
	}
	stopped := 0
	for _, inst := range live {
		if inst.UIPID == os.Getpid() {
			continue
		}
		sent, err := lock.SoftSignalVerified(inst.UIPID, inst.UIProcStart)
		if err == nil && sent {
			stopped++
			continue
		}
		if err := lock.TerminateVerified(inst.UIPID, inst.UIProcStart); err == nil {
			hasLiveJob := false
			for _, jr := range inst.Jobs {
				if jr.PID > 0 && jr.ProcStart != "" && jr.State != "exited" {
					if alive, verified, verr := lock.VerifyProcess(jr.PID, jr.ProcStart); verr == nil && alive && verified {
						hasLiveJob = true
						break
					}
				}
			}
			if !hasLiveJob {
				_ = lock.RemoveInstanceRecord(root, inst.LaunchID)
			}
			stopped++
		}
	}
	fmt.Printf("%s: %d\n",
		lang.Tr("Stopped gramvanity UI instances (searches left running)",
			"Остановлено экземпляров gramvanity UI (поиски продолжают работу)"), stopped)
	return nil
}

func runDoctor(root string, lang i18n.Lang, asJSON bool) error {
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	rep := diag.RunDoctor(ctx, root, SearchBinPath(root), VerifierBinPath(root), Version)
	if asJSON {
		enc := json.NewEncoder(os.Stdout)
		enc.SetIndent("", "  ")
		if err := enc.Encode(rep); err != nil {
			return err
		}
	} else {
		fmt.Print(diag.FormatDoctorText(rep, lang))
	}
	if !rep.OK {
		return fmt.Errorf("%s", lang.Tr("doctor checks reported failures", "диагностика обнаружила проблемы"))
	}
	return nil
}
