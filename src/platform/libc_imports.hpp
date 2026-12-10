#pragma once

#include <cstdarg>
#include <cstddef>

// Explicit extern "C" declarations for ABI-safe libc functions exported by main / sdk
// (verified against lib/imports.txt). Never include newlib structs/macros whose layout
// differs from Nintendo's musl-based sdk.
extern "C" {
void* memcpy(void* dst, const void* src, std::size_t n);
void* memmove(void* dst, const void* src, std::size_t n);
void* memset(void* dst, int c, std::size_t n);
std::size_t strlen(const char* s);
int snprintf(char* buf, std::size_t size, const char* fmt, ...);
int vsnprintf(char* buf, std::size_t size, const char* fmt, std::va_list ap);
void* aligned_alloc(std::size_t align, std::size_t size);
void free(void* p);
float sinf(float x);
float cosf(float x);
float tanf(float x);
float atan2f(float y, float x);
float hypotf(float x, float y);
}
