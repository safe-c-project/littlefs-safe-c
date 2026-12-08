// Differential driver for the Safe C port: mounts littlefs images (written by
// the test suite) and seeded mutants of them, runs a fixed sequence of reads,
// directory listings and writes, and prints one line per step. Every build
// (upstream, plain, safec, asan) must print the same lines.
//
//   image_diff run <seed> <nmut> <image>...   (each image: 2048 blocks of 512)
//
// Each input runs in a forked child, so an assert, trap or crash in one input
// prints "sig=N" for it and the run goes on. Plain C on purpose: it is the
// harness, compiled without -fsafe-c.
#include "lfs.h"
#include "lfs_util.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define BS 512
#define BC 2048
#define IMG (BS * BC)
// Reads and progs allowed per input: a corrupted image can make littlefs walk
// a cycle; past the budget every device op fails, the same in every build.
#define OP_BUDGET 200000

static uint8_t *disk;
static long ops;

static uint64_t rng;
static uint32_t rnd(void) {
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}

static uint32_t fnv(uint32_t h, const void *p, size_t n) {
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}

static int bd_check(const struct lfs_config *c, lfs_block_t b, lfs_off_t off, lfs_size_t n) {
    (void)c;
    if (b >= BC || off > BS || n > BS - off) {
        printf(" bdoob(%u,%u,%u)", (unsigned)b, (unsigned)off, (unsigned)n);
        return LFS_ERR_IO;
    }
    if (++ops > OP_BUDGET) return LFS_ERR_IO;
    return 0;
}
static int bd_read(const struct lfs_config *c, lfs_block_t b, lfs_off_t off, void *buf, lfs_size_t n) {
    int e = bd_check(c, b, off, n);
    if (!e) memcpy(buf, disk + (size_t)b * BS + off, n);
    return e;
}
static int bd_prog(const struct lfs_config *c, lfs_block_t b, lfs_off_t off, const void *buf, lfs_size_t n) {
    int e = bd_check(c, b, off, n);
    if (!e) memcpy(disk + (size_t)b * BS + off, buf, n);
    return e;
}
static int bd_erase(const struct lfs_config *c, lfs_block_t b) {
    int e = bd_check(c, b, 0, BS);
    if (!e) memset(disk + (size_t)b * BS, 0xff, BS);
    return e;
}
static int bd_sync(const struct lfs_config *c) { (void)c; return 0; }

static const struct lfs_config cfg = {
    .read = bd_read, .prog = bd_prog, .erase = bd_erase, .sync = bd_sync,
    .read_size = 16, .prog_size = 16, .block_size = BS, .block_count = BC,
    .block_cycles = -1, .cache_size = 64, .lookahead_size = 16,
};

static int trav_cb(void *data, lfs_block_t b) {
    uint32_t *st = data;
    st[0]++;
    st[1] = fnv(st[1], &b, sizeof(b));
    return st[0] > 100000 ? 1 : 0;
}

static int entries;

