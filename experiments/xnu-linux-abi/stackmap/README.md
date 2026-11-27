# Stack mapping hint

Linux's MAP_STACK is a hint with no effect. It is accepted without passing its
numeric value to Darwin. The underlying mapping still uses XNU's VM, with the
same protection, allocation and fork behavior. MAP_GROWSDOWN is not implemented.

The raw ELF checks zero fill, writable storage, fork copy-on-write, protection
changes and unmap. The same tests run as root and UID/GID 65534. This does not
qualify automatic stack growth or shared address spaces.

```
python3 experiments/xnu-linux-abi/stackmap/verify.py --linux-reference
python3 experiments/xnu-linux-abi/stackmap/diagnose_vm.py
```

Reference: the [Linux mmap manual](https://man7.org/linux/man-pages/man2/mmap.2.html).
