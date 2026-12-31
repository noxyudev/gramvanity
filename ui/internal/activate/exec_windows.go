//go:build windows

package activate

import (
	"os/exec"
	"syscall"
)

const createNoWindow = 0x08000000

func configureHidden(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{
		HideWindow:    true,
		CreationFlags: createNoWindow,
	}
}
