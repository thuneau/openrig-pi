/* What the compiler itself may ask for. Linked into every effect. */
#include <stddef.h>
__attribute__((used)) void *memset(void *p, int v, size_t n) { unsigned char *d = p; while (n--) { *d++ = (unsigned char)v; __asm__ volatile("" ::: "memory"); } return p; }
__attribute__((used)) void *memcpy(void *p, const void *q, size_t n) { unsigned char *d = p; const unsigned char *s = q; while (n--) { *d++ = *s++; __asm__ volatile("" ::: "memory"); } return p; }
