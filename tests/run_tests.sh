#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# End-to-end integration test for ALETHEIA OS:
#   acquisition A/B -> verification service -> custody daemon -> checkpoints ->
#   signals (SIGINT/SIGTERM, .partial), tamper detection, reports, dashboard.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/build"
export PATH="$BIN:$PATH"
TMP="$(mktemp -d)"
PIDS=()

cleanup() {
    for p in "${PIDS[@]:-}"; do
        [ -n "$p" ] && kill -TERM "$p" 2>/dev/null || true
    done
    # Reap background services spawned by `aletheia verify` for this test tree.
    pkill -TERM -f "$TMP" 2>/dev/null || true
    sleep 0.2
    for p in "${PIDS[@]:-}"; do
        [ -n "$p" ] && kill -KILL "$p" 2>/dev/null || true
    done
    pkill -KILL -f "$TMP" 2>/dev/null || true
    rm -rf "$TMP"
}
trap cleanup EXIT

pass() { printf 'ok   %s\n' "$1"; }
fail() { printf 'FAIL %s\n' "$1" >&2; exit 1; }

# Poll a shell condition (passed as a command) until it succeeds or times out.
wait_until() {
    local secs="$1"; shift
    local n=$((secs * 10))
    for _ in $(seq 1 "$n"); do
        if "$@" >/dev/null 2>&1; then return 0; fi
        sleep 0.1
    done
    return 1
}

echo "== hashes =="
"$BIN/hash_test"

echo "== repository layout =="
for p in README.md Makefile app/aletheia.pro module1-242757 module2-242709 \
         module3-242727 extra-feature xv6 patches/combined.patch \
         patches/member1.patch patches/member2.patch patches/member3.patch \
         graphs report tests; do
    [ -e "$ROOT/$p" ] || fail "required path missing: $p"
done
for pat in 'build/' '*.o' '*.d' '*.img' '*.sym' '*.asm' 'fs.img' 'xv6.img' \
           '*.pro.user' 'moc_*' 'ui_*'; do
    grep -Fqx "$pat" "$ROOT/.gitignore" || fail ".gitignore missing pattern: $pat"
done
if git -C "$ROOT" rev-parse --git-dir >/dev/null 2>&1; then
    git -C "$ROOT" apply -R --check patches/combined.patch ||
        fail "patches/combined.patch does not match the integrated xv6 tree"
fi
pass "layout, .gitignore and combined xv6 patch check"

echo "== case init =="
CASE="$TMP/CASE-2026-001"
"$BIN/aletheia" init "$CASE" --case-id CASE-2026-001 --examiner "Test Examiner" --chain-algo B >/dev/null
[ -f "$CASE/case.db" ] || fail "case.db not created"
[ -p "$CASE/runtime/evidence.fifo" ] || fail "evidence.fifo not created"
[ -p "$CASE/runtime/custody.fifo" ] || fail "custody.fifo not created"
pass "case initialized with runtime FIFOs"
if "$BIN/aletheia" init "$CASE" --case-id DIFFERENT --examiner "Other" >"$TMP/reinit.out" 2>&1; then
    fail "case directory accepted a different case ID"
fi
grep -q 'already belongs to CASE-2026-001' "$TMP/reinit.out" ||
    fail "conflicting case ID did not give a clear error"
CASE_COUNT="$(python3 - "$CASE/case.db" <<'PY'
import sqlite3, sys
with sqlite3.connect(sys.argv[1]) as db:
    print(db.execute("SELECT COUNT(*) FROM cases").fetchone()[0])
PY
)"
[ "$CASE_COUNT" -eq 1 ] || fail "conflicting init added a second case"
pass "conflicting case ID rejected"

