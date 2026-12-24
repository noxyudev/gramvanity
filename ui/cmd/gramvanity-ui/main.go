// gramvanity-ui is the optional local web UI sidecar for gramvanity.
package main

import (
	"flag"
	"fmt"
	"os"

	"gramvanity/ui/internal/app"
	"gramvanity/ui/internal/i18n"
)

func main() {
	var (
		port          int
		noOpen        bool
		background    bool
		langFlag      string
		showVersion   bool
		openExisting  bool
		stopInstances bool
		listInstances bool
		instanceFlag  bool
		doctorFlag    bool
		jsonFlag      bool
		rootFlag      string
	)

	fs := flag.NewFlagSet("gramvanity-ui", flag.ContinueOnError)
	fs.IntVar(&port, "port", 0, "loopback TCP port on 127.0.0.1 (0 = ephemeral)")
	fs.BoolVar(&noOpen, "no-open", false, "do not launch the browser automatically")
	fs.BoolVar(&background, "background", false, "run without opening a browser window")
	fs.StringVar(&langFlag, "lang", "", "message language: en or ru (default: GRAMVANITY_LANG or en)")
	fs.BoolVar(&showVersion, "version", false, "print version and exit")
	fs.BoolVar(&openExisting, "open", false, "open an existing live sidecar instance if present, else start a new one (default)")
	fs.BoolVar(&stopInstances, "stop", false, "stop live sidecar instances without stopping running searches")
	fs.BoolVar(&listInstances, "list-instances", false, "list live verified sidecar instances")
	fs.BoolVar(&instanceFlag, "instance", false, "always start a new independent sidecar instance (for multi-GPU)")
	fs.BoolVar(&doctorFlag, "doctor", false, "run environment & binary diagnostics and exit (no GPU or browser needed)")
	fs.BoolVar(&jsonFlag, "json", false, "emit JSON output for --doctor")
	fs.StringVar(&rootFlag, "root", "", "override application root directory (must be ASCII)")

	fs.Usage = func() {
		lang, _ := i18n.Resolve(langFlag)
		fmt.Fprintf(os.Stderr, "%s %s\n\n",
			lang.Tr("gramvanity UI", "gramvanity UI"), app.Version)
		fs.PrintDefaults()
	}

	if err := fs.Parse(os.Args[1:]); err != nil {
		if err == flag.ErrHelp {
			os.Exit(0)
		}
		os.Exit(2)
	}

	lang, ok := i18n.Resolve(langFlag)
	if !ok {
		fmt.Fprintf(os.Stderr, "unsupported language %q (expected en or ru)\n", langFlag)
		os.Exit(1)
	}

	if showVersion {
		fmt.Printf("gramvanity-ui %s\n", app.Version)
		os.Exit(0)
	}

	// Default behavior (option 1B): open existing live instance if present, unless --instance is passed.
	openByDefault := !instanceFlag
	if openExisting {
		openByDefault = true
	}
	err := app.Run(app.Options{
		AppRoot:       rootFlag,
		Port:          port,
		NoOpen:        noOpen,
		Background:    background,
		Lang:          lang,
		OpenExisting:  openByDefault,
		StopInstances: stopInstances,
		ListInstances: listInstances,
		Doctor:        doctorFlag,
		DoctorJSON:    jsonFlag,
	})
	if err != nil {
		fmt.Fprintf(os.Stderr, "error: %v\n", err)
		os.Exit(1)
	}
}
