# xv6 add-on: `fcrc`, `protect`, `diskreads`

This directory is a copy of the public MIT x86 teaching kernel
[`mit-pdos/xv6-public`](https://github.com/mit-pdos/xv6-public).  The first
commit that introduced this directory (`xv6: original source`) contains the
unmodified upstream tree; every change after that commit is the shared
ALETHEIA OS add-on described below.

Each syscall prototypes one part of ALETHEIA OS inside the teaching kernel:

| Syscall | Member | Kernel change | Test program |
|---------|--------|---------------|--------------|
| `int fcrc(char *path, uint *crc)` | Member 1 (242757) | `fcrc.c`: walks the file with `readi()`, computes CRC32 (IEEE 802.3) in the kernel and returns it with `copyout()` | `vcheck` |
| `int protect(char *path)` | Member 2 (242709) | `protect.c`: adds the inode number to an in-kernel protected table (spinlock protected); `sys_write`, `sys_open(O_TRUNC)` and `sys_unlink` in `sysfile.c` return `-1` for listed inodes | `ptest` |
| `int diskreads(void)` | Member 3 (242727) | `bio.c`: increments a global counter under `bcache.lock` whenever `bread()` misses the buffer cache; `sys_diskreads` returns it | `acqstat` |

Supporting edits:

* `syscall.h`, `syscall.c`, `usys.S`, `user.h` – syscall numbers 22–24,
  dispatch table entries, user stubs and user prototypes.
* `defs.h` – `itrunc()` exported, `protectinit()`, `protect_inum()`,
  `is_protected_inum()`, `diskreads_total()`.
* `fs.c` – `protectinit()` called from `iinit()`; `itrunc()` made non-static.
* `fcntl.h` – adds `O_TRUNC` (`0x400`).
* `sysfile.c` – protected-inode checks in `sys_write`, `sys_open` (O_TRUNC)
  and `sys_unlink`; `O_TRUNC` truncates unprotected regular files.
* `Makefile` – builds `fcrc.o`, `protect.o`, `diskreads.o` and the user
  programs `vcheck`, `ptest`, `acqstat`; relaxes a few GCC 13 `-Werror`
  diagnostics that fire on the 2015 upstream sources (the upstream code is
  otherwise untouched).

## Build and boot

From this directory:

```sh
make clean
make            # builds kernel, xv6.img and fs.img with all user programs
make qemu       # boots xv6 in QEMU (Ctrl-A X to leave QEMU)
```

If your toolchain needs a cross prefix, pass `TOOLPREFIX=` as upstream
documents; the tests were validated on Ubuntu 24.04 with `gcc-multilib` and
`qemu-system-x86`.

At the xv6 shell prompt run the three member tests:

```text
$ vcheck README
vcheck: README user=7AD084BA kernel=7AD084BA
vcheck: PASS
$ ptest
ptest: protect enforced write=-1 O_TRUNC=rejected unlink=rejected
ptest: PASS
$ acqstat
acqstat: before=193 after=257 delta=64
acqstat: PASS
```

`vcheck` computes the same CRC32 in userspace and compares it with the kernel
`fcrc()` result.  `ptest` creates a file, protects it, confirms `write()`,
`open(O_TRUNC)` and `unlink()` fail while the bytes stay intact, and confirms
an unprotected file still supports all three operations.  `acqstat` writes a
64-block file (larger than the 30-block buffer cache), reads it once and
checks that `diskreads()` increased.

## Patches

`../patches/combined.patch` is the diff from the pristine `xv6: original
source` commit to the final tree.  `member1.patch`, `member2.patch` and
`member3.patch` each contain one member's xv6 change; each applies to a clean
xv6-public tree and compiles together with that member's test program
(`vcheck`, `ptest`, `acqstat`).

Apply the combined patch to a clean xv6 tree from the repository root:

```sh
git apply patches/combined.patch      # paths are a/xv6/... b/xv6/...
```

or inside a clean xv6 source directory with GNU patch:

```sh
patch -p2 < ../patches/combined.patch
```
