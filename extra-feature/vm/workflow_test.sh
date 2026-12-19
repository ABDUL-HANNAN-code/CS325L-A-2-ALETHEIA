#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Each member's part of the extra feature, on a real block device.
# usage: workflow_test.sh /dev/sdX   (THE DISK IS ERASED; run inside the test VM)
set -u
DISK=$1; NAME=$(basename "$DISK"); A=build/aletheia; R=$(mktemp -d); C=$R/CASE-VM; failed=0
ok() { if [ "$1" -eq 0 ]; then echo "ok   $2"; else echo "FAIL $2"; failed=1; fi; }
echo 0 > /sys/block/$NAME/aletheia_protected
dd if=/dev/urandom of="$DISK" bs=1M conv=fsync status=none 2>/dev/null
$A init "$C" --case-id CASE-VM --examiner "VM test" >/dev/null 2>&1

$A acquire "$C" "$DISK" --id EV-1 --no-verify >$R/o 2>&1
[ $? -ne 0 ] && [ ! -e "$C/evidence/EV-1.raw" ] && grep -q "refusing unprotected block source" $R/o
ok $? "Member 3: unprotected disk refused (fail closed)"

$A protect --case "$C" "$DISK" on >$R/o 2>&1; grep -q '|protected|' $R/o
ok $? "Member 2: protect_ctl turned protection on"
[ "$(cat /sys/block/$NAME/aletheia_protected)" = 1 ]; ok $? "Member 2: sysfs shows 1"
dd if=/dev/zero of="$DISK" bs=512 count=1 status=none 2>$R/o; [ $? -ne 0 ] && grep -q "Read-only file system" $R/o
ok $? "Member 2: dd refused ($(tail -n1 $R/o))"

$A acquire "$C" "$DISK" --id EV-1 --no-verify >$R/o 2>&1; ok $? "Member 3: protected disk acquired"
cmp "$DISK" "$C/evidence/EV-1.raw"; ok $? "Member 3: image is identical to the disk"
$A status "$C" --json >$R/s.json 2>/dev/null
python3 - "$R/s.json" "$NAME" <<'PY'
import json, sys
s = json.load(open(sys.argv[1])); ev = s["evidence"][0]
assert ev["protection"] == "protected", ev
assert "ALETHEIA-EVID" in ev["source_identity"], ev["source_identity"]
assert any(p["device"] == sys.argv[2] and p["state"] == "protected" for p in s["protection"]), s["protection"]
assert any(c["event"] == "DEVICE_PROTECTED" for c in s["custody"]), s["custody"]
print("     identity:", ev["source_identity"])
PY
ok $? "Member 3: disk serial number and protection recorded; custody event written"
$A verify "$C" EV-1 --timeout 30 >$R/o 2>&1; ok $? "Member 1: image verified"
$A report "$C" --format html --out $R/r.html >/dev/null 2>&1; grep -q "$NAME" $R/r.html && grep -qi protected $R/r.html
ok $? "Member 1: protection state is in the report"
$A protect --case "$C" "$DISK" off >$R/o 2>&1; dd if=/dev/zero of="$DISK" bs=512 count=1 status=none
ok $? "Member 2: writes work again after protection is turned off"
$A custody-check "$C" >/dev/null 2>&1; ok $? "custody chain valid"
pkill -f "$C" 2>/dev/null; rm -rf "$R"
[ $failed -eq 0 ] && echo "WORKFLOW TEST PASSED" || echo "WORKFLOW TEST FAILED"
exit $failed
