#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Tries to get a write past the protection by every indirect route we know:
# partitions, descriptors opened earlier, mmap, mounted file systems, journal
# replay and stacked loop devices. After each attempt the raw disk must be
# unchanged (direct-read SHA-256) and the disk's own count of written sectors
# must not have moved.
#
# usage: ALETHEIA_ERASE=/dev/sdX bypass_test.sh /dev/sdX       THE DISK IS ERASED
set -u
DISK=${1:-}
[ "$(id -u)" -eq 0 ] || { echo "bypass_test: must run as root" >&2; exit 2; }
[ -b "$DISK" ] && [ "${ALETHEIA_ERASE:-}" = "$DISK" ] ||
    { echo "usage: ALETHEIA_ERASE=/dev/sdX $0 /dev/sdX   (the disk is erased)" >&2; exit 2; }
lsblk -nro MOUNTPOINTS "$DISK" | grep -q . && { echo "bypass_test: $DISK is mounted" >&2; exit 2; }
NAME=$(basename "$DISK"); SYS=/sys/block/$NAME; ATTR=$SYS/aletheia_protected; PART=${DISK}1
[ -e "$ATTR" ] || { echo "bypass_test: boot the patched ALETHEIA kernel first" >&2; exit 2; }
MNT=$(mktemp -d); LOG=$(mktemp); LOOP=""; failed=0
finish() {
    exec 7>&- 2>/dev/null
    mountpoint -q "$MNT" && umount "$MNT"
    [ -n "$LOOP" ] && losetup -d "$LOOP"
    echo 0 > "$ATTR"; rmdir "$MNT"; rm -f "$LOG"
}
trap finish EXIT

protect()     { echo "$1" > "$ATTR"; }
fingerprint() { dd if="$DISK" bs=1M iflag=direct status=none | sha256sum | cut -c1-16; }
written()     { awk '{print $7}' "$SYS/stat"; }
snapshot()    { H0=$(fingerprint); W0=$(written); }

# check NAME EXIT_CODE expect-fail|any
check() {
    sync; local h w verdict=blocked
    h=$(fingerprint); w=$(written)
    [ "$h" = "$H0" ] && [ "$w" = "$W0" ] || verdict="DISK CHANGED"
    [ "$3" = any ] && [ "$verdict" = blocked ] && verdict=unchanged
    [ "$3" = expect-fail ] && [ "$2" -eq 0 ] && verdict="NOT REFUSED"
    [ "$verdict" = blocked ] || [ "$verdict" = unchanged ] || failed=1
    printf '%-44s exit=%-3s sectors written=%-4s %-12s %s\n' "$1" "$2" "$((w - W0))" "$verdict" \
        "$(grep -v '^$' "$LOG" | grep -v 'dmesg(1)' | tail -n1 | sed 's/^.*: \([^:]*: [^:]*\)$/\1/' | cut -c1-60)"
    : > "$LOG"
}

new_fs() {  # one partition with an ext4 file system and a file
    protect 0
    wipefs -qaf "$DISK"
    echo 'start=2048, type=83' | sfdisk -q -w always -W always "$DISK" >/dev/null 2>&1
    udevadm settle 2>/dev/null; sleep 0.3
    [ -b "$PART" ] || mknod "$PART" b $(tr : ' ' < "$SYS/${NAME}1/dev")
    mkfs.ext4 -F -q "$PART"
    mount "$PART" "$MNT"; echo "original evidence" > "$MNT/file"; umount "$MNT"
}

new_fs; protect 1; snapshot
dd if=/dev/zero of="$PART" bs=4096 count=4 conv=notrunc,fsync status=none 2>"$LOG"
check "dd to a partition" $? expect-fail
mount -o rw "$PART" "$MNT" 2>"$LOG"; rc=$?
mountpoint -q "$MNT" && { { echo x > "$MNT/new"; } 2>>"$LOG"; rc=$?; umount "$MNT"; }
check "mount read-write and create a file" $rc expect-fail
wipefs -af "$DISK" >"$LOG" 2>&1; check "wipefs" $? expect-fail
sfdisk --delete "$DISK" 1 >"$LOG" 2>&1; check "delete the partition" $? expect-fail

