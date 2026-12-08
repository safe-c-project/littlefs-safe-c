# littlefs under Safe C

Branch `safe-c` of littlefs (upstream `6cb4e86`, "Merge pull request #1194",
2026-03-24) ports the filesystem core, `lfs.c` and `lfs_util.c`/`lfs_util.h`,
to Safe C (`-fsafe-c`). It is the first bare-metal port: littlefs runs on
microcontrollers with no OS and often no malloc, so the code also has to
compile `--target=aarch64-none-elf -ffreestanding -nostdlib`.

**Status (round 3, 2026-12-07):** `lfs.c`, `lfs_util.c` and `lfs_util.h`
compile under full `-fsafe-c` (ownership rules on) with 0 errors, on the
host and for bare metal. `./safe-c-gate.sh` passes: upstream's 11,766
unit-test permutations on upstream, plain and safec, and the image
differential identical in all four builds (3,612 inputs at nmut=300;
24,012 inputs and 2,271,390 lines at nmut=2000, no trap).
Ownership went from 27 errors (struct fields only; the checker reports body
errors once a file's declarations are clean, and 73 appeared then) to 0;
see "Ownership".

Round 1 (`lfs.c` 156 to 51 front errors, `lfs_util` to 0) is in the commits
before `c82a154`; round 2 (front to 0) up to `d20c66f`.

## Scope and rules

- Behavior-preserving: same results as upstream for every input (the gate
  checks it).
- Annotations are `LFS_*` macros defined in `lfs_util.h` (`LFS_COUNTED_BY`,
  `LFS_SIZED_BY`, `LFS_*_OR_NULL`, `LFS_NULLABLE`, `LFS_UNSAFE`, `LFS_SINGLE`,
  `LFS_BIDI`, `LFS_FORGE`), empty unless `__SAFE_C__` (and not C++). `lfs.h`
  repeats the empty forms for an `LFS_CONFIG` that replaces `lfs_util.h`.
  The ported files must build with Apple clang `-std=c99 -Wall -Wextra
  -pedantic -Werror` (the gate checks it).
- `__unsafe` only in small blocks inside one-line helper functions, each
  listed under "Trusted sites" with why it is safe.
- A checker false positive gets a minimal repro in `safe-c-asks/`.

## Design decisions

| Decision | Why |
|---|---|
| `struct lfs_config` callbacks take `void *LFS_SIZED_BY(size) buffer` (`read`) and `const void *LFS_SIZED_BY(size)` (`prog`) | the user's block device is told how many bytes it may touch; a Safe C block device is checked against it |
| `read_buffer`/`prog_buffer` are `LFS_SIZED_BY_OR_NULL(cache_size)`, `lookahead_buffer` `LFS_SIZED_BY_OR_NULL(lookahead_size)` | the "must be cache_size" comment in `lfs.h` becomes a checked contract for Safe C callers |
| `lfs_cache_t` and `lfs_t.lookahead` gain a `buffer_size` field; `buffer` is `LFS_COUNTED_BY_OR_NULL(buffer_size)` | `size` is the cached data, not the capacity; every cache access is checked against the real capacity. Costs 4 bytes per cache (3 in `lfs_t`, 1 per `lfs_file_t`): a struct layout change, the same for plain and Safe C builds |
| `struct lfs_attr.buffer` is `LFS_SIZED_BY(size)`; `lfs_file_config.attrs` is `LFS_COUNTED_BY_OR_NULL(attr_count)` | user attributes carry their sizes already |
| `lfs_dir_get()` takes `void *LFS_SIZED_BY(gtag & 0x3ff) buffer` | the tag's size field is the buffer size; every caller's `&struct` is checked against it without changing any call |
| internal `buffer`/`size` pairs (`lfs_bd_read`, `lfs_bd_prog`, `lfs_bd_cmp`, `lfs_dir_getslice`, `lfs_dir_getread`, `lfs_dir_commitprog`) are sized; functions that consume `size` keep a local copy | Safe C does not allow changing a count without its pointer |
| attribute lists (`const struct lfs_mattr *attrs, int attrcount`) are `__bidi_indexable`, never NULL (`lfs_noattrs` for none) | `__counted_by(attrcount)` hits a compiler false positive with `LFS_MKATTRS` (`safe-c-asks/01`); a wide pointer is checked on each `attrs[i]` the same way |
| `pcache` and `id` parameters that callers pass `NULL` are `LFS_NULLABLE`; `lfs->mlist` and `mlist.next` too | upstream passes NULL there |
| paths are walked as `struct lfs_path { const char *LFS_COUNTED_BY(len) s; len }` (a `_View`) by offset: `lfs_dir_find` takes the view and an in/out offset instead of `const char **path`; `lfs_path_span` replaces `strspn`/`strcspn` | `name += n` and `strspn` on a terminated pointer cannot be checked; one `strlen` per call, then every byte read is bounds checked. `LFS_STRVIEW` is `__null_terminated_to_indexable` |
| nullable public fields: `lfs_config.context`, `read_buffer`, `prog_buffer`, `lookahead_buffer`, `lfs_file_config.attrs`, `lfs_dir.next`, `lfs_file.next`; `lfs_cache_t.buffer` and the lookahead buffer | a non-null field that holds NULL traps when it is read (Safe C checks the load), and these are NULL in normal use |
| cache and lookahead buffers are read through `lfs_cache_buf()`/`lfs_lookahead_buf()`, `file->cfg->attrs[i]` through `lfs_file_attr()` | the field is nullable (NULL until allocated); the helper traps on NULL under Safe C, where upstream would dereference it, and is a plain read otherwise. Same `#ifdef __SAFE_C__` trap for `pdir` in `lfs_dir_relocatingcommit` and `cb` in `lfs_dir_fetchmatch`, which upstream only asserts |
| `NULL` pair to `lfs_fs_prepmove` is `LFS_COUNTED_BY_OR_NULL(2)`, read only when `id != 0x3ff && pair` | upstream passes NULL exactly when `id == 0x3ff` |
| a 0-byte user attribute (`lfs_setattr(..., "", 0)`, a 0-size `lfs_attr`) goes into the attribute list as NULL | no byte of it is read, and Safe C traps making a one-element pointer from a 0-byte one (`safe-c-asks/03`) |
| `lfs_file_read`/`write`, `lfs_getattr`/`setattr` buffers are `LFS_SIZED_BY(size)` (public API) | the caller's buffer is checked against the size it passes |
| empty attribute lists are `LFS_NOATTRS`, a compound literal | a `static const` array holding a pointer is global state to Safe C's ownership rules |
| `lfs_malloc`/`lfs_free` are `_Owned`; each cache (and the lookahead) has `buffer`, `_Unchecked`, which every access reads, and `alloc`, `_Owned`, set when littlefs allocated it and freed with `lfs_free(_Take(alloc))` | `buffer` is the user's static buffer or `alloc`; `lfs_file_flush`'s temporary `orig` file shares `lfs->rcache`'s buffer, so `buffer` cannot be an owner. `static_buffer` + owned `buffer` (tried first) fails on that copy. Set only by `lfs_cache_init`/`lfs_lookahead_init`. Costs one pointer per cache |
| `lfs_config.context`, `read_buffer`, `prog_buffer`, `lookahead_buffer`, `lfs_file_config.buffer` and `lfs_attr.buffer` are `_Static` | the embedded use: a static config with static buffers. A Safe C caller's buffers are checked at the assignment |
| `lfs_t.cfg`, `lfs_file_t.cfg` and `lfs_file_config.attrs` are `_Unchecked`, read through `lfs_cfg()`, `lfs_fcfg()`, `lfs_file_attr()` | the decision was `_Static`, which Safe C refuses for a pointer to a struct that holds pointers, even when they are all `_Static` and functions (`safe-c-asks/04`). The public functions take the config as before |
| open list (`lfs->mlist`, `next` in `lfs_mlist`, `lfs_dir`, `lfs_file`) is `_Unchecked`; walked with `lfs_mlist_at`/`lfs_file_at`, whose result borrows from a local `struct lfs_anchor` | `_View` cannot be used: `lfs_t` and open files live in user memory (often globals), not in locals. An index list would need a table in `lfs_t`. The anchor keeps every entry borrow inside the walking function, and keeps it apart from `lfs` (so `lfs_file_flush(lfs, f)` is not one owner passed twice) |
| `lfs_dir_traverse`'s stack holds no pointers: the dir is the one passed in or (a flag) the move source, attrs an index, the callback a `filtering` flag, the buffer a kind (`LFS_TRAVERSE_DISK`/`ATTR`/`NONE`) | at most one move source is live (a move is followed only at a level that is neither a filter nor a move), the filter's data is always `stack[sp-1].tag`, and the other callback and data are always the ones passed in |
| attribute list buffers (`lfs_mattr.buffer`) and the tag callbacks' `buffer` are `_Unchecked`, followed only by `lfs_attr_disk`/`mdir`/`user`/`bytes` | Safe C has no rule for a compound literal array of borrows (`safe-c-asks/06`), which is every `LFS_MKATTRS`; the helpers already typed the buffer by its tag |
| `lfs_dir_fetchmatch` takes `const struct lfs_dir_find_match *` (a `_View`: name and size) or `const struct lfs_fs_parent_match *` (a pair) instead of a callback and `void *data`; tag callbacks of `lfs_dir_traverse` get `lfs` as a parameter | the two fetch callbacks were the only ones, and a view cannot pass through `void *`. With `lfs` a parameter, `lfs_dir_commit_commit`'s data is the `struct lfs_commit` itself (no pointers) |
| the 13 functions that take a cache with `lfs` (`lfs_bd_*`, `lfs_cache_drop`/`zero`, `lfs_dir_getread`, `lfs_ctz_find`/`extend`/`traverse`, `lfs_file_flushedread`) take `lfs` `_Unchecked` and borrow it on their first line | `f(lfs, &lfs->rcache)` is two arguments reaching one owner that the call may change (`safe-c-asks/05`); about 90 call sites. Rust refuses it too; the fix there is a split borrow, which Safe C cannot state. Safe because a cache's buffer and alloc change only in init and deinit/close |
| `lfs->root`, `lfs->gdisk.pair` passed to `lfs_dir_fetch` with `lfs` go as a copy (`LFS_PAIR_COPY`); `&lfs->gstate`/`gdelta` to `lfs_dir_getgstate` through a local copy written back | same rule; the callees do not touch the original, so the copy is exact |

## How the counts are taken

```
./safe-c-count.sh [-v|-g] [files...]     # per file: front, all, warn, hdr
```

`front` is `-fsafe-c -fsyntax-only -ferror-limit=0 -w -std=c99 -I. -mllvm
-safe-c-ownership=false` (bounds, null, types, casts); `all` drops the
ownership flag (ownership errors appear only in a file whose front-end errors
are gone, so `all == front` while `front > 0`). `-g` groups front errors by
message. Compiler: `~/git/llvm-safe-c-fam/build.noindex/bin/clang`
(`SAFEC_CC` overrides).

## Gates

| Gate | Command | What it checks |
|---|---|---|
| Error count | `./safe-c-count.sh` | front 0 for every ported file |
| Everything else | `./safe-c-gate.sh [nmut=300] [seed=1]` | prints `GATE PASS` |
| Bare metal | `./safe-c-baremetal.sh` | report only: aarch64-none-elf freestanding compile, plain and Safe C |

`safe-c-gate.sh` builds (Apple clang, `NO_COV=1`, upstream's Makefile and
flags) four variants:

| Variant | What |
|---|---|
| upstream | git worktree of `6cb4e86` (`safe-c-build/upstream-src`) |
| plain | this branch; its build log must have no warnings |
| safec | this branch, `lfs.c` and `lfs_util.c` compiled with `-fsafe-c -mllvm -safe-c-ownership=false -Wno-unused-unsafe` (with ownership off, an `__unsafe` function needed only for it looks unneeded), the runner, block devices and test suites plain |
| asan | upstream with `-fsanitize=address` (differential only) |

1. **Unit tests**: `scripts/test.py` (needs the `toml` module; the gate makes a
   venv in `safe-c-build/venv`) runs all 20 suites in `tests/*.toml`
   (196 cases, 11,766 permutations with power-loss scenarios) on upstream,
   plain and safec. Tests marked `in = "lfs.c"` are appended to `lfs.c` by
   `test.py`; for safec they are cut out of the generated `lfs.t.c` into
   `safe-c-build/safec/lfs_tcases.h`, a `#pragma clang safe_c legacy` header
   included after `lfs.c`, so only littlefs itself is checked.
2. **Image differential**: `safe-c-tests/image_diff.c`. Images are written by
   12 test cases run by the upstream runner (`-G default -d`: 2048 blocks of
   512 bytes). `run <seed> <nmut>` mounts each image and `nmut` mutants of it
   (seeded): random bytes in a used block; a byte replaced, a bit flipped or a
   32-bit field nudged inside a valid metadata commit and the commit's CRC
   recomputed (so littlefs believes it); a bit flip anywhere (CTZ pointers,
   inline data); a block's tail erased; one block copied over another. Per
   input, in a forked child: mount, `fs_size`, `fs_stat`, `fs_traverse`, a
   recursive listing (depth 4, 300 entries) reading every file (hash, seek,
   attribute), then `mkdir`, create/write/sync/close, `rename`, `setattr`,
   append/truncate/remove of the first root entry, `fs_gc`,
   `fs_mkconsistent`, unmount, remount and list again, and a hash of the
   disk. Block device ops past 200,000 fail (`LFS_ERR_IO`) so a cyclic image
   ends the same way in every build. A child killed by a signal prints it.
   littlefs's own log lines are off (`LFS_NO_DEBUG/WARN/ERROR`): they print
   source lines, which the port moves. plain, safec and asan must print
   upstream's lines exactly, and asan must print no ASan report.

Gate audit (once, 2026-12-07, before any port edit, with the safec variant
compiled without `-fsafe-c` since upstream `lfs.c` does not compile under it):
an off-by-one planted in `lfs_bd_read()` (`rcache->size - (off-rcache->off)
+ 1`) fails the gate: plain and safec unit tests (`test_alloc_parallel`:
`"baco\x01"` for `"bacon"`) and both differentials; reverted.

Redone in round 2 with `lfs.c` under Safe C: the same plant fails the plain
unit tests (`test_alloc_parallel`, assert -2) and the plain differential
(wrong listings, no crash), while the safec build traps ("Bounds check
failed") in its first unit test and in 3,583 of 3,612 differential inputs.
Reverted.

The test runner's five configs (`runners/test_runner.c`, one per run mode)
and their block devices are `static` since round 3, as lfs.h now asks of a
Safe C caller (`_Static` context and buffers); assigned on each run, so
behavior is the same. `image_diff.c`'s config was already a `static const`.

The safec column also needs the test cases' own code to compile: their 9
`strcpy` calls are mapped to a `memcpy` of the same bytes in the generated
legacy header (`safe-c-asks/02`), and `test_evil_invalid_file_pointer`
reads at most `sizeof(buffer)` (it passed a 1,024-byte buffer as 100,000
bytes, which the safec build caught at the call; the read fails with
`LFS_ERR_CORRUPT` before writing either way).

## Status

| File | front before | front | all | `__unsafe` blocks |
|---|---|---|---|---|
| `lfs_util.c` + `lfs_util.h` | 2 (1 in `lfs_util.h`) | 0 | 0 | 2 (`lfs_util.h`) |
| `lfs.c` | 156 (51 after round 1) | 0 | 0 (27 before round 3) | 36 after round 3 (12 after round 2) |

Baseline (upstream), front errors by kind, `lfs.c` + `lfs_util.c`:

| Errors | Kind |
|---|---|
| 25 | array subscript on a single pointer (cache, lookahead, attrs buffers) |
| 21 | NULL passed to a non-null parameter (`pcache`, `id`, `attrs`, `data`) |
| 38 | conversion that "can treat memory as the wrong type" (void * callback data, `lfs_mlist` to `lfs_dir_t`/`lfs_file_t`) |
| 18 | single `void *` to an indexable pointer (byte buffers) |
| 9 | string arithmetic on `__terminated_by` paths (`name += n`, `path[i]`: 6) and indexable to `__terminated_by` (3) |
| 9 | `__terminated_by` to sized conversion needing a linear search (names as attr buffers) |
| 10 | casts that make a larger pointee from `lfs_mlist` (traps) |
| 6 | NULL or a single pointer passed to `const lfs_block_t pair[2]` |
| 5 | pointer-holding struct passed as `void *` (`lfs_t`, commit/match structs) |
| 3 | `strcpy` unavailable |
| 3 | address of a local stored through a pointer (`cwd`, `dir`, `prevdir` in `lfs->mlist`) |
| 11 | other (nullable return or dereference, nullable to non-null member, const removal, single-pointer arithmetic) |

Globals: none. `-fsafe-c` reports no mutable global in `lfs.c` or
`lfs_util.c`; the only static data is `lfs_crc`'s `static const` table and
the port's `static const lfs_noattrs`.

## Ownership

Round 3 brought `all` to 0. Before it, 27 errors, all in struct fields: the
checker reports a function body's ownership errors only once the file's
declarations are clean, and then 73 appeared (and it reports one per
function, so fixing one can show the next). Where each group went:

| Errors | Group | Done |
|---|---|---|
| 2 | `lfs_malloc` result, `lfs_free` argument | `_Owned` both; `lfs_free` under `LFS_NO_MALLOC` lets it go with `(void)_Take(p)` |
| 15 | public structs store borrows (config, buffers, cache, open list, `cfg`) | config buffers and attribute buffers `_Static`; cache `buffer` `_Unchecked` + `alloc` `_Owned`; `cfg` fields, `attrs` and the open list `_Unchecked` (see Design decisions; `_Static` cfg is ask 04) |
| 5 | callback data structs (`lfs_dir_find_match`, `lfs_dir_commit_commit`, `lfs_fs_parent_match`) | typed fetch matches, `lfs` passed to tag callbacks; `find_match` is a `_View` |
| 5 | `struct lfs_dir_traverse` and `lfs_mattr.buffer` | index-based traverse stack; `lfs_mattr.buffer` `_Unchecked` (ask 06) |
| 23 (body) | casts in the trusted helpers ("cast in a small function marked `__unsafe`") | the helpers are `__unsafe` functions; an `__unsafe` block is not enough for an ownership cast |
| 13 (body) | `_Unchecked` open list followed | `lfs_mlist_at`/`lfs_file_at` with an anchor |
| 2 + 1 (body) | an `_Owned` field given a value in uninitialized memory; `orig` copying the read cache | `lfs_cache_init`/`lfs_lookahead_init`; `orig` copies the cache's fields, not its `alloc`, and lets its empty `alloc` go at each exit |
| 30+ (body) | two arguments reach one owner (`lfs` with `&lfs->rcache`, `lfs->root`, `&lfs->gdelta`, `lfs` as callback data) | `_Unchecked` `lfs` in the 13 cache functions (ask 05), `LFS_PAIR_COPY`, gstate copies, `lfs_at` in `lfs_fs_traverse_` |
| 4 (body) | compound-literal attribute lists store borrows | the `_Unchecked` attribute buffer |

Upstream behavior change, on corrupt input only: a `LFS_FROM_MOVE` or
`LFS_FROM_USERATTRS` tag read from disk now makes `lfs_dir_traverse` return
`LFS_ERR_CORRUPT` exactly where upstream would read past an object (see
Upstream findings). The traverse stack needed it: a move source is found by
its attribute index, which a disk tag does not have.

## Trusted sites

| Site | Blocks | Why it is safe |
|---|---|---|
| `lfs_cbytes()`, `lfs_bytes()` (`lfs_util.h`) | 2 | `void *` as bytes, keeping the bounds: bytes hold no pointers and need no alignment, and Safe C already refuses passing a pointer-holding struct as `void *` |
| `lfs_cfg()`, `lfs_fcfg()` (`lfs.c:36-42`) | 2 | follow `lfs->cfg`/`file->cfg` (`_Unchecked`): the config given to mount or open, which lfs.h requires to outlive it (ask 04) |
| `lfs_malloc_bytes()` (`lfs.c:45`, function) | 1 | `lfs_malloc`'s owned `void *` (sized or NULL) as owned bytes |
| `lfs_file_cfg_buffer()`, `lfs_static_bytes()` (`lfs.c:56`, `65`) | 2 | the file buffer has no size field (lfs.h requires `cache_size`); a config buffer as bytes, as `lfs_bytes`, staying `_Static` |
| `lfs_cache_buf()`, `lfs_lookahead_buf()` (`lfs.c:90`, `94`) | 2 | follow a cache's `_Unchecked` buffer: the static config buffer or `alloc`, alive until deinit or close |
| `lfs_cache_init()`, `lfs_lookahead_init()` (`lfs.c:103`, `117`, functions) | 2 | the only places `buffer` and `alloc` are set; the struct is being initialized, so its old `alloc` is garbage, not an owner |
| `lfs_file_attr()` (`lfs.c:143`) | 1 | follows the file config's `_Unchecked` `attrs`, valid while the file is open |
| `ulfs` to `lfs` in the 12 cache functions that use it (`lfs.c:162`, `173`, `260`, `288`, `311`, `348`, `368`, `1122`, `3346`, `3383`, `3484`, `3985`) | 12 | see Design decisions: no call between init and deinit frees or replaces a cache's buffer, so `lfs` and its own cache cannot dangle (ask 05) |
| `lfs_file_userattrs()` (`lfs.c:573`, function) | 1 | the file's `lfs_attr` list as an `LFS_FROM_USERATTRS` buffer |
| `lfs_attr_disk()`, `lfs_attr_mdir()`, `lfs_attr_user()` (functions), `lfs_attr_bytes()` (`lfs.c:590-619`) | 4 | the `_Unchecked` buffer of a traversed attribute is typed by its tag: an `lfs_diskoff` from disk, the source `lfs_mdir_t` for `LFS_FROM_MOVE` (only from an attribute list: `lfs_dir_traverse` checks), `lfs_attr`s for `LFS_FROM_USERATTRS`, else `lfs_tag_size(tag)` bytes. Results are `_Static`: the pointee outlives the commit or fetch, and each caller uses it before returning |
| `LFS_CB_DATA`/`LFS_CB_FROM_DATA` (`lfs.c:627-633`; `lfs_size_t`, `lfs_t`, `struct lfs_commit`) | 2 (macro) | callback `void *data`, both ways: each pair is used only by the callbacks that take that type and the calls that hand them one |
| `lfs_dir_mlist()`, `lfs_file_mlist()`, `lfs_mlist_dir()`, `lfs_mlist_file()` (`lfs.c:644-659`, functions) | 4 | `lfs_dir_t` and `lfs_file_t` start with `lfs_mlist`'s fields in order (C's common initial sequence); dir- or file-only fields are read only after `type` is checked |
| `lfs_mlist_at()`, `lfs_at()`, `lfs_file_at()` (`lfs.c:676-690`) | 3 | follow an `_Unchecked` open-list link (or `lfs` in `lfs_fs_traverse_`, which hands `lfs` to `lfs_alloc_lookahead` as data): an entry is on the list from open until close (lfs.h), or for the one call of mkdir, remove or rename; the result borrows from a local anchor, so it cannot outlive the walk |

38 sites in all (`grep -n LFS_UNSAFE lfs.c lfs_util.h`), 11 of them `__unsafe` functions, the rest one-line blocks.

## Upstream findings

- **Assert reachable from a corrupted image** (not a memory error: no ASan
  report). `lfs_rename_()` asserts `prevtag != LFS_ERR_NOENT &&
  lfs_tag_type3(prevtag) == LFS_TYPE_DIR` (upstream `lfs.c:4092`); a mutated
  image reaches it, so with asserts on a corrupt flash aborts the device, and
  with `LFS_NO_ASSERT` the rename goes on with a missing or non-directory
  entry. Reproducer: the asan build of the differential,
  `image_diff run 2 2000 <the 12 gate images, in the gate's order>`, input
  17898 (`sig=6`). 1 of 72,036 inputs (seeds 2-4, 2,000 mutants per image);
  none in the gate's default run (seed 1, 300 per image). Not reduced yet.
- No ASan report in 72,036 mutated-image runs of upstream.
- **Pair read across struct fields** (found by the safec unit tests, round
  2). `lfs_fs_traverse_()` reads a dirstruct's block pair, stored in a
  `struct lfs_ctz` local, as `(&ctz.head)[i]` for `i` 0 and 1: index 1 is
  past `head`, landing on `size`. Not a bug in practice (the two
  `uint32_t` fields are adjacent, and ASan does not see inside an object),
  but out of bounds for `head`; the port reads `ctz.head` and `ctz.size`.
  Reached by `test_alloc_parallel` and any traversal with orphans included.
- **Test buffer overflow at the API** (round 2).
  `test_evil_invalid_file_pointer` (SIZE=100000) passes a 1,024-byte buffer
  to `lfs_file_read` as 100,000 bytes. The read fails with
  `LFS_ERR_CORRUPT` before writing, so nothing overflows; with the sized
  `lfs_file_read` the safec build traps at the call. Fixed in the test.
- No trap and no difference in the safec build on 24,012 mutated-image
  inputs (seed 1, nmut=2000) or the gate's 3,612.

- **Pseudo-tags read from disk** are rejected with `LFS_ERR_CORRUPT` in the port. Found independently while porting: making each traversal buffer carry its kind for the checker showed that a corrupt disk tag can be `LFS_FROM_MOVE` or `LFS_FROM_USERATTRS`, which upstream handles as in-memory tags. The same root cause is upstream issue [#1213](https://github.com/littlefs-project/littlefs/issues/1213) (found through `lfs_migrate`); [our note there](https://github.com/littlefs-project/littlefs/issues/1213#issuecomment-7511477127) adds the compaction path.

## Asks

| Ask | What |
|---|---|
| `safe-c-asks/01-sizeof-compound-literal-count-arg.c` | `sizeof((T[]){...}) / sizeof(T)` as the count argument of a call whose parameter is `__counted_by(n)`/`__counted_by_or_null(n)`, with the same compound literal as the pointer argument, is rejected: "invalid application of 'sizeof' to an incomplete type 'T[]'". Stock clang accepts it, and the same `sizeof` outside such a call is accepted. littlefs's `LFS_MKATTRS` is this pattern; worked around with `__bidi_indexable` |
| `safe-c-asks/02-legacy-header-strcpy-unavailable.c` (+ `.h`) | a `#pragma clang safe_c legacy` header still gets the SDK's `-fbounds-safety` "'strcpy' is unavailable"; stock clang compiles it. littlefs's test cases call `strcpy` 9 times; the gate maps it to `memcpy` in the generated header |
| `safe-c-asks/03-zero-size-to-single-void.c` | a `const void *__sized_by(0)` converted to a single `const void *` traps at run time ("Pointer above bounds while casting"); nothing is read through a `void *`. `lfs_setattr(..., "", 0)` hits it; the port passes NULL for a 0-byte attribute |
| `safe-c-asks/04-static-pointer-to-struct-of-statics.c` | a `_Static` pointer to a struct whose pointers are all `_Static` or functions is refused as a field and as a parameter ("points to nothing that owns memory"); nothing reachable from it can be freed. littlefs's `lfs_t.cfg`; the port uses `_Unchecked` and `lfs_cfg()` |
| `safe-c-asks/05-struct-with-its-own-field.c` | `f(fs, &fs->rcache)` with `const struct fs *` is two arguments reaching one owner; a question (Rust refuses it too): a split borrow, or `canFree` in the "may change" test. Also: a borrow of an `_Unchecked` parameter made in `__unsafe` counts as static data. The port: `_Unchecked` `lfs` in 13 functions |
| `safe-c-asks/06-compound-literal-array-of-borrows.c` | a compound literal array whose element holds a pointer (even a `_View`, even a string literal) is refused; every `LFS_MKATTRS`. The port: `_Unchecked` attribute buffers |

## Bare metal

`./safe-c-baremetal.sh` (aarch64-none-elf, `-ffreestanding -nostdlib
-DLFS_NO_MALLOC -DLFS_NO_DEBUG -DLFS_NO_WARN -DLFS_NO_ERROR -DLFS_NO_ASSERT`):

- Without a libc both files stop at `lfs_util.h`'s `#include <string.h>`
  (then `<inttypes.h>`): freestanding C has neither, and `lfs_util.h`
  includes them unconditionally. `NO_STUBS=1` shows it.
- With stand-ins in `safe-c-tests/baremetal/` (plain, unannotated
  declarations, as newlib or picolibc give): both files compile under
  `-fsafe-c` with 0 errors (round 1: `lfs.c` 94); the plain compile of both
  is clean.
- Round 3: `safe-c-baremetal.sh` also compiles with the ownership rules on
  (`all`): 0 errors for both files.
- What differed from the host in round 2: 4 "passing nullable pointer to
  nonnull parameter" errors seen only here, for `NULL` passed as
  `lfs_dir_fetchmatch`'s `cb` and `lfs_dir_relocatingcommit`'s `pdir`; both
  parameters are now `LFS_NULLABLE` (with the Safe C trap where upstream
  asserts). The host build did not report them. No global is reported.

## Commits

See `git log 6cb4e86..safe-c`.
