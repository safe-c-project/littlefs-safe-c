#!/bin/bash
# Gate for the littlefs Safe C port. Builds four variants of lfs.c + lfs_util.c:
#   upstream  a git worktree of $BASE, Apple clang
#   plain     this branch, Apple clang (upstream's flags: -std=c99 -Wall
#             -Wextra -pedantic, which must stay warning-free)
#   safec     this branch, lfs.c and lfs_util.c compiled with the Safe C
#             compiler ($SAFE_FLAGS); everything else (runner, block
#             devices, test cases) plain
#   asan      upstream with -fsanitize=address (oracle for memory errors)
# then runs upstream's test suite (scripts/test.py, tests/*.toml) against
# upstream, plain and safec, and the image differential
# (safe-c-tests/image_diff.c) against all four: every variant must print
# upstream's lines, and nothing may die by a signal that upstream survives.
# Usage: ./safe-c-gate.sh [nmut=300] [seed=1]
set -u
cd "$(dirname "$0")"
ROOT=$PWD
NMUT=${1:-300}
SEED=${2:-1}
BASE=6cb4e86
CC=/usr/bin/clang
SAFEC=${SAFEC_CC:-$HOME/git/llvm-safe-c-fam/build.noindex/bin/clang}
# (With the ownership pass off, an __unsafe function needed only for
# ownership, such as lfs_cache_init, looks unneeded: -Wno-unused-unsafe.)
SAFE_FLAGS=${SAFE_FLAGS-"-fsafe-c -mllvm -safe-c-ownership=false -Wno-unused-unsafe"}
export SDKROOT=${SDKROOT:-$(xcrun --show-sdk-path)}
B=$ROOT/safe-c-build
J=${JOBS:-8}
fail=0
note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
mkdir -p "$B"

# scripts/test.py needs the toml module.
[ -x "$B/venv/bin/python3" ] || { python3 -m venv "$B/venv" && "$B/venv/bin/pip" -q install toml; } >/dev/null 2>&1
export PATH=$B/venv/bin:$PATH

# 1. Test runners: upstream and plain with upstream's Makefile.
[ -d "$B/upstream-src" ] || git worktree add --detach "$B/upstream-src" "$BASE" >/dev/null 2>&1 ||
  { bad "worktree $BASE"; exit 1; }
runner() { # src builddir log
  mkdir -p "$2/runners" "$2/bd" "$2/tests"
  make -C "$1" -j"$J" test-runner BUILDDIR="$2" CC="$CC" NO_COV=1 >"$3" 2>&1
}
runner "$B/upstream-src" "$B/up" "$B/up.log" & runner "$ROOT" "$B/plain" "$B/plain.log" & wait
[ -x "$B/up/runners/test_runner" ] || { tail -20 "$B/up.log"; bad "upstream runner build"; exit 1; }
[ -x "$B/plain/runners/test_runner" ] || { tail -20 "$B/plain.log"; bad "plain runner build"; exit 1; }
grep -q 'warning:' "$B/plain.log" && { grep 'warning:' "$B/plain.log" | head; bad "plain build has warnings"; }

# 2. The safec runner: the plain runner's objects with lfs and lfs_util
#    replaced. Tests marked `in = "lfs.c"` are appended to lfs.c by test.py;
#    they go in a legacy header (unchecked test code) included after lfs.c,
#    with the assert printers prettyasserts.py put before it. lfs.c itself
#    keeps plain LFS_ASSERT (assert) here.
S=$B/safec
# A failed compile must not leave the last run's objects or runner to be
# tested in their place.
rm -rf "$S" "$B/diff/diff-safec"
mkdir -p "$S"
n=$(wc -l <lfs.c)
T=$B/plain/lfs.t.c
L=$(grep -n '^#line 1 "lfs.c"' "$T" | cut -d: -f1)
[ -n "$L" ] && [ "$(sed -n "$((L + n + 1))p" "$T")" = "$(sed -n "$((8 + n + 1))p" "$B/plain/lfs.t.a.c")" ] ||
  { bad "lfs.t.c layout changed"; exit 1; }
# strcpy stays "unavailable" under -fsafe-c even in a legacy header
# (safe-c-asks/02); the test cases' calls go to a memcpy of the same bytes.
{ printf '#pragma clang safe_c legacy\n#undef LFS_TRACE\n#include "runners/test_runner.h"\n'
  printf 'static inline char *lfs_tcases_strcpy(char *d, const char *s) {\n'
  printf '    return memcpy(d, s, strlen(s) + 1);\n}\n#define strcpy lfs_tcases_strcpy\n'
  sed -n "1,$((L - 9))p" "$T"
  tail -n +$((L + n + 1)) "$T"; } >"$S/lfs_tcases.h"