// Lists a directory, reads every file, recurses into subdirectories.
static void walk(lfs_t *lfs, const char *path, int depth, int in) {
    lfs_dir_t dir;
    int rc = lfs_dir_open(lfs, &dir, path);
    printf("%d dir %s open=%d", in, path, rc);
    if (rc < 0) { printf("\n"); return; }
    printf("\n");
    struct lfs_info info;
    char sub[8][LFS_NAME_MAX + 64];
    int nsub = 0;
    while (entries < 300) {
        rc = lfs_dir_read(lfs, &dir, &info);
        if (rc <= 0) break;
        entries++;
        printf("%d  e type=%d size=%u name=%08x len=%zu", in, info.type, (unsigned)info.size,
               fnv(2166136261u, info.name, strlen(info.name)), strlen(info.name));
        if (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0) { printf("\n"); continue; }
        char p[LFS_NAME_MAX + 64];
        snprintf(p, sizeof(p), "%s/%s", strcmp(path, "/") ? path : "", info.name);
        if (info.type == LFS_TYPE_REG) {
            lfs_file_t f;
            int o = lfs_file_open(lfs, &f, p, LFS_O_RDONLY);
            printf(" fopen=%d", o);
            if (o == 0) {
                uint8_t buf[100];
                uint32_t h = 2166136261u;
                long tot = 0;
                int r;
                while (tot < 65536 && (r = lfs_file_read(lfs, &f, buf, sizeof(buf))) > 0) {
                    h = fnv(h, buf, (size_t)r);
                    tot += r;
                }
                printf(" read=%ld/%d h=%08x", tot, r, h);
                printf(" fsize=%d", (int)lfs_file_size(lfs, &f));
                int s = (int)lfs_file_seek(lfs, &f, info.size / 2, LFS_SEEK_SET);
                r = lfs_file_read(lfs, &f, buf, 10);
                printf(" seek=%d r=%d h=%08x", s, r, r > 0 ? fnv(0, buf, (size_t)r) : 0);
                printf(" close=%d", lfs_file_close(lfs, &f));
            }
            uint8_t a[16];
            int g = (int)lfs_getattr(lfs, p, 'A', a, sizeof(a));
            printf(" attr=%d h=%08x", g, g > 0 ? fnv(0, a, (size_t)g) : 0);
        } else if (info.type == LFS_TYPE_DIR && depth < 4 && nsub < 8) {
            strcpy(sub[nsub++], p);
        }
        printf("\n");
    }
    printf("%d dir end=%d close=%d\n", in, rc, lfs_dir_close(lfs, &dir));
    for (int i = 0; i < nsub; i++) walk(lfs, sub[i], depth + 1, in);
}

static void run_one(int in) {
    lfs_t lfs;
    ops = 0;
    entries = 0;
    int rc = lfs_mount(&lfs, &cfg);
    printf("%d mount=%d\n", in, rc);
    if (rc < 0) return;
    printf("%d size=%d", in, (int)lfs_fs_size(&lfs));
    struct lfs_fsinfo fi;
    rc = lfs_fs_stat(&lfs, &fi);
    printf(" stat=%d", rc);
    if (rc == 0)
        printf(" v=%x bc=%u nm=%u fm=%u am=%u", (unsigned)fi.disk_version, (unsigned)fi.block_count,
               (unsigned)fi.name_max, (unsigned)fi.file_max, (unsigned)fi.attr_max);
    uint32_t st[2] = {0, 2166136261u};
    rc = lfs_fs_traverse(&lfs, trav_cb, st);
    printf(" trav=%d n=%u h=%08x\n", rc, st[0], st[1]);
    walk(&lfs, "/", 0, in);

    // Writes.
    printf("%d mkdir=%d", in, lfs_mkdir(&lfs, "/zz"));
    lfs_file_t f;
    rc = lfs_file_open(&lfs, &f, "/zz/f", LFS_O_WRONLY | LFS_O_CREAT);
    printf(" open=%d", rc);
    if (rc == 0) {
        uint8_t buf[300];
        for (int i = 0; i < 300; i++) buf[i] = (uint8_t)(i * 7 + in);
        printf(" w=%d", (int)lfs_file_write(&lfs, &f, buf, sizeof(buf)));
        printf(" sync=%d", lfs_file_sync(&lfs, &f));
        printf(" w=%d", (int)lfs_file_write(&lfs, &f, buf, 50));
        printf(" close=%d", lfs_file_close(&lfs, &f));
    }
    printf(" rename=%d", lfs_rename(&lfs, "/zz/f", "/zz/g"));
    printf(" setattr=%d", lfs_setattr(&lfs, "/", 'A', "root", 4));
    // The first root entry: append, truncate, then remove it.
    lfs_dir_t d;
    char name[LFS_NAME_MAX + 2] = "";
    if (lfs_dir_open(&lfs, &d, "/") == 0) {
        struct lfs_info info;
        while (lfs_dir_read(&lfs, &d, &info) > 0) {
            if (strcmp(info.name, ".") && strcmp(info.name, "..") && strcmp(info.name, "zz")) {
                snprintf(name, sizeof(name), "/%s", info.name);
                break;
            }
        }
        lfs_dir_close(&lfs, &d);
    }
    if (name[0]) {
        rc = lfs_file_open(&lfs, &f, name, LFS_O_RDWR);
        printf(" open2=%d", rc);
        if (rc == 0) {
            printf(" seek=%d", (int)lfs_file_seek(&lfs, &f, 0, LFS_SEEK_END));
            printf(" w=%d", (int)lfs_file_write(&lfs, &f, "appended", 8));
            printf(" trunc=%d", lfs_file_truncate(&lfs, &f, lfs_file_size(&lfs, &f) / 2));
            printf(" close=%d", lfs_file_close(&lfs, &f));
        }
        printf(" remove=%d", lfs_remove(&lfs, name));
    }
    printf(" gc=%d", lfs_fs_gc(&lfs));
    printf(" mkc=%d", lfs_fs_mkconsistent(&lfs));
    printf(" unmount=%d\n", lfs_unmount(&lfs));

    rc = lfs_mount(&lfs, &cfg);
    printf("%d remount=%d\n", in, rc);
    if (rc < 0) return;
    entries = 0;
    walk(&lfs, "/", 0, in);
    printf("%d unmount=%d ops=%ld h=%08x\n", in, lfs_unmount(&lfs), ops, fnv(2166136261u, disk, IMG));
}

