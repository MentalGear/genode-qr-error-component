#pragma once
/* minimal stdlib.h for qrcodegen without libc */
#ifdef __cplusplus
extern "C" {
#endif
static inline int abs(int x) { return x < 0 ? -x : x; }
#ifdef __cplusplus
}
#endif
