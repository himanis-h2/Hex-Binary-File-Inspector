// view.h - Little-endian cursor decoder.
//
// All multi-byte decoders assemble bytes explicitly in little-endian order
// (b0 | (b1 << 8) | (b2 << 16) | ...) and use memcpy for the float/double
// reinterpretation, so unaligned cursor positions decode without UB.
#pragma once

#include <cstdint>
#include <cstddef>

namespace view {

// Unsigned integer assembly (little-endian).
uint8_t  decode_u8 (const uint8_t* p);
uint16_t decode_u16(const uint8_t* p);
uint32_t decode_u32(const uint8_t* p);
uint64_t decode_u64(const uint8_t* p);

// Signed integer reinterpretation of the same LE assembly.
int16_t  decode_i16(const uint8_t* p);
int32_t  decode_i32(const uint8_t* p);
int64_t  decode_i64(const uint8_t* p);

// IEEE-754 floats/doubles assembled LE, then memcpy'd into typed storage.
float  decode_f32(const uint8_t* p);
double decode_f64(const uint8_t* p);

// Number of bytes available for a width-w decode starting at p (helper for
// the inspector near EOF). w is 1, 2, 4 or 8.
inline size_t available_for(size_t bytes_left, size_t w) {
    return bytes_left < w ? bytes_left : w;
}

} // namespace view