// Ask 04: a '_Static' pointer to a struct whose own pointers are all
// '_Static' or function pointers is refused, as a field ("stores a borrow")
// and as a parameter or result ("points to nothing that owns memory").
//
//   clang -fsafe-c -fsyntax-only 04-*.c
//   04-...c:30:39: error: 'cfg' stores a borrow, which nothing can end when
//   its owner does; ...
//   04-...c:32:52: error: a '_Static' parameter points to nothing that owns
//   memory
//
// Nothing reachable from such a struct can be freed (the checker already
// knows this for a global: isShareable accepts '_Static' and function
// pointer fields, and canFree says "not '_Static' or '_Unchecked'"), but the
// '_Static' field and parameter rules use hasOwners, which counts any
// pointer. littlefs keeps its config this way on a microcontroller: lfs_t.cfg
// points at a static 'struct lfs_config' whose pointers (block device
// callbacks, context, read/prog/lookahead buffers) are functions and
// '_Static'. The port makes lfs_t.cfg '_Unchecked' and reads it through one
// trusted accessor, lfs_cfg(); with this, it would be '_Static' and the
// accessor, and the '_Unchecked' cfg parameters of the block-device layer,
// would go.
#include <stddef.h>

struct cfg {
    int (*read)(const struct cfg *c, unsigned block);
    void *_Static _Nullable context;
    unsigned block_size;
};

struct fs { const struct cfg *_Static cfg; unsigned n; };

int mount(struct fs *fs, const struct cfg *_Static cfg) {
    fs->cfg = cfg;
    return 0;
}