// A metadata block's commits: [start, crcoff) is covered by the CRC stored at
// crcoff+4 (the first commit also covers the revision count at 0..3).
struct commit { int start, crcoff; };

static int commits(const uint8_t *blk, struct commit *cs, int max) {
    uint32_t ptag = 0xffffffff, crc = lfs_crc(0xffffffff, blk, 4);
    int off = 0, start = 0, n = 0;
    for (;;) {
        uint32_t ps = ptag & 0x3ff;
        off += 4 + (ps == 0x3ff ? 0 : (int)ps);
        if (off + 4 > BS) break;
        crc = lfs_crc(crc, blk + off, 4);
        uint32_t tag = ((uint32_t)blk[off] << 24 | (uint32_t)blk[off + 1] << 16 |
                        (uint32_t)blk[off + 2] << 8 | blk[off + 3]) ^ ptag;
        if (tag & 0x80000000) break;
        uint32_t sz = tag & 0x3ff;
        int dsize = 4 + (sz == 0x3ff ? 0 : (int)sz);
        if (off + dsize > BS) break;
        ptag = tag;
        if (((tag & 0x78000000) >> 20) == 0x500) {
            if (off + 8 > BS) break;
            uint32_t d = (uint32_t)blk[off + 4] | (uint32_t)blk[off + 5] << 8 |
                         (uint32_t)blk[off + 6] << 16 | (uint32_t)blk[off + 7] << 24;
            if (d != crc) break;
            if (n < max) cs[n++] = (struct commit){start, off};
            ptag ^= ((tag & 0x0ff00000) >> 20 & 1u) << 31;
            crc = 0xffffffff;
            start = off + dsize;
            continue;
        }
        crc = lfs_crc(crc, blk + off + 4, (size_t)(dsize - 4));
    }
    return n;
}

static void resign(uint8_t *blk, struct commit c) {
    uint32_t crc = lfs_crc(0xffffffff, blk + c.start, (size_t)(c.crcoff + 4 - c.start));
    for (int i = 0; i < 4; i++) blk[c.crcoff + 4 + i] = (uint8_t)(crc >> (8 * i));
}

