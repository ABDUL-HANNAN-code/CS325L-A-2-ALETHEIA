# Extra feature: session-scoped evidence write protection

ALETHEIA OS adds a **software** write-protection flag to the Linux 6.12 block
layer. While the flag is set on a disk, the kernel lets no write reach it or
any of its partitions.

> This is software protection. It does not replace a hardware write blocker:
> it cannot stop commands sent to the drive through the SCSI pass-through
> interface (`SG_IO`), DMA from another device, or anything done before our
> kernel has started.

## The kernel patch

`kernel/aletheia-protect.patch` applies to upstream Linux **v6.12**.

| File | Change |
|------|--------|
| `include/linux/blkdev.h` | `bool aletheia_protected` in `struct gendisk`, and the helper `bdev_aletheia_protected()` |
| `block/genhd.c` | `/sys/block/<disk>/aletheia_protected`, mode 0644: read `0`/`1`, write `1` to protect, `0` to clear; every change is logged |
| `block/bdev.c` | `bdev_open()` refuses write opens with `EROFS`. Programs, `mount`, `swapon` and device-mapper all come through here |
| `block/blk-core.c` | `submit_bio_noacct()` fails any other write request with `EIO` before a driver sees it |
| `block/fops.c`, `block/ioctl.c` | early `EROFS` for `write()`, `fallocate()`, discard, secure erase, zero-out and zone commands on a descriptor that was already open |

Partitions share the disk's `struct gendisk`, so they are covered too.

## Each member's part

| Member | Part |
|--------|------|
| Member 1 (242757) | shows the protection state on the dashboard and puts it in the report |
| Member 2 (242709) | kernel patch, sysfs attribute, `protect_ctl`, Protect / Unprotect buttons |
| Member 3 (242727) | reads the flag before acquisition and refuses an unprotected disk |

```sh
sudo build/aletheia protect --case cases/CASE-1 /dev/sdb on
sudo build/aletheia acquire cases/CASE-1 /dev/sdb --id EV-DISK
sudo build/aletheia protect --case cases/CASE-1 /dev/sdb off
```

On a kernel without the patch `protect_ctl` answers `unsupported` and a block
device is refused. `--allow-unprotected` overrides this, for tests only.

## Build the kernel and run every test

```sh
curl -O https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.12.tar.xz
tar xf linux-6.12.tar.xz
bash extra-feature/vm/build-kernel.sh linux-6.12       # patches, configures, builds
make vm-test KERNEL=linux-6.12/arch/x86/boot/bzImage   # about 30 seconds
bash extra-feature/vm/run-vm.sh linux-6.12/arch/x86/boot/bzImage    # a shell in the same VM
```

The VM boots our kernel on top of this machine's own files, which it sees
read-only, with two blank 64 MB disks, `/dev/sda` and `/dev/sdb`. Nothing on
the host can be changed. It runs three scripts:

| Script | What it shows |
|--------|---------------|
| `experiment/protection_test.sh` | the experiment: write, dd, mkfs, discard on an unprotected and a protected device |
| `experiment/bypass_test.sh` | indirect routes: partitions, descriptors and `mmap` from before protection, mounted file systems, journal replay, stacked loop devices |
| `vm/workflow_test.sh` | all three members' parts on a real block device |

An attempt counts as blocked only if the program failed **and** the SHA-256 of
the raw disk is unchanged. The bypass test also checks the disk's own count of
written sectors.

## Results, 19 December 2026

Linux 6.12.0-aletheia in QEMU/KVM. Full output: `results/extra-feature-test.log`;
kernel messages: `results/kernel.log`; data: `graphs/protection_experiment.csv`.

| Attempt | Unprotected | Protected |
|---------|-------------|-----------|
| write | permitted | blocked, `EROFS` |
| dd | permitted | blocked, `EROFS` |
| mkfs | permitted | blocked, `EROFS` |
| discard | permitted | blocked, `EROFS` |

No indirect route wrote a single sector. One result matters in practice: a disk
pulled from a running computer has an unfinished journal, and Linux replays it
**even for a read-only mount**. Unprotected, that mount wrote 72 sectors to the
disk. Protected, it wrote none; `mount -o ro,noload` then reads the files.

## Live system

`live-build/` builds the bootable Debian 13 image around the same kernel. It was
built and boot-tested on 19 December 2026 (`results/live-boot-test.log`). See
[`live-build/README.md`](live-build/README.md).
