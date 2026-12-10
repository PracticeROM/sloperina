#pragma once

#if defined(__clang__)
#include <setjmp.h>
using gz_jump_buf_t = jmp_buf;
#define GZ_JUMP_SET(buf) setjmp(buf)
#define GZ_JUMP_BACK(buf) longjmp(buf, 1)
#else
using gz_jump_buf_t = void*[5];
#define GZ_JUMP_SET(buf) __builtin_setjmp(buf)
#define GZ_JUMP_BACK(buf) __builtin_longjmp(buf, 1)
#endif
