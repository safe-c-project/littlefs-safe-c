// Ask 06: a compound literal array whose element holds a pointer, passed
// for one call, is refused, even when the element type is a '_View' and the
// pointer is a string literal (NULL passes):
//
//   clang -fsafe-c -fsyntax-only 06-*.c
//   06-...c:25:43 (a) and 33:43 (c): error: stored: this is a borrow, not
//   an owner; move a field out with '_Take(...)', or pass on an '_Owned'
//   variable
//
// The array lives for the statement and every pointer in it outlives the
// call. littlefs builds every metadata commit this way (LFS_MKATTRS: about
// 40 lists of {tag, buffer} pairs, buffers pointing at locals, names, the
// file's cache and user attributes). overview.md lists "an array of borrowed
// pointers" as an idiom with no rule yet. The port makes the buffer
// '_Unchecked' and follows it only in the lfs_attr_* helpers, which type it
// by its tag.
#include <stdint.h>
#include <stddef.h>

struct _View mattr { uint32_t tag; const void *_Nullable buffer; };
struct md { uint32_t tail[2]; };
int commit(struct md *d, const struct mattr *__bidi_indexable attrs, int n);

int a(struct md *d) {
    return commit(d, (struct mattr[]){{1, d->tail}}, 1);
}

int b(struct md *d) {
    return commit(d, (struct mattr[]){{1, NULL}}, 1);
}

int c(struct md *d) {
    return commit(d, (struct mattr[]){{2, "littlefs"}}, 1);
}
