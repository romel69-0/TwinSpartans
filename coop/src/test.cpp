// Checks without the game: codes, poses, and a line that loses a third of its packets.
#include "net.h"
#include "pose.h"
#include <stdarg.h>
#define OK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); return 1; } } while (0)
void clog(const char* f, ...) { va_list v; va_start(v, f); vprintf(f, v); va_end(v); puts(""); }
int main() {
    Addr a = {0x01020304, 0x3412}, b = {0x0a0b0c0d, 0x9988}, c, d; u64 k;
    std::string s = code_make(0x1122334455667788, a, b);
    OK(code_read("hello " + s + " bye", &k, &c, &d) && k == 0x1122334455667788 && c.ip == a.ip && c.port == a.port && d.ip == b.ip && d.port == b.port);
    s[9] = s[9] == '7' ? '8' : '7'; OK(!code_read(s, &k, &c, &d)); OK(!code_read("GOW1-", &k, &c, &d));
    srand(3); auto R = [] { return rand() / (float)RAND_MAX * 2 - 1; };
    static Joint j[112], g[112]; static PoseOut o; float worst = 0;
    for (int round = 0; round < 300; round++) {
        for (auto& x : j) { float l = 0; for (float& q : x.q) { q = R(); l += q * q; } for (float& q : x.q) q /= sqrtf(l); if (!round) for (int i = 0; i < 3; i++) x.t[i] = R() * 50, x.s[i] = 1; }
        j[5].s[0] = -1; j[7].s[1] = 1.5f; j[9].t[0] = (float)round;
        for (auto& x : j) { M4 m = matrix_of(x), n = matrix_of(joint_of(m)); for (int i = 0; i < 16; i++) worst = fmaxf(worst, fabsf(m.m[i] - n.m[i])); }
        OK(worst < 1e-3f);
        u8 p[1200]; Buf w(p, 1200); pose_write(w, j, 112, o, 400); OK(!w.bad && w.at < 1150);
        if (rand() % 3) { Buf r(p, w.at); int n; OK(pose_read(r, g, &n) && n == 112); } else if (round > 280) round--;
        for (int cut = 0; cut < 40; cut++) { static Joint t[MAXJ]; Buf r(p, rand() % w.at); int n; OK(!pose_read(r, t, &n)); }
    }
    for (int i = 0; i < 112; i++) { M4 m = matrix_of(j[i]), n = matrix_of(g[i]); for (int q = 0; q < 16; q++) if (fabsf(m.m[q] - n.m[q]) > .03f) { printf("joint %d %d: %f %f\n", i, q, m.m[q], n.m[q]); return 1; } }
    SetEnvironmentVariableA("GOWC_COOP_BIND", "127.0.0.1");
    Net h, f; int got = 0, wrong = 0, back = 0;
    f.on_sure = [&](const u8* p, int n) { int v; memcpy(&v, p, 4); if (v != got || n != 4 + v % 900) wrong++; got++; };
    h.on_sure = [&](const u8*, int) { back++; };
    OK(h.begin_host() && h.code().size() && f.begin_join(h.code()));
    u64 t = GetTickCount64(); int sent = 0;
    while (GetTickCount64() - t < 9000 && (got < 500 || back < 50)) {
        h.tick(); f.tick();
        if (h.linked && sent < 500) { std::string m(4 + sent % 900, 'x'); memcpy(&m[0], &sent, 4); h.send_sure(m); if (sent % 10 == 0) f.send_sure("abc"); sent++; }
        Sleep(1);
    }
    printf("sure messages %d of 500, wrong %d, back %d, ping %d\n", got, wrong, back, h.ping);
    OK(got == 500 && !wrong && back == 50);
    int ups = 0; got = 0; f.on_link = [&](bool on) { ups += on; };       // the host starts again with the same code
    h.new_run(); h.linked = false; h.send_sure("lost"); t = GetTickCount64(); bool said = false;
    while (GetTickCount64() - t < 3000 && !got) { h.tick(); f.tick(); if (h.linked && !said) { said = true; h.send_sure(std::string(4, 0)); } Sleep(1); }
    OK(ups == 1 && got == 1 && !wrong);
    h.close(); OK(!h.linked); puts("all good"); return 0;
}
