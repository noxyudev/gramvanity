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
const Version = "2.0.0"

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
			fmt.Println(opts.Lang.Tr(
				"Note: if you closed your browser and see 401, click Open in the system tray or run `gramvanity-ui --stop` and start again.",
				"Примечание: если браузер был закрыт и открывается 401, нажмите «Открыть» в системном трее или выполните `gramvanity-ui --stop` и запустите снова."))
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

	// Register OS signal & Windows named stop event BEFORE publishing the instance record
	// so `gramvanity-ui --stop` can never race startup and fall through to TerminateProcess.
	sigCh := make(chan os.Signal, 2)
	signal.Notify(sigCh, os.Interrupt, syscall.SIGTERM)
	defer signal.Stop(sigCh)

	stopEventCh, cleanupStopEvent := lock.WatchStopEvent(launchID)
	defer cleanupStopEvent()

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

	quitCh := make(chan struct{})
	var quitOnce sync.Once
	closeQuitOnce := func() { quitOnce.Do(func() { close(quitCh) }) }
	defer closeQuitOnce()

	var runClockMu sync.Mutex
	var activeRunID string
	var activeRunStart time.Time
	var activeRunFromLock bool
	initCfg, initCfgErr := store.LoadSettings()
	if initCfgErr != nil {
		fmt.Fprintf(os.Stderr, "warning: could not load settings.json (using defaults): %v\n", initCfgErr)
		initCfg = config.DefaultSettings()
	}
	cachedLang := "en"
	if initCfg.Lang == "ru" {
		cachedLang = "ru"
	}

	var trayCtrl tray.Controller
	if initCfg.TrayEnabled {
		trayCtrl = tray.Start(tray.Callbacks{
			OnOpen: func() { _ = OpenBrowser(srv.MintBootstrapURL()) },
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
			// Leave OnCopyAddr nil so tray_windows copies with popup HWND ownership
			// and only flashes green when SetClipboardData actually succeeds.
			GetSnapshot: func() tray.Snapshot {
				v := sup.View()
				runClockMu.Lock()
				lang := cachedLang
				var elapsedS int
				if v.Active && !activeRunStart.IsZero() {
					elapsedS = int(time.Since(activeRunStart).Seconds())
				}
				runClockMu.Unlock()
				snap := tray.Snapshot{
					Active:   v.Active,
					ReadOnly: v.ReadOnly,
					Lang:     lang,
					ElapsedS: elapsedS,
				}
				if v.Status != nil {
					snap.Rate = v.Status.Rate
					snap.Hits = v.Status.Hits
					if len(v.Status.RecentHits) > 0 {
						addrs := make([]string, 0, len(v.Status.RecentHits))
						for _, h := range v.Status.RecentHits {
							a := h.UQ
							if a == "" {
								a = h.EQ
							}
							if a != "" {
								addrs = append(addrs, a)
							}
						}
						snap.Addresses = addrs
					}
				}
				return snap
			},
			OnQuit: closeQuitOnce,
		})
	} else if runtime.GOOS != "windows" {
		// On Linux, keep notify-send controller active for background notifications.
		trayCtrl = tray.Start(tray.Callbacks{})
	}
	if trayCtrl != nil {
		defer trayCtrl.Close()
	}

	subCh, unsub := sup.Subscribe()
	defer unsub()
	var subWG sync.WaitGroup
	subWG.Add(1)
	go func() {
		defer subWG.Done()
		type devDwell struct {
			power       int
			steadySince time.Time
			lastSavedAt time.Time
		}
		notifInited := false
		lastHits := -1
		lastRun := ""
		lastState := ""
		dwellByDev := make(map[int]devDwell)
		dwellRun := ""

		recordSearchSpeed := func(v search.ActiveView, force bool) {
			st := v.Status
			if st == nil || st.Mode == "" {
				return
			}
			now := time.Now()
			if v.Run != dwellRun {
				dwellRun = v.Run
				dwellByDev = make(map[int]devDwell)
			}
			minDwell := 15 * time.Second
			if force {
				minDwell = 10 * time.Second
			}
			maybeRecord := func(devIdx int, gpu, backend, opencl string, power int, rate float64) {
				if gpu == "" || rate <= 0 || power < 1 || power > 100 {
					return
				}
				dw, ok := dwellByDev[devIdx]
				if !ok || dw.power != power {
					dwellByDev[devIdx] = devDwell{power: power, steadySince: now}
					return
				}
				if now.Sub(dw.steadySince) < minDwell {
					return
				}
				if !force && !dw.lastSavedAt.IsZero() && now.Sub(dw.lastSavedAt) < 30*time.Second {
					return
				}
				dw.lastSavedAt = now
				dwellByDev[devIdx] = dw
				_, _ = store.UpsertBenchProfile(config.BenchProfile{
					GPU:     gpu,
					Backend: backend,
					OpenCL:  opencl,
					Mode:    st.Mode,
					Form:    st.Form,
					Power:   power,
					Threads: st.Threads,
					Device:  devIdx,
					Verify:  st.Verify,
					Rate:    rate,
					Source:  "search",
				})
			}

			if len(st.Devices) > 0 {
				for _, d := range st.Devices {
					maybeRecord(d.Index, d.Name, d.Backend, d.Runtime, d.Power, d.Rate)
				}
				return
			}
			maybeRecord(st.Device, st.GPU, st.Backend, st.OpenCL, st.Power, st.Rate)
		}

		for {
			select {
			case <-quitCh:
				return
			case v, ok := <-subCh:
				if !ok {
					return
				}
				// Load settings once per tick and only read run.lock until activeRunFromLock is resolved
				// (never block the Win32 UI thread on disk I/O).
				curCfg, curCfgErr := store.LoadSettings()
				nextLang := ""
				if curCfgErr == nil {
					if curCfg.Lang == "ru" {
						nextLang = "ru"
					} else {
						nextLang = "en"
					}
				}
				rid := v.LaunchID
				if rid == "" {
					rid = v.Run
				}
				runClockMu.Lock()
				needLockRead := v.Active && v.JobDir != "" && v.PID > 0 && (!activeRunFromLock || rid != activeRunID)
				runClockMu.Unlock()

				var lockStart time.Time
				if needLockRead {
					if rl, rerr := search.ReadRunLock(filepath.Join(v.JobDir, "run.lock")); rerr == nil && rl.Started > 0 &&
						rl.PID == v.PID && (v.Run == "" || rl.Run == v.Run) {
						lockStart = time.UnixMilli(int64(rl.Started * 1000))
					}
				}

				runClockMu.Lock()
				if nextLang != "" {
					cachedLang = nextLang
				}
				if v.Active {
					if rid != activeRunID || activeRunStart.IsZero() {
						activeRunID = rid
						activeRunStart = time.Now()
						activeRunFromLock = false
					}
					if !activeRunFromLock && !lockStart.IsZero() {
						activeRunStart = lockStart
						activeRunFromLock = true
					}
				} else {
					activeRunID = ""
					activeRunStart = time.Time{}
					activeRunFromLock = false
				}
				runClockMu.Unlock()

				if v.Status == nil {
					if !notifInited {
						notifInited = true
					}
					continue
				}
				stName := v.OverlayState
				if stName == "" {
					stName = v.Status.State
				}
				if v.Status.State == "searching" && v.Status.Rate > 0 {
					recordSearchSpeed(v, false)
				} else if v.Status.IsTerminal() && v.Status.Rate > 0 {
					recordSearchSpeed(v, true)
				}

				if !notifInited {
					notifInited = true
					lastRun = v.Run
					lastHits = v.Status.Hits
					lastState = stName
					continue
				}

				isNewRun := v.Run != lastRun
				if isNewRun {
					lastRun = v.Run
					if v.Adopted {
						lastHits = v.Status.Hits
						lastState = stName
						continue
					}
					lastHits = 0
					lastState = ""
				}

				if trayCtrl != nil && !srv.HasActiveClients() {
					if curCfgErr == nil && curCfg.NotificationsEnabled {
						isRu := curCfg.Lang == "ru"
						if lastHits >= 0 && v.Status.Hits > lastHits {
							if isRu {
								trayCtrl.Notify("Найден адрес",
									fmt.Sprintf("Всего найдено: %d · Нажмите, чтобы открыть", v.Status.Hits))
							} else {
								trayCtrl.Notify("Vanity address found",
									fmt.Sprintf("Total found: %d · Click to open", v.Status.Hits))
							}
						} else if stName != lastState && stName == "completed" {
							if isRu {
								trayCtrl.Notify("Поиск завершён",
									fmt.Sprintf("Найдено адресов: %d · Все цели выполнены", v.Status.Hits))
							} else {
								trayCtrl.Notify("Search completed",
									fmt.Sprintf("Addresses found: %d · All targets done", v.Status.Hits))
							}
						} else if stName != lastState && stName == "failed" {
							if isRu {
								trayCtrl.Notify("Ошибка поиска", "Поиск остановлен с ошибкой · Откройте логи")
							} else {
								trayCtrl.Notify("Search failed", "Search stopped with error · Open logs")
							}
						}
					}
				}
				lastHits = v.Status.Hits
				lastState = stName
			}
		}
	}()

	errCh := make(chan error, 1)
	go func() { errCh <- srv.Serve() }()

	select {
	case <-sigCh:
		fmt.Println(opts.Lang.Tr("\nShutting down gramvanity UI (running searches continue)...",
			"\nОстанавливаю gramvanity UI (запущенные поиски продолжают работу)..."))
	case <-stopEventCh:
		fmt.Println(opts.Lang.Tr("\nShutting down gramvanity UI via --stop (running searches continue)...",
			"\nОстанавливаю gramvanity UI по команде --stop (запущенные поиски продолжают работу)..."))
	case <-quitCh:
		fmt.Println(opts.Lang.Tr("\nShutting down gramvanity UI from tray (running searches continue)...",
			"\nОстанавливаю gramvanity UI из трея (запущенные поиски продолжают работу)..."))
	case err := <-errCh:
		closeQuitOnce()
		subWG.Wait()
		keepRec := sup.HasLiveOwnedJob()
		sup.Shutdown()
		if !keepRec {
			_ = lock.RemoveInstanceRecord(root, launchID)
		}
		return err
	}

	closeQuitOnce()
	subWG.Wait()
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
		softSent := lock.SignalStopEvent(inst.LaunchID)
		if !softSent {
			if sent, err := lock.SoftSignalVerified(inst.UIPID, inst.UIProcStart); err == nil && sent {
				softSent = true
			}
		}
		if softSent {
			// Wait up to 5s for graceful shutdown (srv.Close + sup.Shutdown + tray.Close).
			dl := time.Now().Add(5 * time.Second)
			exited := false
			for time.Now().Before(dl) {
				alive, verified, verr := lock.VerifyProcess(inst.UIPID, inst.UIProcStart)
				if verr == nil && (!alive || !verified) {
					exited = true
					break
				}
				time.Sleep(50 * time.Millisecond)
			}
			if exited {
				stopped++
				continue
			}
		}
		if killed, err := lock.TerminateVerified(inst.UIPID, inst.UIProcStart); err == nil {
			if killed {
				hasLiveOrUnknownJob := false
				for _, jr := range inst.Jobs {
					if jr.PID > 0 && jr.ProcStart != "" && jr.State != "exited" {
						if alive, verified, verr := lock.VerifyProcess(jr.PID, jr.ProcStart); verr != nil || (alive && verified) {
							hasLiveOrUnknownJob = true
							break
						}
					}
				}
				if !hasLiveOrUnknownJob {
					_ = lock.RemoveInstanceRecord(root, inst.LaunchID)
				}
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
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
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
