/* SEG-154 (ADR 0365): the two memory primitives the C compiler may call (no C library is linked). */
#include <stddef.h>

void *memset(void *dst, int value, size_t n);
void *memcpy(void *dst, const void *src, size_t n);

void *memset(void *dst, int value, size_t n) {
  unsigned char *d = dst;
  while (n-- != 0U) *d++ = (unsigned char)value;
  return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
  unsigned char *d = dst;
  const unsigned char *s = src;
  while (n-- != 0U) *d++ = *s++;
  return dst;
}
