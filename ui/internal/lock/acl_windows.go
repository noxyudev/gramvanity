//go:build windows

package lock

import (
	"fmt"
	"runtime"
	"syscall"
	"unsafe"
)

var (
	advapi32                 = syscall.NewLazyDLL("advapi32.dll")
	procSetEntriesInAclW     = advapi32.NewProc("SetEntriesInAclW")
	procSetNamedSecurityInfo = advapi32.NewProc("SetNamedSecurityInfoW")
)

const (
	seFileObject                  = 1
	daclSecurityInformation       = 0x00000004
	protectedDaclSecurityInfo     = 0x80000000
	grantAccess                   = 1
	subContainersAndObjectsInherit = 0x3
	trusteeIsSID                  = 0
	trusteeIsUser                 = 1
	genericAll                    = 0x10000000
)

type trusteeW struct {
	MultipleTrustee          uintptr
	MultipleTrusteeOperation uint32
	TrusteeForm              uint32
	TrusteeType              uint32
	Name                     uintptr
}

type explicitAccessW struct {
	AccessPermissions uint32
	AccessMode        uint32
	Inheritance       uint32
	Trustee           trusteeW
}

// RestrictOwnerOnly applies a best-effort protected owner-only DACL on Windows NTFS,
// matching C's restrict_to_current_user() in opencl/src/platform.c.
func RestrictOwnerOnly(path string, isDir bool) error {
	_ = isDir
	proc, err := syscall.GetCurrentProcess()
	if err != nil {
		return err
	}
	var tok syscall.Token
	if err := syscall.OpenProcessToken(proc, syscall.TOKEN_QUERY, &tok); err != nil {
		return err
	}
	defer tok.Close()

	tu, err := tok.GetTokenUser()
	if err != nil || tu == nil || tu.User.Sid == nil {
		return fmt.Errorf("GetTokenUser: %w", err)
	}

	ea := explicitAccessW{
		AccessPermissions: genericAll,
		AccessMode:        grantAccess,
		Inheritance:       subContainersAndObjectsInherit,
		Trustee: trusteeW{
			TrusteeForm: trusteeIsSID,
			TrusteeType: trusteeIsUser,
			Name:        uintptr(unsafe.Pointer(tu.User.Sid)),
		},
	}

	var dacl uintptr
	r1, _, _ := procSetEntriesInAclW.Call(
		1,
		uintptr(unsafe.Pointer(&ea)),
		0,
		uintptr(unsafe.Pointer(&dacl)),
	)
	runtime.KeepAlive(tu)
	if r1 != 0 {
		return fmt.Errorf("SetEntriesInAclW: error %d", r1)
	}
	defer func() {
		_, _ = syscall.LocalFree(syscall.Handle(dacl))
	}()

	p16, err := syscall.UTF16PtrFromString(path)
	if err != nil {
		return err
	}
	r2, _, _ := procSetNamedSecurityInfo.Call(
		uintptr(unsafe.Pointer(p16)),
		seFileObject,
		daclSecurityInformation|protectedDaclSecurityInfo,
		0,
		0,
		dacl,
		0,
	)
	if r2 != 0 {
		return fmt.Errorf("SetNamedSecurityInfoW: error %d", r2)
	}
	return nil
}
