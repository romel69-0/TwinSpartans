#include "pose.h"
Joint joint_of(const M4& a) {
    Joint j;
    float r[3][3];
    for (int i = 0; i < 3; i++) {
        const float* v = a.m + 4 * i;
        float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        j.s[i] = l;
        for (int k = 0; k < 3; k++) r[i][k] = l > 1e-6f ? v[k] / l : i == k ? 1.f : 0.f;
        j.t[i] = a.m[12 + i];
    }
    float det = r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0]) + r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]);
    if (det < 0) { j.s[0] = -j.s[0]; for (float& v : r[0]) v = -v; }
    float tr = r[0][0] + r[1][1] + r[2][2], *q = j.q;            // x y z w, rows as the axes
    if (tr > 0) { float s = sqrtf(tr + 1) * 2; q[3] = s / 4; q[0] = (r[1][2] - r[2][1]) / s; q[1] = (r[2][0] - r[0][2]) / s; q[2] = (r[0][1] - r[1][0]) / s; }
    else {
        int i = r[1][1] > r[0][0] ? 1 : 0;
        if (r[2][2] > r[i][i]) i = 2;
        int u = (i + 1) % 3, v = (i + 2) % 3;
        float s = sqrtf(fmaxf(1 + r[i][i] - r[u][u] - r[v][v], 1e-9f)) * 2;
        q[i] = s / 4; q[3] = (r[u][v] - r[v][u]) / s; q[u] = (r[i][u] + r[u][i]) / s; q[v] = (r[i][v] + r[v][i]) / s;
    }
    return j;
}
M4 matrix_of(const Joint& j) {
    float x = j.q[0], y = j.q[1], z = j.q[2], w = j.q[3];
    float r[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
                     {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
                     {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)}};
    M4 m = {};
    for (int i = 0; i < 3; i++) { for (int k = 0; k < 3; k++) m.m[4 * i + k] = r[i][k] * j.s[i]; m.m[12 + i] = j.t[i]; }
    m.m[15] = 1;
    return m;
}
Joint joint_mix(const Joint& a, const Joint& b, float k) {
    Joint o;
    float d = 0, l = 0;
    for (int i = 0; i < 4; i++) d += a.q[i] * b.q[i];
    for (int i = 0; i < 4; i++) { o.q[i] = a.q[i] * (1 - k) + b.q[i] * (d < 0 ? -k : k); l += o.q[i] * o.q[i]; }
    l = l > 1e-9f ? 1 / sqrtf(l) : 1;
    for (float& v : o.q) v *= l;
    for (int i = 0; i < 3; i++) { o.t[i] = a.t[i] + (b.t[i] - a.t[i]) * k; o.s[i] = a.s[i] * b.s[i] < 0 ? b.s[i] : a.s[i] + (b.s[i] - a.s[i]) * k; }
    return o;
}
void quat_pack(const float* q, u8* six) {                        // the largest left out, 15 bits for each of the others
    int big = 0;
    for (int i = 1; i < 4; i++) if (fabsf(q[i]) > fabsf(q[big])) big = i;
    float sign = q[big] < 0 ? -1.f : 1.f;
    u64 v = big;
    for (int i = 0; i < 4; i++) if (i != big) {
        float f = q[i] * sign * 1.41421356f;
        v = v << 15 | (u64)(int)((fminf(fmaxf(f, -1), 1) + 1) * 16383.5f + .5f);
    }
    memcpy(six, &v, 6);
}
void quat_unpack(const u8* six, float* q) {
    u64 v = 0;
    memcpy(&v, six, 6);
    int big = v >> 45 & 3;
    float l = 1;
    for (int i = 3; i >= 0; i--) if (i != big) { q[i] = ((v & 32767) / 16383.5f - 1) / 1.41421356f; v >>= 15; l -= q[i] * q[i]; }
    q[big] = sqrtf(fmaxf(l, 0));
}
void pose_write(Buf& b, const Joint* j, int n, PoseOut& o, int room) {
    if (o.n != n) { o.n = n; for (int i = 0; i < n; i++) o.due[i] = true; }
    b.w<u8>((u8)n);
    for (int i = 0; i < n; i++) { u8 q[6]; quat_pack(j[i].q, q); b.put(q, 6); }
    u8 t[MAXJ / 8] = {}, s[MAXJ / 8] = {}, far_[MAXJ / 8] = {};     // place and size follow; a size other than 1; a place too far for 16 bits
    int m = (n + 7) / 8;
    for (int i = 0; i < n; i++) for (int k = 0; k < 3; k++)
        if (fabsf(o.t[i][k] - j[i].t[k]) > .02f || fabsf(o.s[i][k] - j[i].s[k]) > .004f) o.due[i] = true;
    for (int k = 0; k < 6; k++) o.due[o.turn = (o.turn + 1) % n] = true;
    for (int k = 0; k < n && room >= 18; k++) {                  // begins at another joint each time, so none waits for ever
        int i = (o.turn + 1 + k) % n;
        if (!o.due[i]) continue;
        for (float v : j[i].t) if (!(fabsf(v) < 500)) far_[i / 8] |= 1 << i % 8;
        for (float v : j[i].s) if (fabsf(v - 1) > .002f) s[i / 8] |= 1 << i % 8;
        t[i / 8] |= 1 << i % 8;
        room -= (far_[i / 8] >> i % 8 & 1 ? 12 : 6) + (s[i / 8] >> i % 8 & 1 ? 6 : 0);
        o.due[i] = false; memcpy(o.t[i], j[i].t, 12); memcpy(o.s[i], j[i].s, 12);
    }
    b.put(t, m); b.put(s, m); b.put(far_, m);
    for (int i = 0; i < n; i++) if (t[i / 8] >> i % 8 & 1) {
        if (far_[i / 8] >> i % 8 & 1) b.put(j[i].t, 12); else for (float v : j[i].t) b.w<s16>((s16)lrintf(v * 64));
        if (s[i / 8] >> i % 8 & 1) for (float v : j[i].s) b.w<s16>((s16)fminf(fmaxf(v * 1024, -32767), 32767));
    }
}
bool pose_read(Buf& b, Joint* j, int* n) {
    *n = b.r<u8>();
    if (*n < 1 || *n > MAXJ) return false;
    for (int i = 0; i < *n; i++) { u8 q[6]; b.get(q, 6); quat_unpack(q, j[i].q); }
    u8 t[MAXJ / 8], s[MAXJ / 8], far_[MAXJ / 8];
    int m = (*n + 7) / 8;
    b.get(t, m); b.get(s, m); b.get(far_, m);
    for (int i = 0; i < *n; i++) if (t[i / 8] >> i % 8 & 1) {
        if (far_[i / 8] >> i % 8 & 1) { b.get(j[i].t, 12); for (float& v : j[i].t) if (!finite_ok(v)) v = 0; }
        else for (float& v : j[i].t) v = b.r<s16>() / 64.f;
        for (float& v : j[i].s) v = s[i / 8] >> i % 8 & 1 ? b.r<s16>() / 1024.f : 1;
    }
    return !b.bad;
}
