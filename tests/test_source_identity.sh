#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Member 3 (242727) source identity and destination-collision tests.
# Uses only temporary regular files; never touches a real disk or block device.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/build"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

pass() { printf 'ok   %s\n' "$1"; }
fail() { printf 'FAIL %s\n' "$1" >&2; exit 1; }

[ -x "$BIN/aletheia" ] || fail "build/aletheia missing; run make first"
[ -x "$BIN/acq_worker" ] || fail "build/acq_worker missing; run make first"

echo "== source identity =="

CASE="$TMP/CASE-SOURCE-ID"
"$BIN/aletheia" init "$CASE" --case-id CASE-SOURCE-ID --examiner "Test Examiner" >/dev/null

SRC_REAL="$TMP/source.bin"
python3 - "$SRC_REAL" <<'PY'
import sys
with open(sys.argv[1], "wb") as f:
    f.write(b"ALETHEIA OS source identity test\n" * 128)
PY
SRC_SIZE="$(wc -c < "$SRC_REAL" | tr -d ' ')"
CANON="$(realpath "$SRC_REAL")"
cp "$SRC_REAL" "$TMP/source.original"

mkdir -p "$TMP/links"
ln -s "$SRC_REAL" "$TMP/links/source-link.bin"

"$BIN/aletheia" acquire "$CASE" "$TMP/links/source-link.bin" --id EV-SYM \
    --label "source via symlink" --algo A --no-verify >/dev/null 2>&1
[ -f "$CASE/evidence/EV-SYM.raw" ] || fail "symlink acquisition image missing"
cmp -s "$SRC_REAL" "$CASE/evidence/EV-SYM.raw" ||
    fail "acquired image differs from source"

python3 - "$CASE/case.db" "$CANON" "$SRC_SIZE" <<'PY'
import sqlite3, sys
db, canon, size = sys.argv[1], sys.argv[2], sys.argv[3]
con = sqlite3.connect(db)
row = con.execute(
    "SELECT detail FROM custody WHERE event='EVIDENCE_ACQUIRED' AND subject=?"
    " ORDER BY seq DESC LIMIT 1",
    ("EV-SYM",),
).fetchone()
assert row is not None, "no EVIDENCE_ACQUIRED custody event"
detail = row[0]
for expected in (f"source={canon}", f"source_size={size}",
                 "source_type=regular-file",
                 f"source_identity=file;{canon};size={size}"):
    assert expected in detail, f"missing {expected!r} in {detail!r}"
src = con.execute("SELECT source, source_identity, protection FROM evidence WHERE id=?",
                  ("EV-SYM",)).fetchone()
assert src is not None and src[0] == canon, \
    f"evidence source is not canonical: {src!r}"
assert src[1].startswith(f"file;{canon};size={size};"), \
    f"source identity is not canonical: {src[1]!r}"
assert src[2] == "regular-file", f"unexpected protection label: {src[2]!r}"
con.close()
print("     custody detail:", detail[:140] + "...")
PY
pass "custody event records canonical path, size, type and identity"

# Destination path is a symlink pointing at the source.
DEST_LINK="$CASE/evidence/EV-DST-LINK.raw"
ln -s "$SRC_REAL" "$DEST_LINK"
if "$BIN/aletheia" acquire "$CASE" "$SRC_REAL" --id EV-DST-LINK --algo A \
    >"$TMP/dst-link.out" 2>&1; then
    fail "destination symlink resolving to source was accepted"
fi
grep -Fq "source resolves to the destination" "$TMP/dst-link.out" ||
    fail "destination symlink rejection message unclear: $(cat "$TMP/dst-link.out")"
[ -L "$DEST_LINK" ] || fail "destination symlink was replaced"
cmp -s "$SRC_REAL" "$TMP/source.original" ||
    fail "source changed after destination symlink test"
pass "symlink destination resolving to source rejected"

# Source path is a symlink pointing at the existing destination file.
DEST_EXIST="$CASE/evidence/EV-SRC-LINK.raw"
cp "$SRC_REAL" "$DEST_EXIST"
cp "$DEST_EXIST" "$TMP/dest.original"
ln -s "$DEST_EXIST" "$TMP/links/source-to-dest.raw"
if "$BIN/aletheia" acquire "$CASE" "$TMP/links/source-to-dest.raw" \
    --id EV-SRC-LINK --algo A >"$TMP/src-link.out" 2>&1; then
    fail "source symlink resolving to destination was accepted"
fi
grep -Fq "source resolves to the destination" "$TMP/src-link.out" ||
    fail "source symlink rejection message unclear: $(cat "$TMP/src-link.out")"
cmp -s "$DEST_EXIST" "$TMP/dest.original" ||
    fail "destination changed after source symlink test"
pass "source symlink resolving to destination rejected"

# Source path is a hard link to the existing destination file.
DEST_HARD="$CASE/evidence/EV-HARD.raw"
cp "$SRC_REAL" "$DEST_HARD"
cp "$DEST_HARD" "$TMP/hard.original"
ln "$DEST_HARD" "$TMP/hard-to-dest.raw"
if "$BIN/aletheia" acquire "$CASE" "$TMP/hard-to-dest.raw" --id EV-HARD \
    --algo A >"$TMP/hard.out" 2>&1; then
    fail "source hard link resolving to destination was accepted"
