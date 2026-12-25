#include "net.h"
#include <ws2tcpip.h>
#include <natupnp.h>
#include <bcrypt.h>
static const u32 MAGIC = 0x33434f47;                             // "GOC3": change it with every change of the messages
static const char DIGITS[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
#pragma pack(push, 1)
struct Head { u32 magic; u64 key; u32 from, to; u16 ack; u32 time, echo; u16 seq, len; };   // then `len` bytes of a sure message (seq 0: none), then a state
#pragma pack(pop)

static u8 sum8(const u8* p, int n) { u32 a = 0x5a; for (int i = 0; i < n; i++) a = a * 31 + p[i]; return (u8)(a ^ a >> 8 ^ a >> 16); }
std::string code_make(u64 key, Addr pub, Addr lan) {
    u8 b[25] = {};
    memcpy(b, &key, 8); memcpy(b + 8, &pub.ip, 4); memcpy(b + 12, &pub.port, 2); memcpy(b + 14, &lan.ip, 4); memcpy(b + 18, &lan.port, 2);
    b[20] = sum8(b, 20);
    std::string s = "GOW1-";
    for (int bit = 0; bit < 168; bit += 5) {
        int v = (b[bit / 8] << 8 | b[bit / 8 + 1]) >> (11 - bit % 8) & 31;
        s += DIGITS[v];
    }
    return s;
}
bool code_read(const std::string& text, u64* key, Addr* pub, Addr* lan) {
    size_t at = text.find("GOW1-");
    if (at == std::string::npos) return false;
    u8 b[25] = {};
    int bit = 0;
    for (size_t i = at + 5; i < text.size() && bit < 168; i++, bit += 5) {
        const char* d = strchr(DIGITS, text[i]);
        if (!d || !text[i]) return false;
        int v = (int)(d - DIGITS) << (11 - bit % 8);
        b[bit / 8] |= v >> 8; b[bit / 8 + 1] |= v & 255;
    }
    if (bit < 168 || b[20] != sum8(b, 20)) return false;
    memcpy(key, b, 8); memcpy(&pub->ip, b + 8, 4); memcpy(&pub->port, b + 12, 2); memcpy(&lan->ip, b + 14, 4); memcpy(&lan->port, b + 18, 2);
    return true;
}

// Not the session's key: the public server must never see that.
static const u8* stun_id() { static u8 id[8]; static bool made; if (!made) BCryptGenRandom(NULL, id, 8, BCRYPT_USE_SYSTEM_PREFERRED_RNG); made = true; return id; }
static u32 env_ip(const char* name) { char b[64]; return GetEnvironmentVariableA(name, b, 64) ? inet_addr(b) : 0; }
bool Net::open_socket() {
    if (s != INVALID_SOCKET) return true;
    WSADATA w;
    WSAStartup(0x202, &w);
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = env_ip("GOWC_COOP_BIND");                // (tests: 127.0.0.1, nothing leaves the computer)
    int port = 27960;
    for (; port < 27970; port++) { a.sin_port = htons((u16)port); if (!bind(s, (sockaddr*)&a, sizeof a)) break; }
    if (port == 27970) { closesocket(s); s = INVALID_SOCKET; return false; }
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
    DWORD off = 0, got;                                          // a friend's closed port must not break the socket
    WSAIoctl(s, 0x9800000C, &off, 4, NULL, 0, &got, NULL, NULL);
    int big = 1 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (char*)&big, 4);
    lan.port = htons((u16)port);
    lan.ip = a.sin_addr.s_addr;
    if (!lan.ip) {                                               // the address of the way out (no packet is sent for this)
        SOCKET t = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in o = {}, me = {};
        int n = sizeof me;
        o.sin_family = AF_INET; o.sin_port = htons(53); o.sin_addr.s_addr = inet_addr("8.8.8.8");
        if (!connect(t, (sockaddr*)&o, sizeof o) && !getsockname(t, (sockaddr*)&me, &n)) lan.ip = me.sin_addr.s_addr;
        closesocket(t);
    }
    open = true;
    new_run();
    return true;
}
// Asks the router to let the friend in (UPnP). Slow, so it runs apart from the game.
static volatile LONG g_mapped;
static DWORD WINAPI map_port(void* arg) {                         // port 0: closes the one opened before
    Addr lan = *(Addr*)arg;
    static Addr was;
    bool on = lan.port != 0;
    delete (Addr*)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IUPnPNAT* nat = NULL;
    IStaticPortMappingCollection* all = NULL;
    IStaticPortMapping* one = NULL;
    if (SUCCEEDED(CoCreateInstance(__uuidof(UPnPNAT), NULL, CLSCTX_ALL, __uuidof(IUPnPNAT), (void**)&nat)) && nat &&
        SUCCEEDED(nat->get_StaticPortMappingCollection(&all)) && all) {
        if (!on) lan = was;
        in_addr ip; ip.s_addr = lan.ip;
        std::string t = inet_ntoa(ip);
        BSTR udp = SysAllocString(L"UDP"), me = SysAllocString(std::wstring(t.begin(), t.end()).c_str()), what = SysAllocString(L"God of War 1 co-op");
        if (!on) all->Remove(ntohs(was.port), udp);
        else if (SUCCEEDED(all->Add(ntohs(lan.port), udp, ntohs(lan.port), me, VARIANT_TRUE, what, &one)) && one) { was = lan; InterlockedExchange(&g_mapped, 1); }
        SysFreeString(udp); SysFreeString(me); SysFreeString(what);
    }
    if (on) clog("router: port %s", g_mapped ? "opened by UPnP" : "not opened (no UPnP)");
    if (one) one->Release();
    if (all) all->Release();
    if (nat) nat->Release();
    CoUninitialize();
    return 0;
}
void Net::new_run() { do BCryptGenRandom(NULL, (u8*)&run, 4, BCRYPT_USE_SYSTEM_PREFERRED_RNG); while (!run); }
void Net::ask_public() {                                         // a STUN question: "from which address do you see me?"
    static u32 ip;
    if (!ip) {
        addrinfo hint = {}, *r = NULL;
        hint.ai_family = AF_INET;
        ip = 1;
        if (!getaddrinfo("stun.l.google.com", NULL, &hint, &r) && r) { ip = ((sockaddr_in*)r->ai_addr)->sin_addr.s_addr; freeaddrinfo(r); }
    }
    if (ip == 1) return;
    u8 q[20] = {0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42};
    memcpy(q + 8, stun_id(), 8);
    sockaddr_in a = {};
    a.sin_family = AF_INET; a.sin_port = htons(19302); a.sin_addr.s_addr = ip;
    sendto(s, (char*)q, 20, 0, (sockaddr*)&a, sizeof a);
}
static void begin_common(Net* n, Addr lan) {
    if (env_ip("GOWC_COOP_BIND")) return;
    CloseHandle(CreateThread(NULL, 0, map_port, new Addr(lan), 0, NULL));
}
bool Net::begin_host(u64 again) {
    close();
    if (!open_socket()) return false;
    host = true;
    key = again;
    if (!key) BCryptGenRandom(NULL, (u8*)&key, 8, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    started = GetTickCount64();
    begin_common(this, lan);
    return true;
}
bool Net::begin_join(const std::string& c) {
    u64 k; Addr p, l;
    if (!code_read(c, &k, &p, &l)) return false;
    if (host && open && k == key) {                              // the friend's reply: knock from this side too
        if (p.ip) try_at.push_back(p);
        try_at.push_back(l);
        return true;
    }
    close();
    if (!open_socket()) return false;
    host = false;
    key = k;
    started = GetTickCount64();
    try_at.clear();
    if (p.ip) try_at.push_back(p);
    if (l.ip != p.ip || l.port != p.port) try_at.push_back(l);
    begin_common(this, lan);
    return true;
}
std::string Net::code() {
    if (!open) return "";
    Addr p = pub;
    if (g_mapped && p.ip) p.port = lan.port;
    bool local = env_ip("GOWC_COOP_BIND") != 0;
    if (!local && GetTickCount64() - started < 6000 && (!pub.ip || !g_mapped)) return "";    // (six seconds for the router and the question)
    return code_make(key, p, lan);
}
void Net::close() {
    if (linked) {
        u32 mine = run; run = 0;                                 // from nobody: goodbye
        for (int i = 0; i < 4; i++) packet(peer, NULL, 0, NULL, 0);
        run = mine; linked = false; if (on_link) on_link(false);
    }
    if (s != INVALID_SOCKET) closesocket(s);
    s = INVALID_SOCKET;
    if (InterlockedExchange(&g_mapped, 0)) CloseHandle(CreateThread(NULL, 0, map_port, new Addr{}, 0, NULL));
    open = other_version = false; key = 0; peer = {}; pub = {}; out.clear(); early.clear(); try_at.clear(); next_out = next_in = 1; heard = 0;
}
static int env_int(const char* name) { char b[16]; return GetEnvironmentVariableA(name, b, 16) ? atoi(b) : 0; }
struct Slow { u64 at; sockaddr_in to; std::string m; };
static std::vector<Slow> slow;
void Net::packet(const Addr& to, const std::string* sure, u16 seq, const u8* now, int n) {
    u8 b[1500];
    Head h = {MAGIC, key, run, linked ? peer_run : 0, (u16)(next_in - 1), (u32)GetTickCount64(), echo ? echo + (u32)(GetTickCount64() - echo_at) : 0, seq, (u16)(sure ? sure->size() : 0)};
    size_t at = sizeof h;
    if (at + h.len + n > sizeof b) return;
    memcpy(b, &h, sizeof h);
    if (sure) { memcpy(b + at, sure->data(), sure->size()); at += sure->size(); }
    if (n) { memcpy(b + at, now, n); at += n; }
    sockaddr_in a = {};
    a.sin_family = AF_INET; a.sin_port = to.port; a.sin_addr.s_addr = to.ip;
    static int lag = env_int("GOWC_COOP_LAG"), loss = env_int("GOWC_COOP_LOSS");      // tests: ms one way, lost in a hundred
    if (loss && rand() % 100 < loss) return;
    if (lag) slow.push_back({GetTickCount64() + lag + rand() % (lag / 3 + 1), a, std::string((char*)b, at)});
    else sendto(s, (char*)b, (int)at, 0, (sockaddr*)&a, sizeof a);
    spoke = GetTickCount64();
}
void Net::send_sure(const std::string& m) {
    if (!linked || m.size() > 1100) return;
    out.push_back({next_out, 0, m});
    if (!++next_out) next_out = 1;                               // (0 means none)
}
void Net::send_now(const u8* p, int n) { if (linked) packet(peer, NULL, 0, p, n); }

void Net::take(const u8* p, int n, const Addr& from) {
    if (n >= 32 && p[0] == 1 && p[1] == 1 && !memcmp(p + 8, stun_id(), 8)) {      // the answer to ask_public
        for (int i = 20; i + 12 <= n; i += 4 + (r16(p + i + 2) + 3 & ~3))
            if (r16(p + i) == 0x20) { pub.port = htons(r16(p + i + 6) ^ 0x2112); pub.ip = htonl(r32(p + i + 8) ^ 0x2112a442); }
        return;
    }
    Head h;
    if (n < (int)sizeof h) return;
    memcpy(&h, p, sizeof h);
    if (h.key != key) return;
    if (h.magic != MAGIC) { static bool told; if (!told) clog("the friend has another version of the co-op mod"); told = true; other_version = true; return; }
    if (sizeof h + h.len > (size_t)n) return;
    if (!h.from) { if (linked && h.to == run) { linked = false; new_run(); if (on_link) on_link(false); } return; }
    u64 now = GetTickCount64();
    if (linked && (from.ip != peer.ip || from.port != peer.port) && (s64)(now - heard) < 3000) return;
    if (h.to && h.to != run) { if (!linked) packet(from, NULL, 0, NULL, 0); return; }     // meant for our line before it broke: tell the new one
    if (linked && h.from != peer_run) { linked = false; if (on_link) on_link(false); if (s == INVALID_SOCKET) return; }    // the friend began anew
    if (!linked) { peer_run = h.from; linked = true; out.clear(); early.clear(); next_out = next_in = 1; peer = from; heard = now; if (on_link) on_link(true); }
    peer = from; heard = now;
    echo = h.time; echo_at = now;
    if (h.echo) { int t = (int)((u32)now - h.echo); if (t >= 0 && t < 5000) ping = ping ? (ping * 7 + t) / 8 : t; }
    if (h.to != run) return;                                     // the friend does not know this run yet: its numbers are old
    size_t k = 0;
    while (k < out.size() && (s16)(out[k].seq - h.ack) <= 0) k++;
    out.erase(out.begin(), out.begin() + k);
    if (h.seq && (s16)(h.seq - next_in) >= 0 && (s16)(h.seq - next_in) < 256) early[h.seq].assign((const char*)p + sizeof h, h.len);
    for (auto i = early.find(next_in); i != early.end(); i = early.find(next_in)) {
        std::string m = std::move(i->second);
        early.erase(i);
        if (!++next_in) next_in = 1;
        if (on_sure && m.size()) on_sure((const u8*)m.data(), (int)m.size());
        if (!linked) return;
    }
    int rest = n - (int)sizeof h - h.len;
    if (rest > 0 && on_now) on_now(p + sizeof h + h.len, rest);
}
void Net::tick() {
    if (s == INVALID_SOCKET) return;
    u64 now = GetTickCount64();
    for (size_t i = 0; i < slow.size();) if (now >= slow[i].at) { sendto(s, slow[i].m.data(), (int)slow[i].m.size(), 0, (sockaddr*)&slow[i].to, sizeof slow[i].to); slow.erase(slow.begin() + i); } else i++;
    for (int i = 0; i < 400 && s != INVALID_SOCKET; i++) {
        u8 b[2048];
        sockaddr_in a;
        int al = sizeof a, n = recvfrom(s, (char*)b, sizeof b, 0, (sockaddr*)&a, &al);
        if (n < 0) { if (WSAGetLastError() == WSAEWOULDBLOCK) break; else continue; }
        take(b, n, {a.sin_addr.s_addr, a.sin_port});
    }
    if (s == INVALID_SOCKET) return;
    if (linked && (s64)(now - heard) > 240000)        // (a film stops the friend's game for minutes)
    { linked = false; new_run(); peer = {}; if (on_link) on_link(false); }
    if (now - asked > 500) {
        asked = now;
        if (!linked) for (auto& a : try_at) packet(a, NULL, 0, NULL, 0);
        // Routers forget a way in after about 30 quiet seconds: whoever waits for a friend keeps it open.
        static u64 kept;
        if (!linked && !env_ip("GOWC_COOP_BIND") && (pub.ip ? now - kept > 10000 : now - started < 8000)) kept = now, ask_public();
    }
    if (!linked) return;
    u64 again = (u64)(ping * 3 / 2 + 60);
    for (size_t i = 0; i < out.size() && i < 32; i++)
        if (now - out[i].sent > again) { out[i].sent = now; packet(peer, &out[i].m, out[i].seq, NULL, 0); }
    if (now - spoke > 100) packet(peer, NULL, 0, NULL, 0);
}