echo "== acquisition (algorithms A and B) =="
SRC="$TMP/source.raw"
head -c 4194304 /dev/urandom > "$SRC"
SRC_SHA="$(sha256sum "$SRC" | awk '{print $1}')"
SRC_REAL="$(realpath "$SRC")"
"$BIN/aletheia" acquire "$CASE" "$SRC" --id EV-A --label "algo A" --algo A --no-verify >"$TMP/acq-a.out" 2>"$TMP/acq-a.err"
"$BIN/aletheia" acquire "$CASE" "$SRC" --id EV-B --label "algo B" --algo B --no-verify >"$TMP/acq-b.out" 2>"$TMP/acq-b.err"
grep -q "^ACQUIRED|EV-A|$SRC_SHA|4194304|" "$TMP/acq-a.out" || fail "algo A acquire output wrong"
grep -q "^ACQUIRED|EV-B|$SRC_SHA|4194304|" "$TMP/acq-b.out" || fail "algo B acquire output wrong"
[ -f "$CASE/evidence/EV-A.raw" ] || fail "algo A image missing"
[ -f "$CASE/evidence/EV-B.raw" ] || fail "algo B image missing"
cmp -s "$SRC" "$CASE/evidence/EV-A.raw" || fail "algo A image differs"
cmp -s "$SRC" "$CASE/evidence/EV-B.raw" || fail "algo B image differs"
pass "both algorithms produced identical images with correct digest"

python3 - "$CASE/case.db" "$SRC_REAL" "$SRC_SHA" "$CASE/runtime/progress.json" <<'PY'
import json, sqlite3, sys
db, src, sha, progress = sys.argv[1:5]
con = sqlite3.connect(db)
for ev_id in ("EV-A", "EV-B"):
    row = con.execute(
        "SELECT source, dest, size, status, sha256, protection, source_identity"
        " FROM evidence WHERE id=?", (ev_id,)).fetchone()
    assert row is not None, f"{ev_id} row missing"
    source, dest, size, status, digest, protection, identity = row
    assert source == src, f"source not canonical: {source!r} != {src!r}"
    assert size == 4194304 and status == "complete", row
    assert digest == sha, "stored digest mismatch"
    assert dest.endswith(f"/evidence/{ev_id}.raw"), dest
    assert protection == "regular-file", protection
    assert identity.startswith(f"file;{src};size=4194304;"), identity
mode = con.execute("SELECT chain_algo FROM cases").fetchone()[0]
assert mode == "B", mode
con.close()
p = json.load(open(progress))
assert p["status"] == "complete" and p["percent"] == 100.0, p
print("ok   evidence metadata, canonical source identity and progress.json")
PY

echo "== verify_worker standalone (algorithms A and B) =="
IMG="$CASE/evidence/EV-A.raw"
BLK2="$(python3 - "$IMG" <<'PY'
import hashlib, sys
with open(sys.argv[1], "rb") as f:
    print(hashlib.blake2b(f.read(), digest_size=32).hexdigest())
PY
)"
for algo in A B; do
    WOUT="$("$BIN/verify_worker" --image "$IMG" --progress-fd 1 --algo "$algo")"
    echo "$WOUT" | grep -q "^RESULT|OK|$SRC_SHA|$BLK2|4194304$" ||
        fail "verify_worker algo $algo result wrong: $WOUT"
done
pass "SHA-256 and BLAKE2b-256 digests match for both algorithms"

echo "== custody daemon: FIFO, SIGUSR1, checkpoints =="
DAEMON_LOG="$TMP/custodyd.log"
"$BIN/aletheia" daemon "$CASE" --interval 1 >"$DAEMON_LOG" 2>&1 &
DAEMON_PID=$!
PIDS+=("$DAEMON_PID")
wait_until 5 grep -q "custodyd ready" "$DAEMON_LOG" || fail "custodyd did not become ready"

python3 - "$CASE/runtime/custody.fifo" <<'PY'
import os, sys, time
fd = os.open(sys.argv[1], os.O_WRONLY)
os.write(fd, b"EVENT|tester|NOTE|EV-A|daemon round-trip\n")
os.close(fd)
PY
python3 - "$CASE/case.db" <<'PY' || fail "custody event did not reach the database"
import sqlite3, sys, time
end = time.time() + 5
while True:
    con = sqlite3.connect(sys.argv[1])
    n = con.execute("SELECT COUNT(*) FROM custody WHERE event='NOTE' AND detail='daemon round-trip'").fetchone()[0]
    con.close()
    if n == 1:
        break
    assert time.time() < end, f"daemon round-trip event not journaled (n={n})"
    time.sleep(0.1)
PY
kill -USR1 "$DAEMON_PID" 2>/dev/null || true
wait_until 3 grep -q "SIGUSR1:" "$DAEMON_LOG" || fail "SIGUSR1 status was not logged"
pass "custody.fifo event appended and SIGUSR1 logged status"

