#pragma once
/* Only the default rounding mode exists here; QuickJS includes this header but does not change it. */
#define FE_TONEAREST 0
static inline int fegetround(void) { return FE_TONEAREST; }
static inline int fesetround(int mode) { return mode == FE_TONEAREST ? 0 : -1; }
