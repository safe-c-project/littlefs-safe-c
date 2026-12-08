// Ask 05: a struct passed together with one of its own fields is refused
// when the callee may change the field and the field's type holds any
// pointer, even if the struct parameter is 'const':
//
//   clang -fsafe-c -fsyntax-only 05-*.c
//   05-...c:39:12: error: two arguments of 'bd_read' reach the same owner and
//   it may change one; make that parameter 'const', or pass a copy
//
// Rust refuses this too (&fs and &mut fs.rcache), so this is a question, not
// a bug report. In C it is everywhere: littlefs passes lfs with &lfs->rcache
// or &lfs->pcache at about 90 call sites, to functions that read only the
// config and block count through lfs. Two things would cover it:
// - the "may change" test uses ownersIn, which counts every pointer; with
//   canFree's rule (not '_Static' or '_Unchecked') a cache whose bytes are
//   '_Unchecked' would not count. (littlefs's cache also has an '_Owned'
//   alloc, so this alone is not enough.)
// - a way for a function to say which fields it reads through a parameter
//   (a split borrow), so 'const struct fs *' plus 'struct cache *' to a
//   different field is accepted.
// The port takes lfs '_Unchecked' in the 13 cache-taking functions and
// borrows it on the first line (an '__unsafe' block each).
//
// Also: a borrow made from an '_Unchecked' parameter in an '__unsafe' block
// is treated as static data, so passing '&lfs->rcache' from it is refused
// ("static data is passed to X, which may change it"); the port borrows lfs
// through a helper whose result borrows from a local instead
// (lfs_fs_traverse_).
#include <stdint.h>

struct cache { uint32_t block; uint8_t *_Owned _Nullable alloc; };
struct fs { uint32_t block_size; struct cache rcache; };

static int bd_read(const struct fs *fs, struct cache *rcache) {
    rcache->block = fs->block_size;
    return 0;
}

int read_block(struct fs *fs) {
    return bd_read(fs, &fs->rcache);
}