fi
grep -Fq "source resolves to the destination" "$TMP/hard.out" ||
    fail "source hard link rejection message unclear: $(cat "$TMP/hard.out")"
cmp -s "$DEST_HARD" "$TMP/hard.original" ||
    fail "destination changed after hard link test"
pass "hard link source resolving to destination rejected"

# Direct worker call must refuse a destination that is the source file.
if "$BIN/acq_worker" --source "$SRC_REAL" --dest "$SRC_REAL" \
    --size "$SRC_SIZE" --algo A --progress-fd 1 \
    >"$TMP/worker.out" 2>"$TMP/worker.err"; then
    fail "acq_worker accepted destination equal to source"
fi
grep -Fq "RESULT|FAIL||||source resolves to destination" "$TMP/worker.out" ||
    fail "acq_worker same-file rejection unclear: $(cat "$TMP/worker.out")"
cmp -s "$SRC_REAL" "$TMP/source.original" ||
    fail "source changed after worker same-file test"
pass "acq_worker rejects destination equal to source"

COUNT="$(python3 - "$CASE/case.db" <<'PY'
import sqlite3, sys
con = sqlite3.connect(sys.argv[1])
print(con.execute("SELECT COUNT(*) FROM evidence").fetchone()[0])
con.close()
PY
)"
[ "$COUNT" -eq 1 ] ||
    fail "rejected acquisitions added evidence rows (count=$COUNT)"
CHAIN="$("$BIN/chain_check" --db "$CASE/case.db" --case CASE-SOURCE-ID)"
[[ "$CHAIN" == CHAIN\|valid\|* ]] || fail "custody chain invalid: $CHAIN"
pass "rejected attempts left no evidence rows and chain is valid"

echo "== source identity edge cases =="

CASE_REL="$TMP/CASE-REL"
"$BIN/aletheia" init "$CASE_REL" --case-id CASE-REL --examiner "Test Examiner" >/dev/null

# Relative path through a symlinked directory must still record the
# canonical absolute path.
(
    cd "$TMP/links"
    "$BIN/aletheia" acquire "$CASE_REL" "./source-link.bin" --id EV-REL \
        --algo A --no-verify >/dev/null 2>&1
)
python3 - "$CASE_REL/case.db" "$CANON" "$SRC_SIZE" <<'PY'
import sqlite3, sys
db, canon, size = sys.argv[1], sys.argv[2], sys.argv[3]
con = sqlite3.connect(db)
row = con.execute(
    "SELECT detail FROM custody WHERE event='EVIDENCE_ACQUIRED' AND subject=?",
    ("EV-REL",),
).fetchone()
assert row is not None, "no custody event for relative source"
detail = row[0]
for expected in (f"source={canon}", f"source_size={size}",
                 "source_type=regular-file"):
    assert expected in detail, f"missing {expected!r} in {detail!r}"
con.close()
PY
pass "relative symlink source resolves to canonical path"

# Directories and FIFOs are not valid evidence sources.
mkdir "$TMP/not-a-file"
if "$BIN/aletheia" acquire "$CASE_REL" "$TMP/not-a-file" --id EV-DIR \
    --algo A >"$TMP/dir.out" 2>&1; then
    fail "directory source was accepted"
fi
grep -Fq "unsupported source type" "$TMP/dir.out" ||
    fail "directory rejection message unclear: $(cat "$TMP/dir.out")"

mkfifo "$TMP/source.fifo"
if "$BIN/aletheia" acquire "$CASE_REL" "$TMP/source.fifo" --id EV-FIFO \
    --algo A >"$TMP/fifo.out" 2>&1; then
    fail "FIFO source was accepted"
fi
grep -Fq "unsupported source type" "$TMP/fifo.out" ||
    fail "FIFO rejection message unclear: $(cat "$TMP/fifo.out")"
pass "unsupported source types rejected"

# A symlinked evidence directory must not let the destination resolve back
# to the source file.
CASE_PARENT="$TMP/CASE-PARENT"
"$BIN/aletheia" init "$CASE_PARENT" --case-id CASE-PARENT \
    --examiner "Test Examiner" >/dev/null
ALIAS_DIR="$TMP/alias-evidence"
mkdir "$ALIAS_DIR"
SRC_PARENT="$ALIAS_DIR/EV-PARENT.raw"
cp "$SRC_REAL" "$SRC_PARENT"
rmdir "$CASE_PARENT/evidence"
ln -s "$ALIAS_DIR" "$CASE_PARENT/evidence"
if "$BIN/aletheia" acquire "$CASE_PARENT" "$SRC_PARENT" --id EV-PARENT \
    --algo A >"$TMP/parent.out" 2>&1; then
    fail "symlinked evidence directory resolving to source was accepted"
fi
grep -Fq "source resolves to the destination" "$TMP/parent.out" ||
    fail "symlinked parent rejection message unclear: $(cat "$TMP/parent.out")"
cmp -s "$SRC_PARENT" "$TMP/source.original" ||
    fail "source changed after symlinked parent test"
pass "symlinked evidence directory resolving to source rejected"

echo
echo "SOURCE IDENTITY TESTS PASSED"