// Mutates `img` in place; returns the kind applied.
static int mutate(uint8_t *img) {
    static int used[BC], meta[BC];
    int nused = 0, nmeta = 0;
    struct commit cs[64];
    for (int b = 0; b < BC; b++) {
        const uint8_t *blk = img + (size_t)b * BS;
        int any = 0;
        for (int i = 0; i < BS; i++) if (blk[i] != 0xff) { any = 1; break; }
        if (!any) continue;
        used[nused++] = b;
        if (commits(blk, cs, 64) > 0) meta[nmeta++] = b;
    }
    if (!nused) return -1;
    int kind = (int)(rnd() % 7);
    if (kind >= 1 && kind <= 3 && !nmeta) kind = 0;
    uint8_t *blk = img + (size_t)used[rnd() % (unsigned)nused] * BS;
    switch (kind) {
    case 0: { // 1-4 random bytes in a used block, no CRC fix
        int n = 1 + (int)(rnd() % 4);
        for (int i = 0; i < n; i++) blk[rnd() % BS] = (uint8_t)rnd();
        break;
    }
    case 1: case 2: case 3: { // inside a valid commit, CRC fixed so it is believed
        blk = img + (size_t)meta[rnd() % (unsigned)nmeta] * BS;
        int nc = commits(blk, cs, 64);
        struct commit c = cs[rnd() % (unsigned)nc];
        int lo = c.start == 0 ? 0 : c.start, len = c.crcoff - lo;
        if (len <= 0) break;
        int p = lo + (int)(rnd() % (unsigned)len);
        if (kind == 1) blk[p] = (uint8_t)rnd();
        else if (kind == 2) blk[p] ^= (uint8_t)(1u << (rnd() % 8));
        else { // small change to a 32-bit word (tag fields, block pointers, sizes)
            int q = lo + ((p - lo) & ~3);
            int delta = (int)(rnd() % 9) - 4;
            int byte = q + 3 - (int)(rnd() % 3);
            if (byte < c.crcoff) blk[byte] = (uint8_t)(blk[byte] + delta);
        }
        resign(blk, c);
        break;
    }
    case 4: // bit flip anywhere in a used block (CTZ pointers, inline data)
        blk[rnd() % BS] ^= (uint8_t)(1u << (rnd() % 8));
        break;
    case 5: // erase the tail of a used block from a random offset
        { int p = (int)(rnd() % BS); memset(blk + p, 0xff, (size_t)(BS - p)); }
        break;
    case 6: { // copy one used block over another (cycles, duplicated pairs)
        uint8_t *src = img + (size_t)used[rnd() % (unsigned)nused] * BS;
        if (src != blk) memcpy(blk, src, BS);
        break;
    }
    }
    return kind;
}

int main(int argc, char **argv) {
    if (argc < 5 || strcmp(argv[1], "run") != 0) {
        fprintf(stderr, "usage: %s run <seed> <nmut> <image>...\n", argv[0]);
        return 2;
    }
    unsigned long seed = strtoul(argv[2], NULL, 0);
    int nmut = atoi(argv[3]);
    uint8_t *orig = malloc(IMG);
    disk = malloc(IMG);
    int in = 0, sigs = 0;
    for (int a = 4; a < argc; a++) {
        FILE *fp = fopen(argv[a], "rb");
        if (!fp || fread(orig, 1, IMG, fp) != IMG) { fprintf(stderr, "bad image %s\n", argv[a]); return 2; }
        fclose(fp);
        rng = seed * 0x9E3779B97F4A7C15ull + (uint64_t)a;
        for (int m = 0; m <= nmut; m++, in++) {
            memcpy(disk, orig, IMG);
            int kind = m == 0 ? -1 : mutate(disk);
            printf("%d input img=%d mut=%d kind=%d\n", in, a - 4, m, kind);
            fflush(stdout);
            pid_t pid = fork();
            if (pid == 0) {
                alarm(20);
                run_one(in);
                fflush(stdout);
                _exit(0);
            }
            int status = 0;
            waitpid(pid, &status, 0);
            if (WIFSIGNALED(status)) { printf("%d sig=%d\n", in, WTERMSIG(status)); sigs++; }
            else if (WEXITSTATUS(status)) printf("%d exit=%d\n", in, WEXITSTATUS(status));
            fflush(stdout);
        }
    }
    fprintf(stderr, "%d inputs, %d killed by a signal\n", in, sigs);
    return 0;
}
