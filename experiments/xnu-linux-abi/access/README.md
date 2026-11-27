# Native access authorization

Linux faccessat and faccessat2 delegate pathname authorization to XNU's native
credential-aware access machinery. AT_EMPTY_PATH checks the held vnode directly,
including an unlinked file; it does not reopen a proc-fd path. AT_EACCESS selects
effective credentials, while ordinary access uses real credentials. Unsupported
non-vnode empty-path descriptors return EOPNOTSUPP.

The Linux personality maps native DAC EPERM to Linux EACCES after the native MAC
check, and rejects execute access on a noexec regular-file mount. Darwin callers
retain their existing behavior. The fixture explicitly checks the native root
execute denial before starting the Linux child with differing real/effective IDs.

Run `python3 access/verify.py --linux-reference` from the ABI directory to build
the identical raw AArch64 ELF and execute it in the pinned disposable Linux
reference. After building and booting the audited VMAPPLE candidate, run
`python3 access/diagnose_vm.py` to compare native execution. The supervisor creates
only its own temporary files and restores no global credential state: credentials
change only in its child.

The exercised contract covers real/effective permission differences, directory
traversal, dangling symlinks, invalid arguments and pointers, O_PATH empty-path
access, access after unlink, and descriptor closure. Full access ABI compatibility,
ACL/capability/user-namespace behavior, NULL-path extensions, anonymous descriptors,
and noexec-mount behavior are not qualified by this fixture. This does not prove
full systemd init boot.
