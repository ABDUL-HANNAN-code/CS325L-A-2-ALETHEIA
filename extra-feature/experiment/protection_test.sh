#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# ALETHEIA OS extra-feature experiment: session-scoped evidence write protection.
#
#   x: write attempt type   write, dd, mkfs, discard
#   y: blocked or permitted, on an unprotected and on a protected device
#
# Before each attempt the device is filled with fresh random data and hashed
# with direct reads. An attempt counts as "blocked" only if the program failed
# AND not one byte changed, and as "permitted" only if it succeeded AND the
# data did change. Anything else, such as a missing tool, is an error.
#
# Needs root and the patched 6.12 kernel. Uses a scratch loop device unless
# ALETHEIA_TEST_DEV names a spare device. THE DEVICE IS OVERWRITTEN.
set -u

REPO_ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${1:-"$REPO_ROOT/graphs/protection_experiment.csv"}
DEV=${ALETHEIA_TEST_DEV:-}
BACKING=""
ATTR=""

die() { echo "protection_test: $*" >&2; exit 2; }
cleanup() {
    [ -n "$ATTR" ] && [ -w "$ATTR" ] && echo 0 > "$ATTR"
    if [ -n "$BACKING" ]; then
        [ -n "$DEV" ] && losetup -d "$DEV" 2>/dev/null
        rm -f "$BACKING"
    fi
}
trap cleanup EXIT

[ "$(id -u)" -eq 0 ] || die "must run as root"
for tool in losetup dd mkfs.ext4 python3 sha256sum blockdev findmnt; do
    command -v "$tool" >/dev/null 2>&1 || die "$tool not found"
done

if [ -z "$DEV" ]; then
    BACKING=$(mktemp /tmp/aletheia-protect-XXXXXX)
    truncate -s 16M "$BACKING"
    DEV=$(losetup --find --show "$BACKING") || die "could not attach a loop device"
else
    [ -b "$DEV" ] || die "$DEV is not a block device"
    # A whole disk is accepted only if the caller repeats its name, and never
    # while it or one of its partitions is in use.
    case "$DEV" in
        /dev/loop*) ;;
        *) [ "${ALETHEIA_ERASE:-}" = "$DEV" ] ||
               die "refusing to erase $DEV; set ALETHEIA_ERASE=$DEV to confirm" ;;
    esac
    if lsblk -nro MOUNTPOINTS "$DEV" 2>/dev/null | grep -q .; then
        die "$DEV is mounted"
    fi
fi

ATTR="/sys/block/$(basename "$(readlink -f "$DEV")")/aletheia_protected"
[ -e "$ATTR" ] || die "$ATTR missing; boot the patched ALETHEIA kernel first"

fingerprint() { dd if="$DEV" bs=1M iflag=direct status=none | sha256sum | cut -d' ' -f1; }

attempt() {
    case "$1" in
        write) python3 - "$DEV" <<'PY'
import os, sys
try:
    fd = os.open(sys.argv[1], os.O_WRONLY)
    os.pwrite(fd, b"ALETHEIA" * 64, 4096)
    os.fsync(fd)
except OSError as e:
    sys.exit(f"write: {e.strerror}")
PY
            ;;
        dd) dd if=/dev/zero of="$DEV" bs=4096 count=4 conv=notrunc,fsync status=none ;;
        mkfs) mkfs.ext4 -F -q "$DEV" ;;
        discard) python3 - "$DEV" "$(blockdev --getsize64 "$DEV")" <<'PY'
import errno, fcntl, os, struct, sys
BLKDISCARD, BLKZEROOUT = 0x1277, 0x127F
try:
    fd = os.open(sys.argv[1], os.O_WRONLY)
    span = struct.pack("QQ", 0, int(sys.argv[2]))
    try:
        fcntl.ioctl(fd, BLKDISCARD, span)
    except OSError as e:
        if e.errno != errno.EOPNOTSUPP:
            raise
        fcntl.ioctl(fd, BLKZEROOUT, span)  # device without discard
except OSError as e:
    sys.exit(f"discard: {e.strerror}")
PY
            ;;
    esac
}

mkdir -p "$(dirname "$OUT")"
echo "attempt,protection,exit_code,data_changed,result,message" > "$OUT"
failed=0
for state in 0 1; do
    [ "$state" = 1 ] && label=protected expected=blocked || { label=unprotected; expected=permitted; }
    for kind in write dd mkfs discard; do
        echo 0 > "$ATTR"
        dd if=/dev/urandom of="$DEV" bs=1M conv=fsync status=none 2>/dev/null  # ends at device size
        echo "$state" > "$ATTR"
        [ "$(cat "$ATTR")" = "$state" ] || die "could not set $ATTR to $state"
        before=$(fingerprint)
        msg=$(attempt "$kind" 2>&1); rc=$?
        sync
        after=$(fingerprint)
        [ "$before" = "$after" ] && changed=no || changed=yes
        if [ $rc -eq 0 ] && [ $changed = yes ]; then result=permitted
        elif [ $rc -ne 0 ] && [ $rc -ne 127 ] && [ $changed = no ]; then result=blocked
        else result=error; fi
        [ "$result" = "$expected" ] || failed=1
        msg=$(printf '%s' "$msg" | grep -v '^$' | tail -n1 | tr ',"' ';\047' | cut -c1-120)
        echo "$kind,$label,$rc,$changed,$result,$msg" >> "$OUT"
        printf '%-8s %-12s exit=%-3s changed=%-4s %-10s %s\n' "$kind" "$label" "$rc" "$changed" "$result" "$msg"
    done
done
echo "wrote $OUT"
[ $failed -eq 0 ] && echo "PROTECTION MATRIX PASSED" || echo "PROTECTION MATRIX FAILED"
exit $failed
