#ifndef AURORA_CONFIG_QUICKJS_COMPAT_H
#define AURORA_CONFIG_QUICKJS_COMPAT_H

/*
 * KI-015: QuickJS 2024-01-13 (quickjs.c / libregexp.c) calls alloca() without
 * including <alloca.h>. With -ffreestanding -fno-builtin GCC emits an external
 * `alloca` reference, which newlib libc does not provide as a function symbol.
 *
 * Force-included via CMake COMPILE_OPTIONS for QuickJS C sources only so that
 * vendored sources stay untouched (AGENTS.md §26). Works on toolchains with or
 * without <alloca.h> (ARM newlib has it; MinGW-w64 does not).
 */
#if defined(__has_include)
#if __has_include(<alloca.h>)
#include <alloca.h>
#endif
#endif

#ifndef alloca
#if defined(__GNUC__) || defined(__clang__)
#define alloca(size) __builtin_alloca(size)
#elif defined(_MSC_VER)
#include <malloc.h>
#endif
#endif

#endif // AURORA_CONFIG_QUICKJS_COMPAT_H
