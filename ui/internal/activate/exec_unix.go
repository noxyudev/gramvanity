//go:build !windows

package activate

import "os/exec"

func configureHidden(cmd *exec.Cmd) {}
