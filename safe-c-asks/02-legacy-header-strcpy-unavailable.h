#pragma clang safe_c legacy
#include <string.h>

// legacy (unchecked) code
static inline int legacy_fill(char *buf) {
    // buf has room for 5 bytes
    strcpy(buf, "waka");
    return buf[0];
}
