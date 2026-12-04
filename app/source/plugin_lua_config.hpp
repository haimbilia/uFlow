#pragma once
#include <climits>
#include <exception>
#if defined(__WIIU__) && !defined(LLONG_MAX)
// devkitPPC newlib omits the C99 spelling from its C++ headers.
#define LLONG_MAX __LONG_LONG_MAX__
#define LLONG_MIN (-LLONG_MAX - 1LL)
#define ULLONG_MAX (2ULL * LLONG_MAX + 1ULL)
#endif