echo "== verification service and CLI =="
VSVC_LOG="$TMP/verify-svc.log"
"$BIN/aletheia-verify" --db "$CASE/case.db" --case CASE-2026-001 \
    --evidence-fifo "$CASE/runtime/evidence.fifo" \
    --custody-fifo "$CASE/runtime/custody.fifo" --algo B >"$VSVC_LOG" 2>&1 &
VSVC_PID=$!
PIDS+=("$VSVC_PID")
wait_until 5 grep -q "aletheia-verify ready" "$VSVC_LOG" || fail "aletheia-verify did not start"

"$BIN/aletheia" verify "$CASE" EV-A --algo B --timeout 60 >"$TMP/verify-a.out" 2>"$TMP/verify-a.err" ||
    fail "EV-A did not verify: $(cat "$TMP/verify-a.out" "$TMP/verify-a.err")"
"$BIN/aletheia" verify "$CASE" EV-B --algo B --timeout 60 >"$TMP/verify-b.out" 2>"$TMP/verify-b.err" ||
    fail "EV-B did not verify: $(cat "$TMP/verify-b.out" "$TMP/verify-b.err")"
grep -q "^VERIFY|EV-A|verified|expected=$SRC_SHA|actual=$SRC_SHA|blake2b=$BLK2$" "$TMP/verify-a.out" ||
    fail "EV-A verify output wrong: $(cat "$TMP/verify-a.out")"
grep -q "^VERIFY|EV-B|verified|expected=$SRC_SHA|actual=$SRC_SHA|blake2b=$BLK2$" "$TMP/verify-b.out" ||
    fail "EV-B verify output wrong: $(cat "$TMP/verify-b.out")"

python3 - "$CASE/case.db" "$SRC_SHA" "$BLK2" <<'PY'
import sqlite3, sys, time
db, sha, blk = sys.argv[1:4]
end = time.time() + 5
while time.time() < end:
    con = sqlite3.connect(db)
    n = con.execute("SELECT COUNT(*) FROM custody WHERE event='EVIDENCE_VERIFIED'").fetchone()[0]
    con.close()
    if n >= 2:
        break
    time.sleep(0.1)
con = sqlite3.connect(db)
for ev_id in ("EV-A", "EV-B"):
    row = con.execute("SELECT status, sha256, verified_sha256, blake2b FROM evidence WHERE id=?",
                      (ev_id,)).fetchone()
    assert row == ("verified", sha, sha, blk), (ev_id, row)
n = con.execute("SELECT COUNT(*) FROM custody WHERE event='EVIDENCE_VERIFIED'").fetchone()[0]
assert n >= 2, f"verification audit events missing: {n}"
con.close()
PY
pass "verification service verified both images and recorded audit events"

echo "== dashboard API =="
PPORT=18505
ALETHEIA_BIN="$BIN/aletheia" python3 "$ROOT/module1-242757/dashboard/server.py" \
    --cases-root "$TMP" --port "$PPORT" >"$TMP/server.log" 2>&1 &
SPID=$!
PIDS+=("$SPID")
python3 - "$PPORT" <<'PY' || fail "dashboard server did not start"
import socket, sys, time
end = time.time() + 5
while True:
    try:
        s = socket.create_connection(("127.0.0.1", int(sys.argv[1])), timeout=0.2)
        s.close()
        break
    except OSError:
        assert time.time() < end, "dashboard server never accepted connections"
        time.sleep(0.1)
PY
python3 - "$PPORT" <<'PY'
import json, urllib.error, urllib.request

BASE = "http://127.0.0.1:%d" % int(__import__("sys").argv[1])

def get(path):
    with urllib.request.urlopen(BASE + path) as r:
        return r.status, dict(r.headers), r.read()

status, headers, body = get("/api/cases")
cases = json.loads(body)
assert status == 200 and cases["ok"], cases
assert any(c["case_id"] == "CASE-2026-001" for c in cases["cases"]), cases

status, headers, body = get("/api/case?case=CASE-2026-001")
data = json.loads(body)["data"]
assert data["case"]["case_id"] == "CASE-2026-001"
assert data["chain"]["valid"] is True and data["chain"]["algo"] == "B"
assert len(data["evidence"]) == 2, len(data["evidence"])
assert isinstance(data["progress"], dict), data["progress"]

status, headers, body = get("/api/report?case=CASE-2026-001&format=json&download=1")
assert "attachment" in headers.get("Content-Disposition", ""), headers
report = json.loads(body)
assert report["chain"]["valid"] is True and report["summary"]["verified"] == 2

