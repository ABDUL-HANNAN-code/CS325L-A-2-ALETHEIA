# ALETHEIA OS live image

`build-live.sh` makes one bootable ISO: Debian 13 (trixie), our patched Linux
6.12 kernel, and the ALETHEIA programs compiled inside Debian 13.

```sh
sudo apt install debootstrap debian-archive-keyring squashfs-tools xorriso \
     mtools grub-pc-bin grub-efi-amd64-bin busybox-static cpio curl \
     flex bison bc libelf-dev libssl-dev

bash extra-feature/vm/build-kernel.sh linux-6.12                  # patched kernel
sudo bash extra-feature/live-build/build-live.sh \
     linux-6.12/arch/x86/boot/bzImage /var/tmp/aletheia-live ALETHEIA-OS.iso
```

It runs on Debian or Ubuntu, WSL included, and downloads about 264 MB of Debian
packages once. Debian's release signature and every package checksum are
checked. The script uses `debootstrap` and `grub-mkrescue` directly instead of
the `live-build` tool, because the kernel is our own and not a Debian package.

## Result, 19 December 2026

The 231 MiB image boots in QEMU in BIOS and UEFI mode. `test-live.sh ALETHEIA-OS.iso` found the evidence disk
protected at boot and `dd` refused, then acquired the disk, and Member 1's
service verified the image. After power-off the disk's SHA-256 was unchanged.
Output: `../results/live-boot-test.log`.

## Start it

```sh
qemu-system-x86_64 -enable-kvm -m 2048 -cdrom ALETHEIA-OS.iso
```

VirtualBox, VMware and Hyper-V take the ISO as a CD. For a USB stick, write the
file to the **whole stick**, which erases it:
`sudo dd if=ALETHEIA-OS.iso of=/dev/sdX bs=4M conv=fsync`.

## What happens at boot

1. `initrd-init` sets `aletheia_protected` to 1 on every disk **before anything
   is mounted**. Only the live medium itself is mounted, read-only.
2. The system runs from the ISO, with all changes kept in memory. Nothing on the
   computer's own disks is touched, and everything is forgotten at power-off.
   Save images and reports to another disk before shutting down.
3. A udev rule protects disks that are plugged in later.
4. The ALETHEIA window opens with both services running, next to a root shell.

To save results, unprotect **only the disk you are writing to**:
`aletheia protect /dev/sdX off`, then mount it.

## Files

| File | Purpose |
|------|---------|
| `build-live.sh` | the whole build in six steps; a second run reuses the downloads |
| `package-lists/aletheia.list.chroot` | Debian packages in the image |
| `initrd-init` | protects all disks, finds the medium, starts the system |
| `grub.cfg` | boot menu: desktop, or text console only |
| `test-live.sh` | boots the image in QEMU and checks all of the above |
| `overlay/` | desktop session, automatic login, udev rule |
