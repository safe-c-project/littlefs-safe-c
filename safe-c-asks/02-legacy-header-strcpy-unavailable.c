// Ask 02: a '#pragma clang safe_c legacy' header still gets the SDK's
// -fbounds-safety "unavailable" strcpy.
//
//   clang -fsafe-c -mllvm -safe-c-ownership=false -fsyntax-only 02-*.c
//   02-legacy-header-strcpy-unavailable.h:7:5: error: 'strcpy' is
//     unavailable: unavailable with -fbounds-safety. Use strlcpy instead.
//
// Legacy code is otherwise unchecked (raw pointers, casts), so a libc call
// it makes should compile as it does with stock clang. littlefs's test cases
// (the `in = "lfs.c"` ones, compiled in a legacy header after lfs.c) call
// strcpy 9 times; the gate maps strcpy to a memcpy in that header.
#include "02-legacy-header-strcpy-unavailable.h"

int main(void) {
    char buf[8];
    return legacy_fill(buf);
}