status, headers, body = get("/api/report?case=CASE-2026-001&format=html")
assert b"CASE-2026-001" in body and b"Custody chain: VALID" in body

status, headers, body = get("/")
assert b"ALETHEIA" in body, "index page missing"
assert headers.get("X-Content-Type-Options") == "nosniff"

for bad in ("/api/case?case=missing", "/api/case?case=..%2F..%2Fetc"):
    try:
        get(bad)
        raise AssertionError("expected 404 for " + bad)
    except urllib.error.HTTPError as e:
        assert e.code == 404, (bad, e.code)

# POST without X-Aletheia is rejected.
req = urllib.request.Request(BASE + "/api/check", data=b"{}", method="POST",
                             headers={"Content-Type": "application/json"})
try:
    urllib.request.urlopen(req)
    raise AssertionError("POST without X-Aletheia was accepted")
except urllib.error.HTTPError as e:
    assert e.code == 403, e.code

# POST with the header runs the backend check.
req = urllib.request.Request(
    BASE + "/api/check",
    data=json.dumps({"case": "CASE-2026-001"}).encode(),
    method="POST",
    headers={"Content-Type": "application/json", "X-Aletheia": "1"},
)
with urllib.request.urlopen(req) as r:
    res = json.load(r)
assert res["ok"] is True and "CHAIN|valid|" in res["stdout"], res
print("ok   dashboard REST API, traversal guard and POST header")
PY

echo "== tamper detection =="
# Truncate the acquired image, then re-verify through the running service.
truncate -s 3145728 "$CASE/evidence/EV-A.raw"
set +e
"$BIN/aletheia" verify "$CASE" EV-A --algo B --timeout 60 >"$TMP/verify-mismatch.out" 2>"$TMP/verify-mismatch.err"
VRC=$?
set -e
[ "$VRC" -eq 1 ] || fail "truncated image should verify with exit 1, got $VRC: $(cat "$TMP/verify-mismatch.out" "$TMP/verify-mismatch.err")"
grep -q "^VERIFY|EV-A|mismatch|expected=$SRC_SHA|actual=" "$TMP/verify-mismatch.out" ||
    fail "mismatch output wrong: $(cat "$TMP/verify-mismatch.out")"
python3 - "$CASE/case.db" "$CASE/evidence/EV-A.raw" <<'PY' || fail "mismatch was not recorded"
import hashlib, sqlite3, sys, time
db, image = sys.argv[1], sys.argv[2]
end = time.time() + 5
while True:
    con = sqlite3.connect(db)
    row = con.execute("SELECT status, verified_sha256 FROM evidence WHERE id='EV-A'").fetchone()
    ev = con.execute("SELECT COUNT(*) FROM custody WHERE event='VERIFICATION_MISMATCH' AND subject='EV-A'").fetchone()[0]
    con.close()
    if row and row[0] == "mismatch" and ev == 1:
        break
    assert time.time() < end, f"mismatch not journaled (row={row!r}, events={ev})"
    time.sleep(0.1)
actual = hashlib.sha256(open(image, "rb").read()).hexdigest()
assert row[0] == "mismatch" and row[1] == actual, (row, actual)
PY
pass "truncated image reported as mismatch, not verified"

# Put the original bytes back: the same image must verify again.
cp "$CASE/evidence/EV-A.raw" "$TMP/EV-A.truncated"
cp "$SRC" "$CASE/evidence/EV-A.raw"
"$BIN/aletheia" verify "$CASE" EV-A --algo B --timeout 60 >"$TMP/verify-restored.out" 2>&1 ||
    fail "restored image did not verify: $(cat "$TMP/verify-restored.out")"
grep -q "^VERIFY|EV-A|verified|expected=$SRC_SHA|actual=$SRC_SHA|blake2b=$BLK2$" "$TMP/verify-restored.out" ||
    fail "restored image output wrong: $(cat "$TMP/verify-restored.out")"
pass "restored image verifies again after a mismatch"
cp "$TMP/EV-A.truncated" "$CASE/evidence/EV-A.raw"
"$BIN/aletheia" verify "$CASE" EV-A --algo B --timeout 60 >/dev/null 2>&1 &&
    fail "image truncated a second time was accepted"

