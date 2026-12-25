// Moves the first instructions of a function elsewhere, so a jump fits in their place.
// Returns the bytes taken (at least `need`), or 0 when one of them cannot be moved. Checked by test_reloc.py.
#pragma once
#include <stdint.h>
#include <string.h>

// bits: 1 modrm, 2 imm8, 4 imm32 (imm16 after 66), 8 not known, 16 near call or jump, 32 imm64 with REX.W,
// 64 an immediate only for /0 and /1
static int op_kind(uint8_t o) {
    if (o < 0x40) { int k = o & 7; return k < 4 ? 1 : k == 4 ? 2 : k == 5 ? 4 : 8; }
    if (o >= 0x50 && o < 0x60) return 0;
    if (o == 0x63) return 1;
    if (o == 0x68) return 4;
    if (o == 0x69) return 5;
    if (o == 0x6a) return 2;
    if (o == 0x6b) return 3;
    if (o == 0x80 || o == 0x83 || o == 0xc0 || o == 0xc1 || o == 0xc6) return 3;
    if (o == 0x81 || o == 0xc7) return 5;
    if (o >= 0x84 && o < 0x90) return 1;
    if (o >= 0x90 && o < 0x9a) return 0;
    if (o == 0xa8) return 2;
    if (o == 0xa9) return 4;
    if (o >= 0xb0 && o < 0xb8) return 2;
    if (o >= 0xb8 && o < 0xc0) return 4 | 32;
    if (o >= 0xd0 && o < 0xd4) return 1;
    if (o == 0xe8 || o == 0xe9) return 16;
    if (o == 0xf6 || o == 0xf7) return 1 | 64;
    if (o == 0xfe || o == 0xff) return 1;
    return 8;
}
static int op_kind_0f(uint8_t o) {
    if (o == 0x0b || o == 0x05 || (o >= 0x80 && o < 0x90) || o == 0x38 || o == 0x3a || o == 0x0f) return 8;
    if (o == 0xa2 || o == 0x31 || o == 0x77) return 0;
    if (o >= 0x70 && o < 0x74) return 3;
    if (o == 0xa4 || o == 0xac || o == 0xba || o == 0xc2 || o == 0xc4 || o == 0xc5 || o == 0xc6) return 3;
    if (o >= 0xc8 && o < 0xd0) return 0;
    return 1;
}

// `at`: the address `to` will run from (within 2 GB of `from`)
static int relocate(const uint8_t* from, uint8_t* to, uint64_t at, int need) {
    int n = 0;
    while (n < need) {
        const uint8_t* s = from + n;
        int i = 0, w = 0, size16 = 0, rip = -1, kind;
        for (;; i++) { if (s[i] == 0x66) size16 = 1; else if (s[i] != 0xf2 && s[i] != 0xf3) break; }
        if ((s[i] & 0xf0) == 0x40) w = s[i++] & 8;
        uint8_t o = s[i++];
        bool two = o == 0x0f;
        kind = two ? op_kind_0f(s[i++]) : op_kind(o);
        if (kind & 8) return 0;
        if (kind & 16) { rip = i; i += 4; }
        if (kind & 1) {
            uint8_t m = s[i++];
            int mod = m >> 6, rm = m & 7, ext = m >> 3 & 7;
            if (!two && o == 0xff && ext >= 4 && ext != 6) return 0;          // a jump out of the function
            if (mod != 3) {
                if (rm == 4) { if ((s[i] & 7) == 5 && mod == 0) i += 4; i++; }
                else if (rm == 5 && mod == 0) { rip = i; i += 4; }
                if (mod == 1) i += 1; else if (mod == 2) i += 4;
            }
            if ((kind & 64) && ext < 2) kind |= o == 0xf6 ? 2 : 4;
        }
        if (kind & 2) i += 1;
        if (kind & 4) i += (kind & 32) && w ? 8 : size16 && !w ? 2 : 4;
        memcpy(to + n, s, i);
        if (rip >= 0) {
            int32_t d;
            memcpy(&d, s + rip, 4);
            int64_t moved = (int64_t)(uint64_t)s + d - (int64_t)(at + n);
            if (moved != (int32_t)moved) return 0;
            d = (int32_t)moved;
            memcpy(to + n + rip, &d, 4);
        }
        n += i;
        if (!two && o == 0xe9 && n < need) return 0;                          // the function ends here
    }
    return n;
}
