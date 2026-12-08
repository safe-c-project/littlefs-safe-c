#!/bin/bash
# Safe C error count for the files being ported.
# Usage: ./safe-c-count.sh [-v|-g] [files...]
#   -v prints each front error line; -g groups front errors by message.
# "front" is -mllvm -safe-c-ownership=false (bounds, null, types, casts,
# unions); "all" is plain -fsafe-c, which adds the ownership rules (they
# appear only in a file whose front-end errors are gone). "warn" counts
# warnings under the front-end rules without -w (-Wbounds-safety-single-to-count
# is a trap at run time). -Wno-unused-unsafe: with ownership off, an __unsafe
# function needed only for ownership looks unneeded. Errors in headers count once per .c file; "hdr" is
# how many front errors are in headers.
set -u
cd "$(dirname "$0")"
CC=${SAFEC_CC:-$HOME/git/llvm-safe-c-fam/build.noindex/bin/clang}
export SDKROOT=${SDKROOT:-$(xcrun --show-sdk-path)}
mode=
case "${1:-}" in -v|-g) mode=$1; shift ;; esac
FILES=${*:-lfs_util.c lfs.c}
FLAGS="-fsafe-c -fsyntax-only -ferror-limit=0 -w -std=c99 -I. ${EXTRA_FLAGS:-}"
tf=0; ta=0; tw=0; th=0
printf '%6s %6s %6s %6s\n' front all warn hdr
for f in $FILES; do
  out=$("$CC" $FLAGS -mllvm -safe-c-ownership=false "$f" 2>&1 | grep ' error: ')
  nf=$(printf '%s' "$out" | grep -c ' error: ')
  nh=$(printf '%s' "$out" | grep ' error: ' | grep -c -v "^$f:")
  [ "$mode" = -v ] && printf '%s\n' "$out"
  [ "$mode" = -g ] && printf '%s\n' "$out" | sed -e 's/.* error: //' -e "s/'[^']*'/X/g" | sort | uniq -c | sort -rn
  na=$("$CC" $FLAGS "$f" 2>&1 | grep -c ' error: ')
  nw=$("$CC" ${FLAGS/ -w / } -mllvm -safe-c-ownership=false -Wno-unused-unsafe "$f" 2>&1 | grep -c ' warning: ')
  printf '%6d %6d %6d %6d %s\n' "$nf" "$na" "$nw" "$nh" "$f"
  tf=$((tf + nf)); ta=$((ta + na)); tw=$((tw + nw)); th=$((th + nh))
done
printf '%6d %6d %6d %6d total\n' "$tf" "$ta" "$tw" "$th"