# Modified journal copy must be reported as broken.
cp "$CASE/case.db" "$TMP/tampered.db"
python3 - "$TMP/tampered.db" <<'PY'
import sqlite3, sys
c = sqlite3.connect(sys.argv[1])
c.execute("UPDATE custody SET detail='tampered' WHERE seq=2")
c.commit()
c.close()
PY
set +e
CHOUT="$("$BIN/chain_check" --db "$TMP/tampered.db" --case CASE-2026-001 2>&1)"
CHRC=$?
set -e
[ "$CHRC" -eq 1 ] || fail "tampered journal should exit 1, got $CHRC: $CHOUT"
[[ "$CHOUT" == CHAIN\|broken\|2\|* ]] || fail "tampered journal output wrong: $CHOUT"
pass "modified journal copy reported as broken at seq 2"

echo "== verify service SIGTERM: operational failure, not tamper =="
"$BIN/aletheia-verify" --db "$CASE/case.db" --case CASE-2026-001 \
    --evidence-fifo "$CASE/runtime/evidence.fifo" \
    --custody-fifo "$CASE/runtime/custody.fifo" --algo B >/dev/null 2>&1 &
VSVC2_PID=$!
PIDS+=("$VSVC2_PID")
sleep 0.4
kill -TERM "$VSVC2_PID" 2>/dev/null || true
wait "$VSVC2_PID" || fail "idle verification service did not exit cleanly"
kill -INT "$VSVC_PID" 2>/dev/null || true
wait "$VSVC_PID" || fail "SIGINT to the verification service was not a clean exit"
pass "verification worker stopped cleanly"

echo "== custodyd SIGTERM during journal writes =="
python3 - "$CASE/runtime/custody.fifo" <<'PY' &
import os, sys
fd = os.open(sys.argv[1], os.O_WRONLY)
for i in range(1200):  # more than the 1024-slot queue holds
    os.write(fd, f"EVENT|tester|NOTE|EV-B|burst-{i}\n".encode())
os.close(fd)
PY
# Give the listener a moment to pull events, then terminate mid-drain.
python3 - "$CASE/case.db" <<'PY' || true
import sqlite3, sys, time
end = time.time() + 2
while time.time() < end:
    con = sqlite3.connect(sys.argv[1])
    n = con.execute("SELECT COUNT(*) FROM custody WHERE detail LIKE 'burst-%'").fetchone()[0]
    con.close()
    if n >= 1:
        break
    time.sleep(0.05)
PY
if "$BIN/aletheia" daemon "$CASE" >"$TMP/second.log" 2>&1; then
    fail "a second custodyd was allowed on the same case"
fi
kill -TERM "$DAEMON_PID"
wait "$DAEMON_PID" || fail "custodyd did not exit cleanly on SIGTERM"
grep -q "final checkpoint written; shutting down" "$DAEMON_LOG" ||
    fail "custodyd did not log the final checkpoint"
"$BIN/aletheia" custody-check "$CASE" >/dev/null || fail "chain invalid after custodyd SIGTERM"
python3 - "$CASE/case.db" <<'PY'
import sqlite3, sys
con = sqlite3.connect(sys.argv[1])
count = con.execute("SELECT COUNT(*) FROM custody").fetchone()[0]
last = con.execute("SELECT entries, result FROM checkpoints ORDER BY id DESC LIMIT 1").fetchone()
burst = con.execute("SELECT COUNT(*) FROM custody WHERE detail LIKE 'burst-%'").fetchone()[0]
con.close()
assert last is not None, "no checkpoint written"
assert last == (count, "valid"), f"final checkpoint {last} != entries {count}"
assert burst == 1200, f"custodyd lost events on SIGTERM: {burst}/1200 journaled"
print(f"ok   final checkpoint: entries={last[0]} result={last[1]} (burst events {burst}/1200)")
PY
# Restart the daemon on the same journal: it must still be valid.
"$BIN/aletheia" daemon "$CASE" --interval 1 >"$TMP/custodyd2.log" 2>&1 &
DAEMON2_PID=$!
PIDS+=("$DAEMON2_PID")
wait_until 5 grep -q "custodyd ready" "$TMP/custodyd2.log" || fail "custodyd restart failed"
sleep 0.3
kill -TERM "$DAEMON2_PID" 2>/dev/null || true
wait "$DAEMON2_PID" 2>/dev/null || true
"$BIN/aletheia" custody-check "$CASE" >/dev/null || fail "chain invalid after custodyd restart"
pass "custodyd committed a final checkpoint and chain stayed valid after restart"

