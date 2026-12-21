#pragma once
// Fixed-size numbers. long is 32 bits on Windows and 64 on Linux and macOS, so it is never used:
// these say exactly how wide each number is everywhere.
#include <stdint.h>
#include <stddef.h>
#include <inttypes.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   i8;
typedef int16_t  i16;
typedef int32_t  i32;
typedef int64_t  i64;
typedef float    f32;
typedef double   f64;
