#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the bootable ALETHEIA OS live ISO: Debian 13 (trixie), our patched
# Linux 6.12 kernel, and the ALETHEIA programs compiled inside Debian 13.
#
# usage: sudo build-live.sh BZIMAGE [WORKDIR] [OUTPUT.iso]
# Runs on Debian or Ubuntu, WSL included. WORKDIR (default /var/tmp/aletheia-live)
# keeps the downloaded packages, so a second build is much faster.
# needs: debootstrap debian-archive-keyring squashfs-tools xorriso mtools
#        grub-pc-bin grub-efi-amd64-bin busybox-static cpio curl
set -euo pipefail
[ -f "${1:-}" ] || { sed -n '3,12s/^# \{0,1\}//p' "$0" >&2; exit 2; }
[ "$(id -u)" -eq 0 ] || { echo "run as root" >&2; exit 2; }
KERNEL=$(realpath "$1"); WORK=$(realpath -m "${2:-/var/tmp/aletheia-live}")
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd)
ISO=$(realpath -m "${3:-$WORK/ALETHEIA-OS.iso}")
MIRROR=${MIRROR:-http://deb.debian.org/debian}; JOBS=${JOBS:-12}
KEYRING=/usr/share/keyrings/debian-archive-keyring.gpg
ROOTFS=$WORK/rootfs; LOCAL=$WORK/mirror; IMG=$WORK/iso
mapfile -t WANT < <(grep -vE '^\s*(#|$)' "$HERE/package-lists/aletheia.list.chroot")
BUILD_ONLY=(build-essential qt6-base-dev libsqlite3-dev)
step() { echo; echo "== $*"; }
mkdir -p "$LOCAL"

step "1/6 package list"
# A private apt state resolves the Debian packages and checks the archive
# signature; this machine's own apt configuration is not touched.
A=$WORK/apt; mkdir -p "$A"/{lists/partial,cache/archives/partial,etc/preferences.d,etc/apt.conf.d}; : > "$A/status"
echo "deb [signed-by=$KEYRING arch=amd64] $MIRROR trixie main" > "$A/etc/sources.list"
APT=(-o Dir::Etc="$A/etc" -o Dir::Etc::sourcelist="$A/etc/sources.list" -o Dir::Etc::sourceparts=/dev/null
     -o Dir::State="$A" -o Dir::State::lists="$A/lists" -o Dir::State::status="$A/status"
     -o Dir::Cache="$A/cache" -o APT::Architecture=amd64 -o APT::Architectures=amd64
     -o APT::Install-Recommends=false -o APT::Sandbox::User=root -o Acquire::Languages=none -o Acquire::ForceHash=SHA256)
# The index is fetched in parts, which helps on slow lines. The release file's
# signature covers the index checksum, and the index covers every package.
REL=$A/lists/$(echo "${MIRROR#*://}" | tr / _)_dists_trixie_InRelease
IDX=${REL%InRelease}main_binary-amd64_Packages; IDXPATH=main/binary-amd64/Packages.xz
if [ ! -s "$IDX" ]; then
    curl -fsS --retry 5 -o "$REL" "$MIRROR/dists/trixie/InRelease"
    # Debian signs with several keys and this machine may not know the newest
    # ones. Like apt, ask for one good signature and no bad one.
    sig=$(gpgv --status-fd 1 --keyring "$KEYRING" "$REL" 2>/dev/null || true)
    if ! grep -q '\] GOODSIG ' <<< "$sig" || grep -q '\] BADSIG ' <<< "$sig"; then
        rm -f "$REL"; echo "no valid signature on the Debian release file" >&2; exit 1
    fi
    read -r sum size _ < <(sed -n '/^SHA256:/,$p' "$REL" | awk -v p="$IDXPATH" '$3==p')
    if ! echo "$sum  $WORK/Packages.xz" | sha256sum -c --status 2>/dev/null; then
        part=$((size / JOBS + 1)); mkdir -p "$WORK/parts"
        for i in $(seq 0 $((JOBS - 1))); do
            curl -fsS --retry 8 --retry-all-errors -r $((i * part))-$(((i + 1) * part - 1)) \
                -o "$WORK/parts/$i" "$MIRROR/dists/trixie/$IDXPATH" &
        done; wait
        for i in $(seq 0 $((JOBS - 1))); do cat "$WORK/parts/$i"; done > "$WORK/Packages.xz"
        rm -rf "$WORK/parts"
        echo "$sum  $WORK/Packages.xz" | sha256sum -c --status || { echo "package index is damaged; run again" >&2; exit 1; }
    fi
    xz -dc "$WORK/Packages.xz" > "$IDX"
fi
BASE=$(apt-cache "${APT[@]}" dumpavail | awk '/^Package:/{p=$2} /^Priority: (required|important)$/{print p}' | sort -u |
       grep -vxE 'ifupdown|isc-dhcp.*|dhcpcd-base|nftables|vim-.*|tasksel.*|cron.*|logrotate|debconf-i18n')
BASE="$BASE usr-is-merged"   # debootstrap always installs it
apt-get "${APT[@]}" -qq --print-uris install $BASE "${WANT[@]}" "${BUILD_ONLY[@]}" > "$WORK/uris"
awk '{s+=$3} END{printf "%d packages, %.0f MB\n", NR, s/1e6}' "$WORK/uris"
[ "${STOP_AFTER:-}" = 1 ] && exit 0

step "2/6 download ($JOBS at a time)"
fetch() {  # 'url' name size SHA256:hash
    url=${1//\'/}; f=$LOCAL/${url#"$MIRROR"/}; f=${f//%2b/+}; f=${f//%7e/\~}; sum=${4#SHA256:}; mkdir -p "${f%/*}"
    for _ in 1 2 3 4 5 6 7 8; do
        [ -f "$f" ] && echo "$sum  $f" | sha256sum -c --status && return 0
        [ "$(stat -c %s "$f" 2>/dev/null || echo 0)" -ge "$3" ] && rm -f "$f"
        curl -fsS -C - --speed-limit 300 --speed-time 20 -o "$f" "$url" 2>/dev/null || sleep 1
    done
    echo "download failed: $url" >&2; return 1
}
export -f fetch; export LOCAL MIRROR
sort -k3 -n -r "$WORK/uris" | tr -d "'" | xargs -P "$JOBS" -L1 bash -c 'fetch "$@"' _
D=$LOCAL/dists/trixie/main/binary-amd64; mkdir -p "$D/by-hash/SHA256"
cp "$REL" "$LOCAL/dists/trixie/InRelease"; cp "$WORK/Packages.xz" "$D/"
cp "$WORK/Packages.xz" "$D/by-hash/SHA256/$(sha256sum "$WORK/Packages.xz" | cut -d' ' -f1)"
[ "${STOP_AFTER:-}" = 2 ] && exit 0

step "3/6 Debian 13 root file system"
for m in "$ROOTFS"/{proc,sys,dev/pts,dev,mnt/mirror}; do mountpoint -q "$m" && umount "$m"; done
# Never delete through a mount: /dev of this machine is bound in there.
grep -q " $ROOTFS/" /proc/mounts && { echo "still mounted below $ROOTFS" >&2; exit 1; }
rm -rf "$ROOTFS"; mkdir -p "$ROOTFS"
debootstrap --variant=minbase --keyring="$KEYRING" trixie "$ROOTFS" "file://$LOCAL" > "$WORK/debootstrap.log" ||
    { tail "$WORK/debootstrap.log" "$ROOTFS/debootstrap/debootstrap.log"; exit 1; }
trap 'for m in "$ROOTFS"/{proc,sys,dev/pts,dev,mnt/mirror}; do mountpoint -q "$m" && umount "$m"; done; true' EXIT
mount -t proc proc "$ROOTFS/proc"; mount -t sysfs sys "$ROOTFS/sys"
mount --bind /dev "$ROOTFS/dev"; mount --bind /dev/pts "$ROOTFS/dev/pts"
mkdir -p "$ROOTFS/mnt/mirror"; mount --bind "$LOCAL" "$ROOTFS/mnt/mirror"
echo "deb [signed-by=$KEYRING] file:/mnt/mirror trixie main" > "$ROOTFS/etc/apt/sources.list"
in_root() { chroot "$ROOTFS" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LANG=C.UTF-8 DEBIAN_FRONTEND=noninteractive "$@"; }
printf '#!/bin/sh\nexit 101\n' > "$ROOTFS/usr/sbin/policy-rc.d"; chmod +x "$ROOTFS/usr/sbin/policy-rc.d"
in_root apt-get -q -o APT::Sandbox::User=root -o Acquire::Languages=none update > "$WORK/install.log" 2>&1 ||
    { tail -n 20 "$WORK/install.log"; exit 1; }
in_root apt-get install -y -q --no-install-recommends $BASE "${WANT[@]}" >> "$WORK/install.log" 2>&1 ||
    { tail -n 20 "$WORK/install.log"; exit 1; }

step "4/6 compile ALETHEIA inside Debian 13"
in_root dpkg --get-selections | awk '{print $1}' | sort > "$WORK/keep"
in_root apt-get install -y -q --no-install-recommends "${BUILD_ONLY[@]}" >> "$WORK/install.log" 2>&1
mkdir -p "$ROOTFS/opt/aletheia"
tar -C "$REPO" --exclude=.git --exclude=build --exclude=.qmake.stash --exclude=app/Makefile --exclude='*.iso' --exclude=xv6 --exclude=report -cf - . | tar -C "$ROOTFS/opt/aletheia" -xf -
in_root sh -c 'cd /opt/aletheia && make -j4 all test-bins' > "$WORK/make.log" 2>&1 || { tail -n 30 "$WORK/make.log"; exit 1; }
rm -rf "$ROOTFS"/opt/aletheia/build/{obj,app-obj,app-moc}
in_root sh -c 'dpkg --get-selections | awk "{print \$1}" | sort' | comm -13 "$WORK/keep" - | xargs chroot "$ROOTFS" dpkg --purge --force-depends >> "$WORK/install.log" 2>&1
for b in "$ROOTFS"/opt/aletheia/build/*; do ln -sf "/opt/aletheia/build/$(basename "$b")" "$ROOTFS/usr/local/bin/$(basename "$b")"; done

step "5/6 live configuration"
cp -r "$HERE/overlay/." "$ROOTFS/"
chmod 755 "$ROOTFS/usr/local/sbin/aletheia-session"   # Git on Windows drops this bit
echo aletheia > "$ROOTFS/etc/hostname"; printf '127.0.0.1 localhost aletheia\n' > "$ROOTFS/etc/hosts"
in_root sh -c 'passwd -d root >/dev/null; systemctl enable aletheia-desktop.service; systemctl mask systemd-udev-settle.service; systemctl set-default multi-user.target; ldconfig' >/dev/null 2>&1
echo "deb [signed-by=$KEYRING] $MIRROR trixie main" > "$ROOTFS/etc/apt/sources.list"
rm -f "$ROOTFS/usr/sbin/policy-rc.d" "$ROOTFS"/var/cache/apt/archives/*.deb "$ROOTFS"/var/cache/apt/*.bin; rm -rf "$ROOTFS"/var/lib/apt/lists/* "$ROOTFS"/usr/share/{doc,man,locale}/*
for m in "$ROOTFS"/{proc,sys,dev/pts,dev,mnt/mirror}; do umount "$m"; done

step "6/6 ISO"
rm -rf "$IMG" "$WORK/initrd"; mkdir -p "$IMG"/{boot/grub,live} "$WORK/initrd"/{bin,proc,sys,dev,cd,ro,rw,new}
mksquashfs "$ROOTFS" "$IMG/live/filesystem.squashfs" -comp zstd -Xcompression-level 12 -noappend -quiet -no-progress
cp "$KERNEL" "$IMG/boot/vmlinuz"; cp "$(command -v busybox)" "$WORK/initrd/bin/busybox"
cp "$HERE/initrd-init" "$WORK/initrd/init"; chmod +x "$WORK/initrd/init"
(cd "$WORK/initrd" && find . | cpio -o -H newc --quiet | gzip -9) > "$IMG/boot/initrd"
cp "$HERE/grub.cfg" "$IMG/boot/grub/grub.cfg"
grub-mkrescue -o "$ISO" "$IMG" -- -volid ALETHEIA > "$WORK/grub.log" 2>&1 || { tail "$WORK/grub.log"; exit 1; }
ls -lh "$ISO"; sha256sum "$ISO"