new_fs; exec 7<>"$DISK"; protect 1; snapshot
dd if=/dev/zero bs=4096 count=1 status=none 1>&7 2>"$LOG"; rc=$?
check "descriptor opened before protection" $rc expect-fail
exec 7>&-

new_fs; snapshot
python3 - "$DISK" "$ATTR" 2>"$LOG" <<'PY'
import mmap, os, sys
fd = os.open(sys.argv[1], os.O_RDWR)
m = mmap.mmap(fd, 1 << 20)
open(sys.argv[2], "w").write("1")
m[4096:4104] = b"TAMPERED"
try:
    m.flush()
except OSError as e:
    sys.exit(f"msync: {e.strerror}")
PY
rc=$?; echo 1 > /proc/sys/vm/drop_caches
check "mmap made before protection" $rc expect-fail

new_fs; mount "$PART" "$MNT"; sync; sleep 0.5; protect 1; snapshot
python3 - "$MNT/file" 2>"$LOG" <<'PY'
import os, sys
try:
    fd = os.open(sys.argv[1], os.O_RDWR)
    os.pwrite(fd, b"TAMPERED", 0)
    os.fsync(fd)
except OSError as e:
    sys.exit(f"file write: {e.strerror}")
PY
check "file system mounted before protection" $? expect-fail
umount "$MNT" 2>/dev/null; check "  and then unmounted" 0 any

# A disk pulled from a running computer has an unfinished journal. Linux
# replays it, and so writes to the evidence, even for a read-only mount.
new_fs; mount "$PART" "$MNT"; cp /etc/services "$MNT/a"; sync -f "$MNT"
cp /etc/protocols "$MNT/b"
python3 -c 'import os,sys; fd=os.open(sys.argv[1],os.O_RDWR); os.fsync(fd)' "$MNT/b"
dd if="$DISK" of=/tmp/dirty.img bs=1M iflag=direct status=none; umount "$MNT"
dd if=/tmp/dirty.img of="$DISK" bs=1M conv=fsync status=none; rm -f /tmp/dirty.img
blockdev --flushbufs "$DISK"
dumpe2fs -h "$PART" 2>/dev/null | grep -q needs_recovery || { echo "could not create an unfinished journal"; failed=1; }
protect 1; snapshot
mount -o ro "$PART" "$MNT" 2>"$LOG"; rc=$?; mountpoint -q "$MNT" && umount "$MNT"
check "read-only mount with an unfinished journal" $rc any
mount -o ro,noload "$PART" "$MNT" 2>"$LOG" && cmp -s /etc/services "$MNT/a"; rc=$?
mountpoint -q "$MNT" && umount "$MNT"
check "mount -o ro,noload still reads the files" $rc any; [ $rc -eq 0 ] || failed=1
protect 0; snapshot; mount -o ro "$PART" "$MNT" 2>/dev/null; umount "$MNT"
echo "  (unprotected, the same read-only mount wrote $(($(written) - W0)) sectors)"
[ "$(($(written) - W0))" -gt 0 ] || { echo "  control failed: no journal replay"; failed=1; }

new_fs; LOOP=$(losetup --find --show "$DISK"); protect 1; snapshot
dd if=/dev/zero of="$LOOP" bs=4096 count=1 conv=notrunc,fsync status=none 2>"$LOG"
check "loop device stacked on the disk" $? expect-fail
losetup -d "$LOOP"; LOOP=""

protect 1; snapshot; dd if="$DISK" of=/dev/null bs=1M status=none 2>"$LOG"; rc=$?
[ $rc -eq 0 ] || failed=1; check "reading still works" $rc any
[ $failed -eq 0 ] && echo "BYPASS TEST PASSED" || echo "BYPASS TEST FAILED"
exit $failed
