#pragma once
#define USE_FAAD2
#define HAVE_STRNDUP
#include <complex.h>
#ifndef CMPLXF
#define CMPLXF(x, y) __builtin_complex((float)(x), (float)(y))
#endif
#define LIBRARY_DEBUG_LEVEL 5
#define GIT_COMMIT_HASH "v3.2.0"