echo "== interrupted acquisition (SIGINT -> .partial) =="
BIG="$TMP/big.raw"
truncate -s 268435456 "$BIG"
[ "$(stat -c %s "$BIG")" -eq 268435456 ] || fail "big source not created"
"$BIN/aletheia" acquire "$CASE" "$BIG" --id EV-INT --label "interrupted" --algo B \
    --block-size 4096 --ring-slots 2 --no-verify >"$TMP/acq-int.out" 2>"$TMP/acq-int.err" &
ACQ_PID=$!
wait_until 5 test -e "$CASE/evidence/EV-INT.raw" || fail "acquisition destination never appeared"
kill -INT "$ACQ_PID" 2>/dev/null || true
set +e
wait "$ACQ_PID"
ARC=$?
set -e
[ "$ARC" -eq 2 ] || fail "interrupted acquisition should exit 2, got $ARC: $(cat "$TMP/acq-int.out" "$TMP/acq-int.err")"
[ ! -e "$CASE/evidence/EV-INT.raw" ] || fail "interrupted acquisition left a final .raw image"
[ -f "$CASE/evidence/EV-INT.raw.partial" ] || fail "interrupted acquisition did not keep a .partial image"
grep -q "^ACQUIRE-PARTIAL|EV-INT|.*\.raw\.partial|" "$TMP/acq-int.out" ||
    fail "partial acquisition output wrong: $(cat "$TMP/acq-int.out")"
python3 - "$CASE/case.db" <<'PY'
import re, sqlite3, sys
con = sqlite3.connect(sys.argv[1])
row = con.execute("SELECT status, dest, sha256, size FROM evidence WHERE id='EV-INT'").fetchone()
assert row is not None, "partial evidence row missing"
status, dest, sha, size = row
assert status == "partial", status
assert dest.endswith("/evidence/EV-INT.raw.partial"), dest
assert re.fullmatch(r"[0-9a-f]{64}", sha or ""), sha
assert 0 <= size < 268435456, size
ev = con.execute("SELECT detail FROM custody WHERE event='ACQUISITION_PARTIAL' AND subject='EV-INT'").fetchone()
assert ev is not None and "protection=regular-file" in ev[0], ev
con.close()
PY
pass "SIGINT during acquisition produced .partial and status partial"

# Direct worker SIGTERM test (worker flushes, closes and renames to .partial).
"$BIN/acq_worker" --source "$BIG" --dest "$TMP/direct.raw" --size 268435456 \
    --algo B --block-size 4096 --ring-slots 2 --progress-fd 1 \
    >"$TMP/direct.out" 2>"$TMP/direct.err" &
WPID=$!
wait_until 5 test -e "$TMP/direct.raw" || fail "worker destination never appeared"
kill -TERM "$WPID" 2>/dev/null || true
set +e
wait "$WPID"
WRC=$?
set -e
[ "$WRC" -eq 2 ] || fail "worker SIGTERM should exit 2, got $WRC"
[ ! -e "$TMP/direct.raw" ] && [ -f "$TMP/direct.raw.partial" ] ||
    fail "worker did not rename destination to .partial"
grep -q "^RESULT|PARTIAL|" "$TMP/direct.out" || fail "worker partial result missing"
pass "acq_worker SIGTERM flushed, closed and renamed to .partial"

echo "== interrupted verification recorded as operational failure =="
CASE2="$TMP/CASE-VERIFY-INT"
"$BIN/aletheia" init "$CASE2" --case-id CASE-VERIFY-INT --examiner "Test Examiner" >/dev/null
"$BIN/aletheia" acquire "$CASE2" "$BIG" --id EV-SLOW --algo A --no-verify >/dev/null 2>&1 ||
    fail "slow acquisition for verify interrupt test failed"
"$BIN/aletheia" verify "$CASE2" EV-SLOW --algo A --timeout 30 \
    >"$TMP/verify-int.out" 2>"$TMP/verify-int.err" &
VCLI_PID=$!
wait_until 10 grep -q "VERIFY-START|EV-SLOW" "$CASE2/runtime/verify.log" ||
    fail "verify worker did not start for interrupt test"
VSPID="$(pgrep -f "aletheia-verify --db $CASE2/case.db" | head -n1 || true)"
[ -n "$VSPID" ] || fail "cannot find spawned aletheia-verify process"
kill -TERM "$VSPID"
for _ in $(seq 1 300); do
    kill -0 "$VCLI_PID" 2>/dev/null || break
    sleep 0.1
