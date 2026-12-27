// The one name ps2_memory.h needs of sse2neon, so that this check compiles on ARM without the build's downloads
#pragma once
#include <arm_neon.h>
using __m128i = int64x2_t;
