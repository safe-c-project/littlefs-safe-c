/* Minimal string.h for the bare-metal check (safe-c-baremetal.sh): the
   declarations a newlib/picolibc string.h gives, with no Safe C annotations,
   to see what Safe C makes of an unannotated embedded libc. */
#ifndef LFS_BAREMETAL_STRING_H
#define LFS_BAREMETAL_STRING_H
#include <stddef.h>
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
size_t strspn(const char *s, const char *accept);
size_t strcspn(const char *s, const char *reject);
char *strchr(const char *s, int c);
char *strcpy(char *dst, const char *src);
#endif
