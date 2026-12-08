// Ask 03: a 0-byte buffer (const void *__sized_by(n), n == 0) converted to a
// single 'const void *' traps at run time: "Pointer above bounds while
// casting".
//
//   clang -fsafe-c -mllvm -safe-c-ownership=false 03-*.c -o a && ./a
//   Bounds check failed: Pointer above bounds while casting   (exit 133)
//
// Stock clang: no trap. A __single 'void *' has no element size, so nothing
// is read through it at the conversion; littlefs keeps such pointers in its
// attribute lists next to a tag that gives the size (0 here), and
// lfs_setattr(lfs, path, type, "", 0) is a documented call (an empty
// attribute). Is the check meant for 'void'? The port passes NULL for a 0-byte
// buffer instead (lfs_commitattr).
#include <stddef.h>

struct mattr { unsigned tag; const void *_Nullable buffer; };

static __attribute__((noinline)) unsigned first(const struct mattr *m) {
    return m->tag;
}

static unsigned setattr(const void *__sized_by(size) buffer, size_t size) {
    struct mattr m = {(unsigned)size, buffer};
    return first(&m);
}

int main(void) {
    return (int)setattr("", 0);
}
