// A quicker look at the textures (both games, more frames a second).
//
// The port asks in every frame, for every texture it draws with, whether the game has changed its bytes (d3d12.cpp
// texture_unchanged): it hashes all of them, 8 at a time, each step waiting for the one before. In big halls that is a third of
// the drawing thread's time. The same question is answered here with four sums side by side, and for a texture that has long
// been still mostly with 32 bytes of every KB; all of it every fourth time, so a small change shows at most three looks late.
// Only where something changed the port's own hash is worked out, to the bit, for its answer must stay the same.
// One spot is patched, found by its bytes (alike in both games of v0.1.4). Another build of the port keeps its own check.
#include "common.h"

void mlog(const char* fmt, ...);
u8* find_in(HMODULE m, const char* sec, const u8* pat, size_t n, int* count);   // heroheap.c
void put(u8* at, const u8* bytes, size_t n);

#define K 0x9E3779B97F4A7C15ull
typedef struct { const u64* tx; u64 content, sum, spot; u32 addr, size, looks; } Seen;
static Seen g_seen[32768];
static int g_test;                   // GOWC_TEXCHECK=1: every quick answer is compared with the port's own; =0: not patched
static long g_n, g_quick, g_late;

static u64 ports_hash(const u8* b, size_t n) {       // d3d12.cpp fnv
    u64 h = 0xcbf29ce484222325ull;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { h = (h ^ *(const u64*)(b + i)) * K; h ^= h >> 29; }
    for (; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    return h ^ h >> 32;
}
static u64 sum_of(const u8* b, size_t n, size_t step) {      // 32 bytes of every `step`, and the last 32 (n >= 32)
    u64 h[4] = {1, 2, 3, 4};
    for (size_t i = 0;; i += step) {
        const u64* w = (const u64*)(b + (i + 32 < n ? i : n - 32));
        h[0] = (h[0] ^ w[0]) * K; h[1] = (h[1] ^ w[1]) * K; h[2] = (h[2] ^ w[2]) * K; h[3] = (h[3] ^ w[3]) * K;
        h[0] ^= h[0] >> 29; h[1] ^= h[1] >> 29; h[2] ^= h[2] >> 29; h[3] ^= h[3] >> 29;
        if (i + 32 >= n) break;
    }
    return ((h[0] * 3 ^ h[1]) * 5 ^ h[2]) * 7 ^ h[3];
}
// tx: the port's Texture; its [10] is the hash the picture on the card was made with. What this gives back is compared with that
static u64 check(u32 addr, u32 size, const u64* tx) {
    const u8* b = (const u8*)(u64)addr;
    const u64 made = tx[10];
    if (size < 256) return ports_hash(b, size);
    Seen* s = &g_seen[((u64)tx >> 4) * K >> 49];
    if (s->tx != tx) { Seen* t = &g_seen[(s - g_seen) ^ 1]; if (t->tx == tx || !t->tx) s = t; }
    if (s->tx == tx && s->content == made && s->addr == addr && s->size == size) {
        const u32 n = ++s->looks;
        const int some = n > 60 && (n + ((u64)tx >> 6) & 3);
        if (some ? sum_of(b, size, 1024) == s->spot : sum_of(b, size, 32) == s->sum) {
            if (g_test) { g_quick++; if (ports_hash(b, size) != made) g_late++; }
            return made;
        }
    }
    const u64 spot = sum_of(b, size, 1024), sum = sum_of(b, size, 32), h = ports_hash(b, size);      // (in this order: what the game writes meanwhile shows at the next look)
    if (h == made) { const Seen now = {tx, made, sum, spot, addr, size, 0}; *s = now; }
    if (g_test && ++g_n % 5000 == 0) mlog("texture check: %ld slow, %ld quick, %ld of them late\n", g_n, g_quick, g_late);
    return h;
}

void texcheck_start(void) {
    char e[4] = "";
    GetEnvironmentVariableA("GOWC_TEXCHECK", e, 4);
    if (e[0] == '0') return;
    g_test = e[0] == '1';
    // mov eax, [rsi+24h] (where); mov ecx, r14d (how much); cmp r14d, 8; jae; xor edx, edx; mov r8, 0xcbf29ce484222325; jmp
    static const u8 head[] = {0x8b, 0x46, 0x24, 0x44, 0x89, 0xf1, 0x41, 0x83, 0xfe, 0x08, 0x73, 0x11, 0x31, 0xd2, 0x49, 0xb8, 0x25, 0x23, 0x22, 0x84, 0xe4, 0x9c, 0xf2, 0xcb, 0xe9};
    // mov rax, r8; shr rax, 32; xor rax, r8; cmp rax, [rsi+50h]; jne
    static const u8 tail[] = {0x4c, 0x89, 0xc0, 0x48, 0xc1, 0xe8, 0x20, 0x4c, 0x31, 0xc0, 0x48, 0x3b, 0x46, 0x50, 0x75};
    int n;
    u8 *at = find_in(GetModuleHandleW(NULL), ".text", head, sizeof head, &n), *end = at ? at + 0x157 : NULL;
    if (n != 1 || memcmp(end, tail, sizeof tail)) { mlog("texture check: this exe has another one (%d), left as it is\n", n); return; }
    // mov edx, ecx; mov ecx, eax; mov r8, rsi; mov rax, check; call rax; jmp to the cmp. All that lies between is no longer run
    u8 code[24] = {0x89, 0xca, 0x89, 0xc1, 0x49, 0x89, 0xf0, 0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xd0, 0xe9};
    const u64 to = (u64)check;
    at += 6;
    const int far_ = (int)(end + 10 - (at + sizeof code));
    memcpy(code + 9, &to, 8);
    memcpy(code + 20, &far_, 4);
    put(at, code, sizeof code);
    mlog("texture check: the quick one%s\n", g_test ? ", compared with the port's own" : "");
}
