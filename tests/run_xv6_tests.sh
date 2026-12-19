#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the xv6 add-on kernel and run its three member test programs
# (vcheck, ptest, acqstat) inside QEMU.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
XV6="$ROOT/xv6"

if ! command -v qemu-system-i386 >/dev/null 2>&1; then
    echo "skip qemu-system-i386 not installed (apt install qemu-system-x86)" >&2
    exit 0
fi
if ! command -v gcc >/dev/null 2>&1; then
    echo "skip gcc not installed" >&2
    exit 0
fi

if [ "${ALETHEIA_SKIP_XV6_BUILD:-0}" != "1" ]; then
    # Only rebuild when the binary or filesystem image is absent; use
    # ALETHEIA_FORCE_XV6_BUILD=1 to force a clean rebuild.
    if [ "${ALETHEIA_FORCE_XV6_BUILD:-0}" = "1" ] || \
       [ ! -f "$XV6/xv6.img" ] || [ ! -f "$XV6/fs.img" ]; then
        echo "== building xv6 =="
        make -C "$XV6" clean >/dev/null 2>&1 || true
        make -C "$XV6" >/tmp/aletheia_xv6_build.log 2>&1 || {
            tail -40 /tmp/aletheia_xv6_build.log >&2
            echo "xv6 build failed; is gcc-multilib installed?" >&2
            exit 1
        }
        make -C "$XV6" fs.img >>/tmp/aletheia_xv6_build.log 2>&1 || {
            tail -40 /tmp/aletheia_xv6_build.log >&2
            echo "xv6 fs.img build failed" >&2
            exit 1
        }
    fi
fi

echo "== xv6 tests in QEMU =="
python3 "$ROOT/tests/xv6_qemu.py" "$XV6" \
    "vcheck README|vcheck: PASS" \
    "vcheck cat|vcheck: PASS" \
    "ptest|ptest: PASS" \
    "acqstat|acqstat: PASS"
