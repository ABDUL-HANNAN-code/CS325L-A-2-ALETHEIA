#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Boot the patched kernel in QEMU on top of this machine's own file system,
# which the VM sees read-only; its changes live in memory and vanish at exit.
# Two blank evidence disks appear as /dev/sda and /dev/sdb.
#
# usage: run-vm.sh BZIMAGE                 shell in the VM
#        run-vm.sh BZIMAGE test [OUTDIR]   run every extra-feature test
# needs: qemu-system-x86 busybox-static cpio e2fsprogs
set -euo pipefail
[ -f "${1:-}" ] || { sed -n '3,11s/^# \{0,1\}//p' "$0" >&2; exit 2; }
KERNEL=$(realpath "$1"); MODE=${2:-shell}; REPO=$(cd "$(dirname "$0")/../.." && pwd)
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
OUT=${3:-$TMP/out}; mkdir -p "$OUT" "$TMP/i"/{bin,proc,sys,dev,ro,rw,new}; OUT=$(realpath "$OUT")
cp "$(command -v busybox)" "$TMP/i/bin/busybox"
cat > "$TMP/i/init" <<'INIT'
#!/bin/busybox sh
/bin/busybox --install -s /bin
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
mount -t 9p -o trans=virtio,version=9p2000.L,ro,msize=524288,cache=loose root /ro || exec sh
mount -t tmpfs -o size=75% tmpfs /rw; mkdir /rw/up /rw/work
mount -t overlay -o lowerdir=/ro,upperdir=/rw/up,workdir=/rw/work overlay /new || exec sh
for d in proc sys dev; do mount --move /$d /new/$d; done
mount -t tmpfs tmpfs /new/tmp; mount -t tmpfs tmpfs /new/run
mkdir -p /new/dev/pts /new/dev/shm /new/run/out
mount -t devpts devpts /new/dev/pts; mount -t tmpfs tmpfs /new/dev/shm
mount -t 9p -o trans=virtio,version=9p2000.L,msize=524288 out /new/run/out
for a in $(cat /new/proc/cmdline); do case $a in repo=*) REPO=${a#repo=};; mode=*) MODE=${a#mode=};; esac; done
export REPO MODE PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root TERM=linux
exec switch_root /new /bin/bash "$REPO/extra-feature/vm/guest.sh"
INIT
chmod +x "$TMP/i/init"
(cd "$TMP/i" && find . | cpio -o -H newc --quiet | gzip -1) > "$TMP/initrd"
truncate -s 64M "$TMP/a.img" "$TMP/b.img"
KVM=(); [ -w /dev/kvm ] && KVM=(-enable-kvm -cpu host)
qemu-system-x86_64 "${KVM[@]}" -m 1024 -smp 2 -nographic -no-reboot -nic none \
    -kernel "$KERNEL" -initrd "$TMP/initrd" \
    -append "console=ttyS0 quiet loglevel=4 panic=-1 repo=$REPO mode=$MODE" \
    -virtfs local,path=/,mount_tag=root,security_model=none,readonly=on,multidevs=remap \
    -virtfs local,path="$OUT",mount_tag=out,security_model=none \
    -device virtio-scsi-pci \
    -drive if=none,id=a,format=raw,file="$TMP/a.img" -device scsi-hd,drive=a,serial=ALETHEIA-EVID-1 \
    -drive if=none,id=b,format=raw,file="$TMP/b.img" -device scsi-hd,drive=b,serial=ALETHEIA-EVID-2
if [ "$MODE" = test ]; then
    rc=$(cat "$OUT/exit-code" 2>/dev/null || echo 1); exit "$rc"
fi