done
if kill -0 "$VCLI_PID" 2>/dev/null; then
    kill -KILL "$VCLI_PID" 2>/dev/null || true
    fail "verify CLI did not finish after service SIGTERM"
fi
set +e
wait "$VCLI_PID"
VIRC=$?
set -e
[ "$VIRC" -eq 2 ] || fail "interrupted verification CLI should exit 2, got $VIRC: $(cat "$TMP/verify-int.out" "$TMP/verify-int.err")"
grep -q "^VERIFY|EV-SLOW|failed|" "$TMP/verify-int.out" ||
    fail "interrupted verification output wrong: $(cat "$TMP/verify-int.out")"
python3 - "$CASE2/case.db" <<'PY' || fail "operational failure was not recorded in journal"
import sqlite3, sys, time
db = sys.argv[1]
end = time.time() + 5
while True:
    con = sqlite3.connect(db)
    row = con.execute("SELECT status, verified_sha256, verified_at FROM evidence WHERE id='EV-SLOW'").fetchone()
    fail_ev = con.execute("SELECT detail FROM custody WHERE event='VERIFICATION_FAILED' AND subject='EV-SLOW'").fetchone()
    con.close()
    if fail_ev is not None or time.time() >= end:
        break
    time.sleep(0.1)
assert row is not None and row[0] == "failed", row
assert row[1] == "" and row[2], row
assert fail_ev is not None and "operational failure" in fail_ev[0], fail_ev
con = sqlite3.connect(db)
bad = con.execute("SELECT COUNT(*) FROM custody WHERE event='VERIFICATION_MISMATCH' AND subject='EV-SLOW'").fetchone()[0]
con.close()
assert bad == 0, "interruption was misclassified as tamper"
PY
"$BIN/aletheia" custody-check "$CASE2" >/dev/null || fail "CASE2 chain invalid"
pass "service SIGTERM saved operational failure, not tamper"

echo "== SIGINT to the GUI stops the whole application =="
if [ -x "$BIN/aletheia-gui" ]; then
    CASE3="$TMP/gui/CASE-GUI"
    "$BIN/aletheia" init "$CASE3" --case-id CASE-GUI --examiner "Test Examiner" >/dev/null
    QT_QPA_PLATFORM=offscreen setsid "$BIN/aletheia-gui" --cases-root "$TMP/gui" --start-services \
        >"$TMP/gui.log" 2>&1 &
    GUI_PID=$!
    PIDS+=("$GUI_PID")
    wait_until 10 grep -q "aletheia-verify ready" "$CASE3/runtime/verify.log" ||
        fail "GUI did not start aletheia-verify: $(cat "$TMP/gui.log")"
    wait_until 10 grep -q "custodyd ready" "$CASE3/runtime/custodyd.log" ||
        fail "GUI did not start custodyd"
    # One acquisition must reach all three modules without further input.
    "$BIN/aletheia" acquire "$CASE3" "$SRC" --id EV-G >/dev/null 2>&1
    wait_until 10 grep -q "VERIFY|EV-G|verified" "$CASE3/runtime/verify.log" ||
        fail "evidence did not flow to the verification service"
    # A terminal sends Ctrl+C to the whole process group. The services must be
    # outside it, so that the window can stop them one after the other.
    for p in $(pgrep -f "/(custodyd|aletheia-verify) .*$CASE3"); do
        [ "$(ps -o pgid= -p "$p" | tr -d ' ')" != "$GUI_PID" ] ||
            fail "a service shares the window's process group"
    done
    kill -INT -- "-$GUI_PID"
    wait "$GUI_PID" || fail "GUI did not exit cleanly on SIGINT: $(cat "$TMP/gui.log")"
    if pgrep -f "$CASE3" >/dev/null; then
        fail "processes left after SIGINT: $(pgrep -af "$CASE3")"
    fi
    grep -q "final checkpoint written; shutting down" "$CASE3/runtime/custodyd.log" ||
        fail "custodyd wrote no final checkpoint on GUI shutdown"
    "$BIN/aletheia" custody-check "$CASE3" >/dev/null || fail "chain invalid after GUI shutdown"
    pass "one SIGINT closed the GUI, custodyd and aletheia-verify; no process left"
else
    echo "skip aletheia-gui not built"
fi