printf '#include "lfs.c"\n#include "lfs_tcases.h"\n' >"$S/lfs_runner.c"
SAFE_CMD="$SAFEC $SAFE_FLAGS -g -Os -std=c99 -I$ROOT -I$S"
safe_cc() { # src obj
  $SAFE_CMD -c "$1" -o "$2" 2>"$2.log" || { head -30 "$2.log"; bad "safe compile $1"; return 1; }
  grep -q 'warning:' "$2.log" && { grep 'warning:' "$2.log" | head; bad "safe compile $1 has warnings"; }
  return 0
}
safe_cc "$S/lfs_runner.c" "$S/lfs.t.o"
safe_cc lfs_util.c "$S/lfs_util.t.o"
# For the differential: logs off (they print source lines, which the port moves).
LOGS_OFF="-DLFS_NO_DEBUG -DLFS_NO_WARN -DLFS_NO_ERROR"
SAFE_CMD="$SAFE_CMD $LOGS_OFF" safe_cc lfs.c "$S/lfs.o"
SAFE_CMD="$SAFE_CMD $LOGS_OFF" safe_cc lfs_util.c "$S/lfs_util.o"
objs=$(ls "$B"/plain/tests/*.t.o "$B"/plain/bd/*.t.o "$B/plain/runners/test_runner.t.o")
$CC -g $objs "$S/lfs.t.o" "$S/lfs_util.t.o" -o "$S/test_runner" || bad "safec runner link"
# A normal compiler must accept the ported files.
for f in lfs.c lfs_util.c; do
  $CC -std=c99 -Wall -Wextra -pedantic -Werror -fsyntax-only -I. "$f" || bad "clang -Werror $f"
done
note "runners built: upstream, plain, safec"

# 3. Upstream's test suite on each runner.
for v in up plain safec; do
  r=$B/$v/runners/test_runner; [ $v = safec ] && r=$S/test_runner
  ./scripts/test.py "$r" -j"$J" >"$B/test-$v.log" 2>&1
  rc=$?
  res=$(grep '^done:' "$B/test-$v.log" | tail -1)
  if [ $rc -eq 0 ] && [ -n "$res" ]; then note "tests $v: $res"
  else grep -E 'failed|FAIL' "$B/test-$v.log" | head -10; bad "tests $v: ${res:-no result} (see $B/test-$v.log)"; fi
done

# 4. Image differential. Images come from test cases run by the upstream
#    runner (default geometry: 2048 blocks of 512 bytes).
D=$B/diff
mkdir -p "$D/img"
CASES="test_dirs_nested test_files_simple test_attrs_get_set test_entries_grow test_dirs_many_creation
  test_files_many test_interspersed_files test_truncate_simple test_dirs_many_rename test_seek_write
  test_superblocks_mount test_relocations_dangling_split_dir"
imgs=""
for c in $CASES; do
  [ -f "$D/img/$c.img" ] || "$B/up/runners/test_runner" "$c" -G default -d "$D/img/$c.img" >/dev/null 2>&1 ||
    bad "image $c"
  imgs="$imgs $D/img/$c.img"
done

DFLAGS="-g -O1 -w -std=gnu99 $LOGS_OFF"
$CC $DFLAGS -I"$B/upstream-src" safe-c-tests/image_diff.c "$B/upstream-src/lfs.c" "$B/upstream-src/lfs_util.c" -o "$D/diff-up" || bad "diff build up"
$CC $DFLAGS -I. safe-c-tests/image_diff.c lfs.c lfs_util.c -o "$D/diff-plain" || bad "diff build plain"
$CC $DFLAGS -I. safe-c-tests/image_diff.c "$S/lfs.o" "$S/lfs_util.o" -o "$D/diff-safec" || bad "diff build safec"
$CC $DFLAGS -fsanitize=address -I"$B/upstream-src" safe-c-tests/image_diff.c "$B/upstream-src/lfs.c" \
  "$B/upstream-src/lfs_util.c" -o "$D/diff-asan" || bad "diff build asan"
for v in up plain safec asan; do
  "$D/diff-$v" run "$SEED" "$NMUT" $imgs >"$D/out-$v.txt" 2>"$D/err-$v.txt" &
done
wait
grep -q 'ERROR: AddressSanitizer' "$D/err-asan.txt" && bad "ASan report on upstream (see $D/err-asan.txt)"
lines=$(wc -l <"$D/out-up.txt" | tr -d ' ')
for v in plain safec asan; do
  if cmp -s "$D/out-up.txt" "$D/out-$v.txt"; then
    note "differential up vs $v: $lines lines identical ($(tail -1 "$D/err-$v.txt"))"
  else
    first=$(diff "$D/out-up.txt" "$D/out-$v.txt" | grep '^[<>]' | head -4)
    bad "differential up vs $v differs: $first"
  fi
done
note "upstream: $(tail -1 "$D/err-up.txt")"

if [ $fail -eq 0 ]; then note "GATE PASS"; else note "GATE FAIL"; fi
exit $fail
