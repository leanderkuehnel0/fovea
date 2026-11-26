/* The core's hot files are built for speed whatever the plugin's flags say (the SDK builds with
   -Os; toolchain/README.md: -O2 passes the same checks). Included first in each of them. */
#ifndef GB_OPT_H
#define GB_OPT_H

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif
#ifdef __GNUC__
#define GB_INLINE static inline __attribute__((always_inline))
#else
#define GB_INLINE static inline
#endif

#endif
