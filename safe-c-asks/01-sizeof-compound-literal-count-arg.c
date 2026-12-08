// Ask 01: sizeof of a compound literal array, as the count argument of a
// __counted_by parameter, is "an incomplete type".
//
//   clang -fsafe-c -mllvm -safe-c-ownership=false -fsyntax-only 01-*.c
//   01-sizeof-compound-literal-count-arg.c:26:19: error: invalid application
//     of 'sizeof' to an incomplete type 'struct mattr[]'
//
// Stock clang accepts it, and so does -fsafe-c for the same sizeof outside
// such a call (g). Same with __counted_by(n), with a pointer-free struct
// ({1, 0}) and with a non-nullable field. littlefs's LFS_MKATTRS is this
// pattern (dozens of calls); the port passes the attrs as __bidi_indexable
// instead.
#include <stddef.h>
#include <stdint.h>
struct mattr { uint32_t tag; const void *_Nullable buffer; };
#define MKATTRS(...) \
    (struct mattr[]){__VA_ARGS__}, \
    sizeof((struct mattr[]){__VA_ARGS__}) / sizeof(struct mattr)

static int commit(const struct mattr *__counted_by_or_null(n) attrs, int n) {
    return n > 0 ? (int)attrs[0].tag : 0;
}

int f(void) {
    uint32_t tail[2] = {1, 2};
    return commit(MKATTRS({1, tail}));
}

int g(void) {
    uint32_t tail[2] = {1, 2};
    size_t n = sizeof((struct mattr[]){{1, tail}});
    return (int)n;
}