echo "== reports =="
"$BIN/aletheia" report "$CASE" --format json --out "$TMP/report.json" >/dev/null
"$BIN/aletheia" report "$CASE" --format html --out "$TMP/report.html" >/dev/null
[ -s "$TMP/report.json" ] || fail "json report empty"
grep -q 'CASE-2026-001' "$TMP/report.html" || fail "html report missing case id"
grep -q 'Custody chain: VALID' "$TMP/report.html" || fail "html report chain status missing"
python3 - "$TMP/report.json" "$TMP/report.html" <<'PY'
import json, sys
data = json.load(open(sys.argv[1]))
html = open(sys.argv[2]).read()
assert data["tool"] == "ALETHEIA OS"
assert data["chain"]["valid"] is True and data["chain"]["algo"] == "B"
assert len(data["evidence"]) == 3, len(data["evidence"])
by_id = {e["id"]: e for e in data["evidence"]}
assert by_id["EV-A"]["status"] == "mismatch"
assert by_id["EV-B"]["status"] == "verified"
assert by_id["EV-INT"]["status"] == "partial"
s = data["summary"]
assert s["verified"] == 1 and s["mismatched"] == 1 and s["partial"] == 1, s
assert data["last_checkpoint"] is not None and data["last_checkpoint"]["result"] == "valid"
assert data["last_checkpoint"]["entries"] == 6 or data["last_checkpoint"]["entries"] >= 1
assert len(data["timeline"]) == len(data["custody"])
for needle in ("MISMATCH", "PARTIAL", "Custody chain: VALID", "Evidence protection state"):
    assert needle in html, needle
print("ok   report JSON and HTML content")
PY

echo "== protection interface (unpatched kernel) =="
set +e
POUT="$("$BIN/protect_ctl" /dev/aletheia-no-such status 2>&1)"
PRC=$?
set -e
[ "$PRC" -eq 1 ] || fail "protect_ctl unsupported should exit 1, got $PRC"
[[ "$POUT" == PROTECT\|aletheia-no-such\|unsupported\|* ]] ||
    fail "protect_ctl unsupported output wrong: $POUT"
pass "protect_ctl reports unsupported without the kernel patch"
# A block device without the protection attribute must be refused before open.
BLKDEV=""
for b in /sys/block/*; do
    d="/dev/$(basename "$b")"
    [ -b "$d" ] || continue
    [ -e "$b/aletheia_protected" ] && continue
    BLKDEV="$d"; break
done
if [ -n "$BLKDEV" ]; then
    if "$BIN/aletheia" acquire "$CASE" "$BLKDEV" --id EV-BLK >"$TMP/blk.out" 2>&1; then
        fail "unprotected block source was accepted"
    fi
    grep -q "refusing unprotected block source" "$TMP/blk.out" ||
        fail "unprotected block source error unclear: $(cat "$TMP/blk.out")"
    [ ! -e "$CASE/evidence/EV-BLK.raw" ] || fail "block source created an image"
    pass "unprotected block device refused before any read ($BLKDEV)"
else
    echo "skip no unprotected block device available in this environment"
fi

echo "== status / custody-check JSON =="
"$BIN/aletheia" status "$CASE" --json >"$TMP/status.json" 2>/dev/null
python3 - "$TMP/status.json" "$CASE/case.db" <<'PY'
import json, sqlite3, sys
s = json.load(open(sys.argv[1]))
assert s["ok"] is True
assert s["case"]["case_id"] == "CASE-2026-001" and s["case"]["chain_algo"] == "B"
assert s["chain"]["valid"] is True and s["chain"]["algo"] == "B"
assert len(s["evidence"]) == 3
assert any(cp["result"] == "valid" for cp in s["checkpoints"])
assert isinstance(s["protection"], list)
con = sqlite3.connect(sys.argv[2])
n = con.execute("SELECT COUNT(*) FROM custody").fetchone()[0]
con.close()
assert s["chain"]["entries"] == n, (s["chain"]["entries"], n)
PY
"$BIN/aletheia" custody-check "$CASE" --json >"$TMP/chain.json" 2>/dev/null
python3 - "$TMP/chain.json" <<'PY'
import json, sys
c = json.load(open(sys.argv[1]))
assert c["valid"] is True and c["algo"] == "B" and c["entries"] > 10, c
PY
pass "status and custody-check JSON agree"

echo
echo "ALL TESTS PASSED"
