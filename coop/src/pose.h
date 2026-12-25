// A body's joints on the line: a turn in 6 bytes each; place and size only when they changed (and all in turn, so a lost
// packet heals itself).
#pragma once
#include "mem.h"
struct M4 { float m[16]; };
struct Joint { float q[4], t[3], s[3]; };                         // s[0] < 0: mirrored
const int MAXJ = 160;
inline M4 mget(const u8* p) { M4 r; for (int i = 0; i < 16; i++) r.m[i] = rf(p + 4 * i); return r; }
inline void mput(u8* p, const M4& a) { for (int i = 0; i < 16; i++) wf(p + 4 * i, a.m[i]); }
inline bool finite_ok(float f) { return f > -1e7f && f < 1e7f; }  // (false for not-a-number too)
Joint joint_of(const M4& m);
M4 matrix_of(const Joint& j);
Joint joint_mix(const Joint& a, const Joint& b, float k);
void quat_pack(const float* q, u8* six);
void quat_unpack(const u8* six, float* q);
struct PoseOut { int n = 0, turn = 0; float t[MAXJ][3], s[MAXJ][3]; bool due[MAXJ]; };      // what the friend was told
struct Buf {                                                      // reads and writes never pass the end; `bad` tells
    u8* p; int n, at = 0; bool bad = false;
    Buf(void* b, int len) : p((u8*)b), n(len) {}
    void put(const void* v, int k) { if (at + k > n) { bad = true; return; } memcpy(p + at, v, k); at += k; }
    void get(void* v, int k) { if (at + k > n) { bad = true; memset(v, 0, k); return; } memcpy(v, p + at, k); at += k; }
    template <class T> void w(T v) { put(&v, sizeof v); }
    template <class T> T r() { T v; get(&v, sizeof v); return v; }
};
void pose_write(Buf& b, const Joint* j, int n, PoseOut& o, int room);           // at most `room` bytes for places
bool pose_read(Buf& b, Joint* j, int* n);                        // j: the last pose, changed where the packet says
