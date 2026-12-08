#!/bin/bash
# Bare-metal check: compiles the ported files for aarch64-none-elf with no
# libc (-ffreestanding -nostdlib) and littlefs's own switches that drop malloc,
# logging and assert, under -fsafe-c (ownership off), and prints the errors
# grouped by message. A plain (no -fsafe-c) compile of the same is the control.
# "all" is -fsafe-c with the ownership rules on.
# Usage: ./safe-c-baremetal.sh [files...]
set -u
cd "$(dirname "$0")"
CC=${SAFEC_CC:-$HOME/git/llvm-safe-c-fam/build.noindex/bin/clang}
BM="--target=aarch64-none-elf -ffreestanding -nostdlib -DLFS_NO_MALLOC -DLFS_NO_DEBUG
  -DLFS_NO_WARN -DLFS_NO_ERROR -DLFS_NO_ASSERT -std=c99 -I. -ferror-limit=0 ${EXTRA_FLAGS:-}"
# Freestanding has no string.h or inttypes.h, which lfs_util.h includes:
# stand-ins with plain (unannotated) declarations, as an embedded libc has.
[ "${NO_STUBS:-}" ] || BM="$BM -isystem safe-c-tests/baremetal"
O=${TMPDIR:-/tmp}/lfs-baremetal.o
for f in ${*:-lfs_util.c lfs.c}; do
  for mode in plain safec all; do
    flags=$BM
    [ $mode = safec ] && flags="$BM -fsafe-c -mllvm -safe-c-ownership=false"
    [ $mode = all ] && flags="$BM -fsafe-c"
    out=$("$CC" $flags -c "$f" -o "$O" 2>&1)
    rc=$?
    n=$(printf '%s\n' "$out" | grep -c ' error: ')
    printf '%s %s: rc=%d errors=%d\n' "$f" "$mode" "$rc" "$n"
    printf '%s\n' "$out" | grep -E ' (error|fatal error): ' | sed -e 's/.* error: //' -e "s/'[^']*'/X/g" |
      sort | uniq -c | sort -rn | head -${TOP:-8}
  done
done
