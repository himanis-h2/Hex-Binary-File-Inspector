// view.cpp - Little-endian cursor decoder implementation.
#include "view.h"
#include <cstring>

namespace view {

uint8_t decode_u8(const uint8_t* p) {
    return p[0];
}

uint16_t decode_u16(const uint8_t* p) {
    // Explicit little-endian assembly: b0 | (b1 << 8)
    uint8_t b0 = p[0];
    uint8_t b1 = p[1];
    return (uint16_t)((uint16_t)b0 | ((uint16_t)b1 << 8));
}

uint32_t decode_u32(const uint8_t* p) {
    // Explicit little-endian assembly: b0 | (b1 << 8) | (b2 << 16) | (b3 << 24)
    uint8_t b0 = p[0];
    uint8_t b1 = p[1];
    uint8_t b2 = p[2];
    uint8_t b3 = p[3];
    return (uint32_t)b0
         | ((uint32_t)b1 << 8)
         | ((uint32_t)b2 << 16)
         | ((uint32_t)b3 << 24);
}

uint64_t decode_u64(const uint8_t* p) {
    // Explicit little-endian assembly of all eight bytes.
    uint64_t b0 = p[0];
    uint64_t b1 = p[1];
    uint64_t b2 = p[2];
    uint64_t b3 = p[3];
    uint64_t b4 = p[4];
    uint64_t b5 = p[5];
    uint64_t b6 = p[6];
    uint64_t b7 = p[7];
    return b0
         | (b1 << 8)
         | (b2 << 16)
         | (b3 << 24)
         | (b4 << 32)
         | (b5 << 40)
         | (b6 << 48)
         | (b7 << 56);
}

int16_t decode_i16(const uint8_t* p) {
    return (int16_t)decode_u16(p);
}

int32_t decode_i32(const uint8_t* p) {
    return (int32_t)decode_u32(p);
}

int64_t decode_i64(const uint8_t* p) {
    return (int64_t)decode_u64(p);
}

float decode_f32(const uint8_t* p) {
    // Assemble the LE bit pattern, then memcpy into a float (no strict-aliasing
    // or alignment assumptions).
    uint32_t bits = decode_u32(p);
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

double decode_f64(const uint8_t* p) {
    uint64_t bits = decode_u64(p);
    double d;
    std::memcpy(&d, &bits, sizeof(d));
    return d;
}

} // namespace view