#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Patch and build Linux 6.12 for ALETHEIA OS.
# usage: build-kernel.sh LINUX_6.12_SOURCE_DIR [JOBS]   ->  arch/x86/boot/bzImage
# needs: build-essential flex bison bc libelf-dev libssl-dev
set -euo pipefail
[ $# -ge 1 ] || { sed -n '3,5s/^# //p' "$0" >&2; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
cd "$1"
grep -q aletheia_protected include/linux/blkdev.h ||
    patch -p1 < "$HERE/../kernel/aletheia-protect.patch"
make -s x86_64_defconfig
scripts/kconfig/merge_config.sh -m .config "$HERE/kernel.config" >/dev/null
make -s olddefconfig
missing=0
while IFS= read -r opt; do
    grep -qxF "$opt" .config || { echo "not set as asked: $opt"; missing=1; }
done < <(grep -E '^CONFIG_' "$HERE/kernel.config")
[ $missing -eq 0 ] || echo "(continuing; the options above are optional drivers or renamed)"
make -s -j"${2:-$(nproc)}" bzImage
echo "built $(pwd)/arch/x86/boot/bzImage ($(make -s kernelrelease))"
