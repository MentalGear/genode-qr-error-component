#pragma once
/* minimal string.h for qrcodegen without libc */
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
extern void        *memset (void *s, int c, __SIZE_TYPE__ n);
extern void        *memcpy (void *dst, const void *src, __SIZE_TYPE__ n);
extern void        *memmove(void *dst, const void *src, __SIZE_TYPE__ n);
extern __SIZE_TYPE__ strlen (const char *s);
#ifdef __cplusplus
}
#endif
