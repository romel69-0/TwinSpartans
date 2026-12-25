// Catches the triangles of the 3D scene for ray tracing, part of gowc_modhook.dll.
//
// The port turns each PS3 draw into a Direct3D 12 draw whose vertex shader runs the game's own vertex program. Every draw
// of the scene is issued once more with a pipeline that has no picture, only a stream-output buffer: the graphics card
// writes the finished triangles (animated, placed, seen from the camera) there. The frame's acceleration structure is
// built from that buffer.
//
// Rigid things (the levels, doors, chests: their draws name one matrix, the vertex constants 260-263) are caught only
// once and kept with their place in the world, also when they leave the screen: a roof behind the camera still keeps
// the sun out. Animated bodies and glows are caught anew each frame. The space is the camera's: x = clip x * tan_x, y = clip y * tan_y, z = clip w (the distance).
//
// The hooks are on Direct3D's interfaces, not on gow1.exe's code. The scene's draws are told from all others by the
// port's fifth render target (its upscaler's motion vectors), so ray tracing too needs the upscaler on.
extern "C" {
#include "common.h"
void mlog(const char* fmt, ...);
HRESULT WINAPI rtx_D3D12CreateDevice(void* adapter, int level, const GUID* iid, void** out);
bool g_rtx_want = true;
}
#include "rtx.h"
#include <smmintrin.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <math.h>

#define DYN_VERTS 1300000u       // caught each frame
#define KEPT_VERTS 2600000u      // kept; the buffer holds these first
#define KEPT_BYTES (224ull << 20) // their acceleration structures
#define LEARN 24                 // pieces taken into the memory per frame
#define COUNTERS (MAX_SHAPES + LEARN)
#define MAX_PLACES 8192
#define RING 8

D3D12_GPU_VIRTUAL_ADDRESS g_rtx_norms, g_rtx_tlas, g_rtx_shapes, g_rtx_verts, g_rtx_cells;
ID3D12Resource* g_rtx_motion;
u32 g_rtx_tris, g_rtx_solid, g_rtx_glow, g_rtx_lost, g_rtx_kept, g_rtx_places, g_rtx_unseen;

struct Pipe { ID3D12PipelineState* so; int kind; bool mixed; };         // kind 1 solid, 2 glow, 3 a layer over a draw before it
struct Upload { D3D12_GPU_VIRTUAL_ADDRESS at; u64 size; u8* cpu; };
static SRWLOCK g_lock = SRWLOCK_INIT;
static std::unordered_map<ID3D12PipelineState*, Pipe> g_pipes;
static std::unordered_map<ID3D12PipelineState*, bool> g_shadow_pipes; static bool g_fake_shadow;
static std::unordered_set<ID3D12PipelineState*> g_veils;     // see veil()
static std::unordered_map<u64, ID3D12PipelineState*> g_so;
static std::unordered_map<SIZE_T, ID3D12Resource*> g_rtvs;  // motion-vector format targets by descriptor
static std::vector<Upload> g_uploads;
static ID3D12Device5* g_dev;
static ID3D12RootSignature* g_game_root;
static bool g_ready;
static u64 g_frame;

struct Buf { ID3D12Resource* r; u64 size; };
static Buf g_verts, g_count, g_zero, g_scratch, g_blas[2], g_tlas, g_up, g_table, g_kept_as, g_norms, g_hash;
static Buf g_cells;              // rtx.hlsl: light remembered per place, 2^20 cells of 16 bytes
static ID3D12RootSignature* g_cs_root;
static ID3D12PipelineState* volatile g_cs;
static u8 *g_up_at, *g_table_at;
ID3D12DescriptorHeap* g_rtx_srv;
static Buf g_cover, g_back;
static u32* g_back_at;
static D3D12_RESOURCE_STATES g_vstate;
struct Grave { u64 at; ID3D12Resource* r; };
static std::vector<Grave> g_grave;

static Shape g_shape[MAX_SHAPES];
static D3D12_CPU_DESCRIPTOR_HANDLE g_shape_tex[MAX_SHAPES];
static u32 g_shape_verts[MAX_SHAPES];
static int g_shapes;
static u32 g_used;              // vertices
static int g_counter;           // filled-size counters used

// ---- the memory
struct M34 { float m[4][3]; };                              // a place: three axes and an origin, rows (point * matrix)
struct Place { M34 world; u32 stable; u64 seen; };
struct Chunk {
    u32 first, verts, slot;
    u64 as;                                                 // where its acceleration structure lies
    M34 from;                                               // from the caught vertices to its own space
    float mid[3], half[3], radius;                          // a box and a ball around it, in its own space
    ID3D12Resource* tex;                                    // held, or a level that is left would take it away
    std::vector<Place> places;
    bool built, looked, full;                                       // full: no holes anywhere, so that no ray has to stop and read its texture
    u64 asked;                                              // the frame the card was asked that
};
struct Drawn { Chunk* c; M34 mv; };
struct Known { u32 times; u64 last; };
static std::unordered_map<u64, Chunk*> g_chunks;
static std::unordered_map<u64, Known> g_known;
static std::vector<Drawn> g_drawn;
static std::vector<Chunk*> g_new;
static u32 g_kept_used, g_slots;
static u64 g_as_used;
static bool g_forget;
static std::unordered_map<SIZE_T, ID3D12Resource*> g_srvs;  // textures by descriptor
static D3D12_GPU_VIRTUAL_ADDRESS g_vc, g_vb, g_ib;
void rtx_forget() { g_forget = true; }

// Bronze doors, shields and carved panels are drawn three times: a painted reflection (it writes depth; its corners carry directions, so
// it looks like a body), the carving over it, half transparent, and a second shine. The rays need the first two: the shine alone,
// all they had, made the carving fade to a pale sheet
static struct { u32 n; int shape; } g_before;

// the state of the port's command list
static const Pipe* g_pipe; static ID3D12PipelineState* g_pso;
static D3D12_PRIMITIVE_TOPOLOGY g_topo;
static D3D12_GPU_VIRTUAL_ADDRESS g_draw_cb;
static D3D12_CPU_DESCRIPTOR_HANDLE g_last_src;

// ---------------------------------------------------------------- the interfaces' functions
enum { D_PIPE = 10, D_LIST = 12, D_ROOT = 16, D_SRV = 18, D_RTV = 20, D_COPY = 23, D_COMMITTED = 27 };
enum { L_DRAW = 12, L_DRAWI = 13, L_TOPO = 20, L_PIPE = 25, L_CBV = 38, L_SRV = 40, L_IB = 43, L_RT = 46 };
typedef HRESULT(STDMETHODCALLTYPE* PipeFn)(ID3D12Device*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
typedef HRESULT(STDMETHODCALLTYPE* ListFn)(ID3D12Device*, UINT, D3D12_COMMAND_LIST_TYPE, ID3D12CommandAllocator*, ID3D12PipelineState*, REFIID, void**);
typedef HRESULT(STDMETHODCALLTYPE* RootFn)(ID3D12Device*, UINT, const void*, SIZE_T, REFIID, void**);
typedef void(STDMETHODCALLTYPE* RtvFn)(ID3D12Device*, ID3D12Resource*, const D3D12_RENDER_TARGET_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
typedef void(STDMETHODCALLTYPE* CopyFn)(ID3D12Device*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, D3D12_DESCRIPTOR_HEAP_TYPE);
typedef HRESULT(STDMETHODCALLTYPE* CommittedFn)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
typedef void(STDMETHODCALLTYPE* DrawFn)(ID3D12GraphicsCommandList*, UINT, UINT, UINT, UINT);
typedef void(STDMETHODCALLTYPE* DrawIFn)(ID3D12GraphicsCommandList*, UINT, UINT, UINT, INT, UINT);
typedef void(STDMETHODCALLTYPE* TopoFn)(ID3D12GraphicsCommandList*, D3D12_PRIMITIVE_TOPOLOGY);
typedef void(STDMETHODCALLTYPE* SetPipeFn)(ID3D12GraphicsCommandList*, ID3D12PipelineState*);
typedef void(STDMETHODCALLTYPE* CbvFn)(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
typedef void(STDMETHODCALLTYPE* IbFn)(ID3D12GraphicsCommandList*, const D3D12_INDEX_BUFFER_VIEW*);
typedef void(STDMETHODCALLTYPE* SrvFn)(ID3D12Device*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
static IbFn r_ib; static SrvFn r_srv; static void(STDMETHODCALLTYPE* r_rsrv)(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
typedef void(STDMETHODCALLTYPE* RtFn)(ID3D12GraphicsCommandList*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL, const D3D12_CPU_DESCRIPTOR_HANDLE*);
static PipeFn r_pipe; static ListFn r_list; static RootFn r_root; static RtvFn r_rtv; static CopyFn r_copy; static CommittedFn r_committed;
static DrawFn r_draw; static DrawIFn r_drawi; static TopoFn r_topo; static SetPipeFn r_setpipe; static CbvFn r_cbv; static RtFn r_rt;

static void swap_fn(void* obj, int slot, void* fn, void** real) {
    void** v = *(void***)obj;
    if (v[slot] == fn) return;
    DWORD old;
    if (!*real) *real = v[slot];
    if (!VirtualProtect(v + slot, 8, PAGE_READWRITE, &old)) return;
    v[slot] = fn;
    VirtualProtect(v + slot, 8, old, &old);
}

static u64 fnv(const void* d, size_t n, u64 h = 0xcbf29ce484222325ull) {
    for (size_t i = 0; i < n; i++) h = (h ^ ((const u8*)d)[i]) * 0x100000001b3ull;
    return h;
}

// ---------------------------------------------------------------- buffers
static bool make(Buf* b, u64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state, bool uav) {
    if (b->r && b->size >= size) return true;
    if (b->r) { g_grave.push_back({g_frame + 16, b->r}); size += size / 2; }
    D3D12_HEAP_PROPERTIES hp = {heap};
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = (size + 0xffff) & ~0xffffull; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (uav) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    b->r = NULL;
    b->size = d.Width;
    if (SUCCEEDED(r_committed(g_dev, &hp, D3D12_HEAP_FLAG_NONE, &d, state, NULL, IID_PPV_ARGS(&b->r)))) return true;
    mlog("ray tracing: no video memory for %llu MB\n", d.Width >> 20);
    b->size = 0;
    return false;
}
static void barrier(ID3D12GraphicsCommandList* cl, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER x = {};
    if (a == b) { x.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; x.UAV.pResource = r; }
    else x.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b};
    cl->ResourceBarrier(1, &x);
}
static void verts_to(ID3D12GraphicsCommandList* cl, D3D12_RESOURCE_STATES want) {
    if (g_vstate == want) return;
    barrier(cl, g_verts.r, g_vstate, want);
    g_vstate = want;
}

static void zero(ID3D12GraphicsCommandList* cl, u64 from, u64 n) {
    for (u64 at = 0; at < n; at += g_zero.size) cl->CopyBufferRegion(g_verts.r, from + at, g_zero.r, 0, n - at < g_zero.size ? n - at : g_zero.size);
}
// what was caught is cleared: the counters must start at 0, and a strip's unwritten end must hold no old triangles
static void wipe(ID3D12GraphicsCommandList* cl) {
    g_drawn.clear();
    if (!g_counter && !g_forget) return;
    verts_to(cl, D3D12_RESOURCE_STATE_COPY_DEST);
    if (g_counter) {
        barrier(cl, g_count.r, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_DEST);
        zero(cl, (u64)KEPT_VERTS * SHAPE_STRIDE, (u64)g_used * SHAPE_STRIDE);
        cl->CopyBufferRegion(g_count.r, 0, g_zero.r, 0, 4 * COUNTERS);
        barrier(cl, g_count.r, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT);
    }
    for (Chunk* c : g_new) if (!c->built) g_forget = true;        // (caught in a frame that was never lit)
    g_new.clear();
    if (g_forget) {
        zero(cl, 0, (u64)g_kept_used * SHAPE_STRIDE);
        for (auto& k : g_chunks) { if (k.second->tex) g_grave.push_back({g_frame + 16, k.second->tex}); delete k.second; }
        g_chunks.clear(); g_known.clear();
        g_kept_used = g_slots = 0; g_as_used = 0;
        g_forget = false;
    }
    verts_to(cl, D3D12_RESOURCE_STATE_STREAM_OUT);
    g_shapes = 0; g_used = 0; g_counter = 0; g_before.n = 0;
}
void rtx_done(ID3D12GraphicsCommandList* cl) { if (!g_ready) return; wipe(cl); g_rtx_motion = NULL; g_rtx_lost = 0; }

static M34 mul(const M34& a, const M34& b) {                      // first a, then b
    M34 o;
    for (int i = 0; i < 4; i++) for (int j = 0; j < 3; j++)
        o.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + (i == 3 ? b.m[3][j] : 0);
    return o;
}
static bool invert(const M34& a, M34* o) {
    const float(*m)[3] = a.m;
    float c[3][3];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) {
        int a1 = (j + 1) % 3, a2 = (j + 2) % 3, b1 = (i + 1) % 3, b2 = (i + 2) % 3;
        c[i][j] = m[a1][b1] * m[a2][b2] - m[a1][b2] * m[a2][b1];
    }
    float d = m[0][0] * c[0][0] + m[0][1] * c[1][0] + m[0][2] * c[2][0];
    if (!(fabsf(d) > 1e-9f)) return false;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) o->m[i][j] = c[i][j] / d;
    for (int j = 0; j < 3; j++) o->m[3][j] = -(m[3][0] * o->m[0][j] + m[3][1] * o->m[1][j] + m[3][2] * o->m[2][j]);
    return true;
}

// The sky (its city far off, mountains, clouds, stars) is modelled small and drawn around the eye itself, before all else: its matrix
// moves nothing. Taken for things of the place, it stood as a lid over the ground near the camera, and its glows lit what was there
static bool of_the_sky(const float* at) { return fabsf(at[0]) + fabsf(at[1]) + fabsf(at[2]) < 1e-3f; }
// ---------------------------------------------------------------- the draws
static const u8* cpu_of(D3D12_GPU_VIRTUAL_ADDRESS a, u64* left = NULL) {       // left: bytes from there to the buffer's end
    for (auto& u : g_uploads) if (a >= u.at && a < u.at + u.size) { if (left) *left = u.at + u.size - a; return u.cpu + (a - u.at); }
    return NULL;
}

// the port's upload memory is uncached: plain reads of it take ages, streaming ones a whole line at once
static void fetch(void* to, const u8* from, size_t n) {
    const __m128i* s = (const __m128i*)((u64)from & ~15ull);
    const size_t skip = (u64)from & 15;
    __m128i t[42];
    for (size_t i = 0; i < (skip + n + 15) / 16; i++) t[i] = _mm_stream_load_si128((__m128i*)s + i);
    memcpy(to, (u8*)t + skip, n);
}
static float big(const u8* p) { u32 v = _byteswap_ulong(*(const u32*)p); float f; memcpy(&f, &v, 4); return f; }
struct Draw { u32 n, first; int base; bool indexed; };
struct Verts { const u8 *vb, *ib; u32 at, stride; };
static const u8* vertex(const Verts& v, const Draw& d, u32 i) {    // the game's own vertex position (big-endian floats)
    u32 k = d.first + i;
    if (d.indexed) { k = *(const u32*)(v.ib + 4 * (u64)k); if (k == ~0u) return NULL; k += d.base; }
    return v.vb + (u32)(v.at + k * v.stride);
}

static char g_draws_to[512];
// a rigid draw: 1 known (nothing to catch), 2 to be kept (caught by the caller), 0 to be caught for this frame only
static int rigid(const Draw& d, u32 tris, const u8* cb, const Shape& s, u32* first) {
    AcquireSRWLockShared(&g_lock);
    const u8 *vc = g_vc ? cpu_of(g_vc) : NULL;
    u64 room = 0;
    Verts v = {g_vb ? cpu_of(g_vb, &room) : NULL, d.indexed && g_ib ? cpu_of(g_ib) : NULL, *(const u32*)cb, *(const u32*)(cb + 4)};
    auto it = g_srvs.find(g_last_src.ptr);
    ID3D12Resource* tex = it == g_srvs.end() ? NULL : it->second;
    ReleaseSRWLockShared(&g_lock);
    const u32 pos = *(const u32*)(cb + 8);                            // attribute 0: floats, at least three
    if (!vc || !v.vb || (d.indexed && !v.ib) || (*(const u32*)(cb + 40) >> 8 & 1) || (pos & 15) != 2 || (pos >> 4 & 15) < 3) return 0;   // attribute 2: a joint per vertex
    float c[8][4];
    fetch(c, vc + 256 * 16, sizeof c);                               // projection, then the matrix from its space to the view
    auto is = [](float a, float b) { return fabsf(a - b) < 1e-3f; };  // (a moving camera's matrix is off by a rounding now and then)
    if (!is(c[2][3], -1) || !is(c[3][3], 0) || !is(c[4][3], 0) || !is(c[7][3], 1) || !(c[0][0] > 0) || !(c[1][1] > 0)) return 0;
    Drawn w;
    for (int i = 0; i < 4; i++) for (int j = 0; j < 3; j++) w.mv.m[i][j] = c[4 + i][j];
    u64 key = 0xcbf29ce484222325ull;
    const u64 head[4] = {d.n | (u64)g_topo << 32, (u64)g_pipe->so, (u64)tex, s.flags};
    key = fnv(head, sizeof head, key);
    // what has bent and turned for a hundred frames is looked at once in 16 from then on: every look reads slow memory
    static struct { u64 head; u32 misses; } restless[4096];
    auto& r = restless[key & 4095];
    if (r.head != key) r = {key, 0};
    if (r.misses > 100 && ((g_frame ^ key >> 12) & 15)) return 0;
    // the six corners that tell a piece: which they are is remembered (index lists do not change; read anew for every draw they took a tenth of the
    // port's drawing thread). An outdated one gives another key, and never reads past the buffer
    static struct { const u8* ib; u32 n; int base; u32 k[6]; } corners[8192];
    const u32 at[6] = {0u, 1u, 2u, d.n / 3, d.n / 2, d.n - 1};
    u32 ks[6];
    if (d.indexed) {
        const u8* ib = v.ib + 4 * (u64)d.first;
        auto& c_ = corners[((u64)ib >> 3 ^ d.n * 31u) & 8191];
        if (c_.ib != ib || c_.n != d.n || c_.base != d.base) {
            c_ = {ib, d.n, d.base};
            for (int i = 0; i < 6; i++) { u32 x; fetch(&x, ib + 4 * (u64)at[i], 4); c_.k[i] = x == ~0u ? x : x + d.base; }
        }
        memcpy(ks, c_.k, sizeof ks);
    } else for (int i = 0; i < 6; i++) ks[i] = d.first + at[i];
    for (u32 x : ks) if (x != ~0u) {
        const u32 o = v.at + x * v.stride;
        if ((u64)o + 12 > room) { corners[((u64)(v.ib + 4 * (u64)d.first) >> 3 ^ d.n * 31u) & 8191].ib = NULL; return 0; }
        u8 b[12];
        fetch(b, v.vb + o, 12);
        key = fnv(b, 12, key);
    }
    auto k = g_chunks.find(key);
    if (k != g_chunks.end()) { r.misses = 0; w.c = k->second; g_drawn.push_back(w); return 1; }
    if (g_known.size() > 20000) for (auto i = g_known.begin(); i != g_known.end();) if (i->second.last + 64 < g_frame) i = g_known.erase(i); else ++i;      // (each new pose of what bends left one behind for good)
    Known& seen = g_known[key];
    if (seen.last && seen.last + 20 >= g_frame) r.misses = 0; else r.misses++;
    if (seen.last != g_frame) { seen.times = seen.last + 3 >= g_frame ? seen.times + 1 : 1; seen.last = g_frame; }
    if (seen.times < 4 || g_new.size() >= LEARN || g_slots >= KEPT_SHAPES || g_kept_used + tris * 3 > KEPT_VERTS) return 0;
    M34 back, raw = {{{1 / c[0][0], 0, 0}, {0, 1 / c[1][1], 0}, {0, 0, -1}, {0, 0, 0}}};
    if (!invert(w.mv, &back)) return 0;
    Chunk* n = new Chunk();
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (u32 i = 0, step = d.n / 96 + 1; i < d.n; i += step)
        if (const u8* p = vertex(v, d, i)) for (int j = 0; j < 3; j++) { float f = big(p + 4 * j); if (f < lo[j]) lo[j] = f; if (f > hi[j]) hi[j] = f; }
    for (int j = 0; j < 3; j++) { n->mid[j] = (lo[j] + hi[j]) / 2; n->half[j] = (hi[j] - lo[j]) / 2; n->radius += (hi[j] - lo[j]) * (hi[j] - lo[j]) / 4; }
    n->radius = sqrtf(n->radius);
    n->from = mul(raw, back);
    n->first = g_kept_used; n->verts = tris * 3; n->slot = g_slots++;
    n->tex = tex;
    if (tex) tex->AddRef();
    g_kept_used += n->verts;
    *first = n->first;
    Shape t = s;
    t.first = n->first; t.tex = KEPT_AT + n->slot;
    ((Shape*)g_table_at)[n->slot] = t;
    g_dev->CopyDescriptorsSimple(1, {g_rtx_heap.ptr + (SIZE_T)t.tex * g_rtx_inc}, g_last_src, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    g_chunks[key] = n;
    g_new.push_back(n);
    if (g_draws_to[0]) mlog("piece %u: n %u tex %p flags %u ref %.3f half %.0f %.0f %.0f\n", n->slot, d.n, (void*)tex, s.flags, s.alpha_ref, n->half[0], n->half[1], n->half[2]);
    w.c = n;
    g_drawn.push_back(w);
    return 2;
}

// true: the caller issues its draw once more into the buffer, then calls caught()
static bool catch_draw(ID3D12GraphicsCommandList* cl, const Draw& d) {
    if (!g_pipe || !g_pipe->so || !g_rtx_want || !g_ready || !g_rtx_heap.ptr) return false;
    const u32 n = d.n, tris = g_topo == D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST ? n / 3 : g_topo == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP && n > 2 ? n - 2 : 0;
    if (!tris || g_counter >= COUNTERS) return false;
    const bool cover = g_pipe->kind == 3;
    if (cover && (n != g_before.n || g_before.shape < 0)) return false;
    const int under = g_before.shape;
    if (g_pipe->kind == 1) g_before = {n, -1}; else if (cover) g_before.n = 0;
    Shape s = {};
    s.uv_x = s.uv_y = 1;
    if (g_pipe->kind == 2) s.flags = 2;
    if (g_pipe->mixed) s.flags = 8;
    AcquireSRWLockShared(&g_lock);
    const u8* from = g_draw_cb ? cpu_of(g_draw_cb) : NULL;                 // the port's DrawCB
    ReleaseSRWLockShared(&g_lock);
    static u8 cb[608];
    if (!from) return false;
    if (g_pipe->kind == 2) {
        AcquireSRWLockShared(&g_lock);
        const u8* vc = g_vc ? cpu_of(g_vc) : NULL;
        ReleaseSRWLockShared(&g_lock);
        float at[4] = {1};
        if (vc) fetch(at, vc + (256 + 7) * 16, sizeof at);
        if (of_the_sky(at)) return false;
    }
    fetch(cb, from, sizeof cb);                                          // (once: the memory is slow to read)
    u32 func = *(const u32*)(cb + 564);                                   // misc.y: the alpha test (GL names; 0 and 0x207: all pass)
    if (func && func != 0x207) { s.flags |= 1; s.alpha_ref = *(const float*)(cb + 576); }
    s.uv_x = *(const float*)(cb + 592); s.uv_y = *(const float*)(cb + 596);
    u32 first = 0;
    int kept = g_pipe->kind != 2 ? rigid(d, tris, cb, s, &first) : 0;
    if (cover && kept) g_shape[under].flags = (g_shape[under].flags & ~4u) | 32;
    if (kept == 1 || (cover && !kept)) return false;
    if (!kept) {
        if (g_shapes == MAX_SHAPES || g_used + tris * 3 > DYN_VERTS) { g_rtx_lost++; return false; }
        if (g_pipe->kind == 1) s.flags |= 4;                              // (a body, most likely)
        if (g_pipe->kind == 1) g_before.shape = g_shapes;
        s.first = first = KEPT_VERTS + g_used;
        g_shape[g_shapes] = s;
        g_shape_tex[g_shapes] = g_last_src;
        g_shape_verts[g_shapes++] = tris * 3;
        g_used += tris * 3;
    }
    verts_to(cl, D3D12_RESOURCE_STATE_STREAM_OUT);
    D3D12_STREAM_OUTPUT_BUFFER_VIEW v = {g_verts.r->GetGPUVirtualAddress() + (u64)first * SHAPE_STRIDE, (u64)tris * 3 * SHAPE_STRIDE, g_count.r->GetGPUVirtualAddress() + 4 * g_counter++};
    cl->SOSetTargets(0, 1, &v);
    r_setpipe(cl, g_pipe->so);
    return true;
}
static void caught(ID3D12GraphicsCommandList* cl) { cl->SOSetTargets(0, 1, NULL); r_setpipe(cl, g_pso); }

// a test aid (GOWC_DRAWS=file): every draw of one frame as a line of text, written anew every 300 frames
struct Info { u32 vs, ps, rts, blend, src, dst, depth, write, func, cull; };
static std::unordered_map<ID3D12PipelineState*, Info> g_info;
static FILE* g_draws_f; static u64 g_draws_at; static int g_draws_n;
static void tell_draw(const Draw& d) {
    if (!g_draws_to[0]) return;
    if (g_frame % 300 == 0 && g_draws_at != g_frame) { if (g_draws_f) fclose(g_draws_f); fopen_s(&g_draws_f, g_draws_to, "w"); g_draws_at = g_frame; g_draws_n = 0; }
    if (!g_draws_f) return;
    if (g_frame != g_draws_at) { fclose(g_draws_f); g_draws_f = NULL; return; }
    AcquireSRWLockShared(&g_lock);
    const u8 *cb = g_draw_cb ? cpu_of(g_draw_cb) : NULL, *vc = g_vc ? cpu_of(g_vc) : NULL;
    auto t = g_srvs.find(g_last_src.ptr);
    ID3D12Resource* tex = t == g_srvs.end() ? NULL : t->second;
    auto i = g_info.find(g_pso);
    const Info p = i == g_info.end() ? Info{} : i->second;
    ReleaseSRWLockShared(&g_lock);
    float c[8][4] = {}; u32 w[152] = {};
    if (vc) fetch(c, vc + 256 * 16, sizeof c);
    if (cb) fetch(w, cb, sizeof w);
    D3D12_RESOURCE_DESC r = {};
    if (tex) r = tex->GetDesc();
    fprintf(g_draws_f, "%d n %u topo %d vs %08x ps %08x rts %u blend %u %u>%u depth %u write %u func %u cull %u tex %p %ux%u f%d atest %x ref %.3f at %.0f %.0f %.0f attr %x %x %x %x caught %d fake %d\n", g_draws_n++, d.n, g_topo, p.vs, p.ps, p.rts, p.blend, p.src, p.dst,
            p.depth, p.write, p.func, p.cull, (void*)tex, (u32)r.Width, r.Height, r.Format, w[141], *(float*)&w[144], c[7][0], c[7][1], c[7][2], w[2], w[4], w[6], w[10], g_pipe ? g_pipe->kind + 10 * g_pipe->mixed : 0, g_fake_shadow);
}

// The game's fog and its drifting dust: single sheets over the whole picture, drawn when ours is finished, in the colour of the
// story's hour. At another hour (graphics.cpp, the clock) they were a grey pane before the new sky; our own air takes their place
bool g_rtx_no_veil;
static bool veil(UINT n) {
    if (!g_rtx_no_veil || n != 4 || g_topo != D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP || !g_rtx_want) return false;
    AcquireSRWLockShared(&g_lock); const bool is = g_veils.count(g_pso) != 0; ReleaseSRWLockShared(&g_lock);
    return is;
}
static void STDMETHODCALLTYPE h_draw(ID3D12GraphicsCommandList* cl, UINT n, UINT inst, UINT first, UINT fi) {
    if ((g_fake_shadow && g_rtx_want) || veil(n)) return;
    r_draw(cl, n, inst, first, fi);
    tell_draw({n, first, 0, false});
    if (catch_draw(cl, {n, first, 0, false})) { r_draw(cl, n, inst, first, fi); caught(cl); }
}
static void STDMETHODCALLTYPE h_drawi(ID3D12GraphicsCommandList* cl, UINT n, UINT inst, UINT first, INT base, UINT fi) {
    if ((g_fake_shadow && g_rtx_want) || veil(n)) return;
    r_drawi(cl, n, inst, first, base, fi);
    tell_draw({n, first, base, true});
    if (catch_draw(cl, {n, first, base, true})) { r_drawi(cl, n, inst, first, base, fi); caught(cl); }
}
static void STDMETHODCALLTYPE h_ib(ID3D12GraphicsCommandList* cl, const D3D12_INDEX_BUFFER_VIEW* v) { g_ib = v && v->Format == DXGI_FORMAT_R32_UINT ? v->BufferLocation : 0; r_ib(cl, v); }
static void STDMETHODCALLTYPE h_rsrv(ID3D12GraphicsCommandList* cl, UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) { if (i == 3) g_vb = a; r_rsrv(cl, i, a); }
static void STDMETHODCALLTYPE h_topo(ID3D12GraphicsCommandList* cl, D3D12_PRIMITIVE_TOPOLOGY t) { g_topo = t; r_topo(cl, t); }
static void STDMETHODCALLTYPE h_cbv(ID3D12GraphicsCommandList* cl, UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) { if (i == 1) g_draw_cb = a; else if (i == 0) g_vc = a; r_cbv(cl, i, a); }
static void STDMETHODCALLTYPE h_setpipe(ID3D12GraphicsCommandList* cl, ID3D12PipelineState* p) {
    AcquireSRWLockShared(&g_lock);
    auto it = g_pipes.find(p);
    g_pipe = it == g_pipes.end() ? NULL : &it->second;                    // (a map's nodes stay where they are)
    g_fake_shadow = !g_shadow_pipes.empty() && g_shadow_pipes.count(p);
    ReleaseSRWLockShared(&g_lock);
    g_pso = p;
    r_setpipe(cl, p);
}
static void STDMETHODCALLTYPE h_rt(ID3D12GraphicsCommandList* cl, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* t, BOOL range, const D3D12_CPU_DESCRIPTOR_HANDLE* d) {
    if (n == 5 && !range && t) {
        AcquireSRWLockShared(&g_lock);
        auto it = g_rtvs.find(t[4].ptr);
        if (it != g_rtvs.end()) g_rtx_motion = it->second;
        ReleaseSRWLockShared(&g_lock);
    }
    r_rt(cl, n, t, range, d);
}

// ---------------------------------------------------------------- the device
static HRESULT STDMETHODCALLTYPE h_root(ID3D12Device* dev, UINT node, const void* blob, SIZE_T n, REFIID iid, void** out) {
    ID3D12RootSignatureDeserializer* de = NULL;
    ID3DBlob *b = NULL, *e = NULL;
    bool mine = false;
    if (!g_game_root && SUCCEEDED(D3D12CreateRootSignatureDeserializer(blob, n, IID_PPV_ARGS(&de)))) {
        D3D12_ROOT_SIGNATURE_DESC d = *de->GetRootSignatureDesc();
        if (d.NumParameters == 9 && d.pParameters[8].ParameterType == D3D12_ROOT_PARAMETER_TYPE_CBV) {        // the one of all the game's draws
            d.Flags |= D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT;
            mine = SUCCEEDED(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &b, &e));
        }
    }
    HRESULT hr = mine ? r_root(dev, node, b->GetBufferPointer(), b->GetBufferSize(), iid, out) : r_root(dev, node, blob, n, iid, out);
    if (mine && SUCCEEDED(hr)) { g_game_root = (ID3D12RootSignature*)*out; mlog("ray tracing: the game's root signature found\n"); }
    if (b) b->Release();
    if (e) e->Release();
    if (de) de->Release();
    return hr;
}

static HRESULT STDMETHODCALLTYPE h_pipe(ID3D12Device* dev, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d, REFIID iid, void** out) {
    HRESULT hr = r_pipe(dev, d, iid, out);
    if (SUCCEEDED(hr) && out) {
        const auto& q = d->BlendState.RenderTarget[0];
        const bool veil = d->NumRenderTargets == 1 && q.BlendEnable && d->DepthStencilState.DepthEnable && !d->DepthStencilState.DepthWriteMask &&
            ((q.SrcBlend == D3D12_BLEND_INV_DEST_ALPHA && q.DestBlend == D3D12_BLEND_ONE) || (q.SrcBlend == D3D12_BLEND_ONE && q.DestBlend == D3D12_BLEND_INV_SRC_ALPHA));
        AcquireSRWLockExclusive(&g_lock);
        if (veil) g_veils.insert((ID3D12PipelineState*)*out); else g_veils.erase((ID3D12PipelineState*)*out);
        ReleaseSRWLockExclusive(&g_lock);
    }
    if (g_draws_to[0] && SUCCEEDED(hr) && out) {
        const auto& q = d->BlendState.RenderTarget[0];
        AcquireSRWLockExclusive(&g_lock);
        g_info[(ID3D12PipelineState*)*out] = {(u32)fnv(d->VS.pShaderBytecode, d->VS.BytecodeLength), (u32)fnv(d->PS.pShaderBytecode, d->PS.BytecodeLength), d->NumRenderTargets, (u32)q.BlendEnable, (u32)q.SrcBlend, (u32)q.DestBlend,
            (u32)d->DepthStencilState.DepthEnable, (u32)d->DepthStencilState.DepthWriteMask, (u32)d->DepthStencilState.DepthFunc, (u32)d->RasterizerState.CullMode};
        ReleaseSRWLockExclusive(&g_lock);
    }
    // the game's own shadows: a rough body's shadow volume is counted into the stencil, then the ground inside is darkened.
    // Rays make real ones, so nothing is counted while they do
    const auto& z = d->DepthStencilState;
    if (SUCCEEDED(hr) && out && g_game_root && d->pRootSignature == g_game_root && z.StencilEnable && d->NumRenderTargets && !d->BlendState.RenderTarget[0].RenderTargetWriteMask &&
        z.FrontFace.StencilDepthFailOp >= D3D12_STENCIL_OP_INCR && z.BackFace.StencilDepthFailOp >= D3D12_STENCIL_OP_INCR) {
        AcquireSRWLockExclusive(&g_lock);
        g_shadow_pipes[(ID3D12PipelineState*)*out] = true;
        ReleaseSRWLockExclusive(&g_lock);
        mlog("ray tracing: the game's own shadows found\n");
        return hr;
    }
    if (FAILED(hr) || !out || !g_game_root || d->pRootSignature != g_game_root || d->NumRenderTargets != 5 || d->RTVFormats[4] != DXGI_FORMAT_R16G16B16A16_FLOAT ||
        d->PrimitiveTopologyType != D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE) return hr;
    const auto& b = d->BlendState.RenderTarget[0];
    bool writes = d->DepthStencilState.DepthEnable && d->DepthStencilState.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL;
    int kind = writes ? 1 : b.BlendEnable && b.DestBlend == D3D12_BLEND_ONE && b.BlendOp == D3D12_BLEND_OP_ADD && d->DepthStencilState.DepthEnable ? 2 : 0;
    // further layers of a surface (a shine, a tint, a shadow: added or multiplied) are no surface of their own
    if (!kind && b.BlendEnable && b.DestBlend == D3D12_BLEND_INV_SRC_ALPHA && d->DepthStencilState.DepthEnable && d->DepthStencilState.DepthFunc == D3D12_COMPARISON_FUNC_LESS_EQUAL) kind = 3;
    const bool mixed = kind != 2 && b.BlendEnable && b.DestBlend != D3D12_BLEND_ZERO;
    if (!kind || (kind == 1 && !b.RenderTargetWriteMask) || (mixed && b.DestBlend != D3D12_BLEND_INV_SRC_ALPHA)) return hr;
    u64 key = fnv(d->VS.pShaderBytecode, d->VS.BytecodeLength) ^ d->IBStripCutValue;
    AcquireSRWLockShared(&g_lock);
    auto it = g_so.find(key);
    ID3D12PipelineState* so = it == g_so.end() ? NULL : it->second;
    ReleaseSRWLockShared(&g_lock);
    if (!so) {
        static const D3D12_SO_DECLARATION_ENTRY decl[] = {{0, "SV_Position", 0, 0, 2, 0}, {0, "SV_Position", 0, 3, 1, 0}, {0, "TEXCOORD", 0, 0, 2, 0}, {0, "TEXCOORD", 1, 0, 4, 0}};     // (the game's shaders hand their colour on as the second texture coordinate; COLOR is always 0)
        static const UINT stride = SHAPE_STRIDE;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC s = {};
        s.pRootSignature = d->pRootSignature;
        s.VS = d->VS;
        s.StreamOutput = {decl, 4, &stride, 1, D3D12_SO_NO_RASTERIZED_STREAM};
        s.SampleMask = ~0u;
        s.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        s.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        s.PrimitiveTopologyType = d->PrimitiveTopologyType;
        s.IBStripCutValue = d->IBStripCutValue;
        s.SampleDesc.Count = 1;
        HRESULT h2 = r_pipe(dev, &s, IID_PPV_ARGS(&so));
        static bool said;
        if (FAILED(h2)) { so = NULL; if (!said) { said = true; mlog("ray tracing: a catching pipeline failed (%08lx)\n", h2); } }
    }
    AcquireSRWLockExclusive(&g_lock);
    g_so[key] = so;
    g_pipes[(ID3D12PipelineState*)*out] = {so, kind, mixed};
    ReleaseSRWLockExclusive(&g_lock);
    return hr;
}

static void STDMETHODCALLTYPE h_rtv(ID3D12Device* dev, ID3D12Resource* r, const D3D12_RENDER_TARGET_VIEW_DESC* d, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    r_rtv(dev, r, d, h);
    if (!r) return;
    AcquireSRWLockExclusive(&g_lock);
    if (r->GetDesc().Format == DXGI_FORMAT_R16G16B16A16_FLOAT) g_rtvs[h.ptr] = r; else g_rtvs.erase(h.ptr);
    ReleaseSRWLockExclusive(&g_lock);
}
static void STDMETHODCALLTYPE h_srv(ID3D12Device* dev, ID3D12Resource* r, const D3D12_SHADER_RESOURCE_VIEW_DESC* d, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    r_srv(dev, r, d, h);
    AcquireSRWLockExclusive(&g_lock);
    if (r) g_srvs[h.ptr] = r; else g_srvs.erase(h.ptr);
    ReleaseSRWLockExclusive(&g_lock);
}
static void STDMETHODCALLTYPE h_copy(ID3D12Device* dev, UINT nd, const D3D12_CPU_DESCRIPTOR_HANDLE* d, const UINT* dn, UINT ns, const D3D12_CPU_DESCRIPTOR_HANDLE* s, const UINT* sn, D3D12_DESCRIPTOR_HEAP_TYPE t) {
    if (t == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && nd == 1 && ns == 20) g_last_src = s[0];     // a draw's textures: the first
    r_copy(dev, nd, d, dn, ns, s, sn, t);
}
static HRESULT STDMETHODCALLTYPE h_committed(ID3D12Device* dev, const D3D12_HEAP_PROPERTIES* hp, D3D12_HEAP_FLAGS f, const D3D12_RESOURCE_DESC* d, D3D12_RESOURCE_STATES s, const D3D12_CLEAR_VALUE* c, REFIID iid, void** out) {
    HRESULT hr = r_committed(dev, hp, f, d, s, c, iid, out);
    if (SUCCEEDED(hr) && out && hp->Type == D3D12_HEAP_TYPE_UPLOAD && d->Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && d->Width >= 1 << 20) {
        ID3D12Resource* r = (ID3D12Resource*)*out;
        D3D12_RANGE none = {0, 0};
        void* p = NULL;
        if (SUCCEEDED(r->Map(0, &none, &p))) {
            AcquireSRWLockExclusive(&g_lock);
            for (size_t i = 0; i < g_uploads.size();)                     // (an address used again after a release)
                if (g_uploads[i].at < r->GetGPUVirtualAddress() + d->Width && g_uploads[i].at + g_uploads[i].size > r->GetGPUVirtualAddress()) { g_uploads[i] = g_uploads.back(); g_uploads.pop_back(); } else i++;
            g_uploads.push_back({r->GetGPUVirtualAddress(), d->Width, (u8*)p});
            ReleaseSRWLockExclusive(&g_lock);
        }
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE h_list(ID3D12Device* dev, UINT node, D3D12_COMMAND_LIST_TYPE t, ID3D12CommandAllocator* a, ID3D12PipelineState* p, REFIID iid, void** out) {
    HRESULT hr = r_list(dev, node, t, a, p, iid, out);
    if (FAILED(hr) || !out || t != D3D12_COMMAND_LIST_TYPE_DIRECT || r_draw) return hr;
    swap_fn(*out, L_DRAW, (void*)h_draw, (void**)&r_draw);
    swap_fn(*out, L_DRAWI, (void*)h_drawi, (void**)&r_drawi);
    swap_fn(*out, L_TOPO, (void*)h_topo, (void**)&r_topo);
    swap_fn(*out, L_PIPE, (void*)h_setpipe, (void**)&r_setpipe);
    swap_fn(*out, L_CBV, (void*)h_cbv, (void**)&r_cbv);
    swap_fn(*out, L_SRV, (void*)h_rsrv, (void**)&r_rsrv);
    swap_fn(*out, L_IB, (void*)h_ib, (void**)&r_ib);
    swap_fn(*out, L_RT, (void*)h_rt, (void**)&r_rt);
    return hr;
}

// gow1.exe's import of this name (modhook.c), only while the graphics option is on
HRESULT WINAPI rtx_D3D12CreateDevice(void* adapter, int level, const GUID* iid, void** out) {
    HRESULT hr = D3D12CreateDevice((IUnknown*)adapter, (D3D_FEATURE_LEVEL)level, *iid, out);
    if (FAILED(hr) || !out || !*out || g_dev) return hr;
    ID3D12Device* dev = (ID3D12Device*)*out;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o = {};
    D3D12_FEATURE_DATA_SHADER_MODEL sm = {D3D_SHADER_MODEL_6_5};
    dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o, sizeof o);
    if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof sm))) sm.HighestShaderModel = D3D_SHADER_MODEL_5_1;
    mlog("ray tracing: tier %d, shader model %x\n", o.RaytracingTier, sm.HighestShaderModel);
    if (o.RaytracingTier < D3D12_RAYTRACING_TIER_1_1 || sm.HighestShaderModel < D3D_SHADER_MODEL_6_5 || FAILED(dev->QueryInterface(IID_PPV_ARGS(&g_dev)))) return hr;
    GetEnvironmentVariableA("GOWC_DRAWS", g_draws_to, sizeof g_draws_to);
    swap_fn(dev, D_PIPE, (void*)h_pipe, (void**)&r_pipe);
    swap_fn(dev, D_LIST, (void*)h_list, (void**)&r_list);
    swap_fn(dev, D_ROOT, (void*)h_root, (void**)&r_root);
    swap_fn(dev, D_SRV, (void*)h_srv, (void**)&r_srv);
    swap_fn(dev, D_RTV, (void*)h_rtv, (void**)&r_rtv);
    swap_fn(dev, D_COPY, (void*)h_copy, (void**)&r_copy);
    swap_fn(dev, D_COMMITTED, (void*)h_committed, (void**)&r_committed);
    return hr;
}

// the big buffers, only once the game draws its scenes: made while it starts, its first frames sometimes never came back from the card
void rtx_setup() {
    if (g_ready || !g_dev || !r_draw) return;
    g_ready = make(&g_verts, (u64)(KEPT_VERTS + DYN_VERTS) * SHAPE_STRIDE, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, false) &&
              make(&g_count, 4 * COUNTERS, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_STREAM_OUT, false) &&
              make(&g_zero, 8 << 20, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, false) &&
              make(&g_kept_as, KEPT_BYTES, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, true) &&
              make(&g_table, sizeof(Shape) * (KEPT_SHAPES + RING * MAX_SHAPES), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, false) &&
              make(&g_up, sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * (MAX_PLACES + 2) * RING, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, false) &&
              make(&g_cover, 8 * KEPT_SHAPES, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, true) &&
              make(&g_back, 8 * KEPT_SHAPES, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, false) && SUCCEEDED(g_back.r->Map(0, NULL, (void**)&g_back_at)) &&
              SUCCEEDED(g_table.r->Map(0, NULL, (void**)&g_table_at)) && SUCCEEDED(g_up.r->Map(0, NULL, (void**)&g_up_at));
    mlog("ray tracing: %s\n", g_ready ? "buffers ready" : "no buffers, off");
}

// ---------------------------------------------------------------- the acceleration structure
bool rtx_ready() { return g_ready && g_game_root; }
D3D12_CPU_DESCRIPTOR_HANDLE g_rtx_heap;
UINT g_rtx_inc;

static bool same(const M34& a, const M34& b) {
    for (int i = 0; i < 4; i++) for (int j = 0; j < 3; j++) if (fabsf(a.m[i][j] - b.m[i][j]) > (i == 3 ? 0.6f : 0.012f)) return false;
    return true;
}
static void instance(D3D12_RAYTRACING_INSTANCE_DESC* i, const Chunk* c, const M34& mv, const Eye& e, bool unseen) {   // mv: from its space to the view
    static const M34 flip = {{{1, 0, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 0}}};
    M34 t = mul(mul(c->from, mv), flip);
    memset(i, 0, sizeof *i);
    for (int a = 0; a < 3; a++) for (int b = 0; b < 4; b++) i->Transform[a][b] = t.m[b][a];
    i->InstanceID = c->slot;
    i->InstanceContributionToHitGroupIndex = unseen;                      // (read by the shaders: rtx.hlsl gone)
    // the dome with the clouds on it stands in no light's way
    float at2 = 0, sc = 0;
    for (int j = 0; j < 3; j++) { float v = c->mid[0] * mv.m[0][j] + c->mid[1] * mv.m[1][j] + c->mid[2] * mv.m[2][j] + mv.m[3][j]; at2 += v * v; sc += mv.m[0][j] * mv.m[0][j]; }
    const float rad2 = c->radius * c->radius * sc;
    // 16: a blended layer without holes (dirt, moss, decals). Only the rays that find what a pixel shows look at those
    // (rtx.hlsl solid() lets no other ray stop at them); left out of the others, those rays do not stop at each layer to read its texture
    const u32 f = ((const Shape*)g_table_at)[c->slot].flags;
    // (some are small bowls carried along with the camera, modelled round their own middle: as a solid thing one is a lid over everything near)
    const bool bowl = rad2 > 300.f * 300 && at2 < rad2 * 0.15f && fabsf(c->mid[0]) + fabsf(c->mid[2]) < 0.04f * c->radius;
    // but what lies below the camera from end to end is ground, however large and round: taken for sky, floors with a ring or an emblem
    // in them were painted over with clouds, and let the light through
    float top = 0;
    for (int j = 0; j < 4; j++) {
        const float y = mv.m[j][0] * e.right[1] + mv.m[j][1] * e.up[1] - mv.m[j][2] * e.fwd[1];      // (this axis' share of the height in the world, above the camera)
        top += j == 3 ? y : c->mid[j] * y + c->half[j] * fabsf(y);
    }
    i->InstanceMask = of_the_sky(mv.m[3]) || (top > 0 && (bowl || (rad2 > 900.f * 900 && at2 < rad2 * 0.8f))) ? 4 : (f & 8) && !(f & 5) ? 16 : 1;
    i->Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
    if (c->full && i->InstanceMask == 1) i->Flags |= D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE;
    i->AccelerationStructure = c->as;
}

// where everything stands: what was drawn now, and what was drawn before and is out of sight
static u32 settle(D3D12_RAYTRACING_INSTANCE_DESC* out, u32 max, const Eye& e) {
    const M34 view = {{{e.right[0], e.up[0], -e.fwd[0]}, {e.right[1], e.up[1], -e.fwd[1]}, {e.right[2], e.up[2], -e.fwd[2]},
                       {-(e.pos[0] * e.right[0] + e.pos[1] * e.right[1] + e.pos[2] * e.right[2]), -(e.pos[0] * e.up[0] + e.pos[1] * e.up[1] + e.pos[2] * e.up[2]),
                        e.pos[0] * e.fwd[0] + e.pos[1] * e.fwd[1] + e.pos[2] * e.fwd[2]}}};
    M34 back;
    u32 n = 0;
    g_rtx_unseen = 0;
    if (!invert(view, &back)) return 0;
    static std::vector<std::pair<Chunk*, M34>> moved;
    moved.clear();
    for (auto& d : g_drawn) {
        if (!d.c->built) continue;
        if (n < max) instance(&out[n++], d.c, d.mv, e, false);
        if (of_the_sky(d.mv.m[3])) continue;
        M34 w = mul(d.mv, back);
        bool found = false;
        for (auto& p : d.c->places) if (p.seen != g_frame && same(p.world, w)) { p.seen = g_frame; p.stable++; found = true; break; }
        if (!found) moved.push_back({d.c, w});
    }
    for (auto& m : moved) {                                               // a thing that moves takes its old place with it
        Place* to = NULL;
        for (auto& p : m.first->places) if (p.seen + 1 == g_frame) { to = &p; break; }
        if (!to) { m.first->places.push_back({}); to = &m.first->places.back(); }
        *to = {m.second, 0, g_frame};
    }
    for (auto& k : g_chunks) {
        Chunk* c = k.second;
        for (size_t i = 0; i < c->places.size();) {
            Place& p = c->places[i];
            bool gone = false;
            if (p.seen != g_frame) {
                if (p.stable < 12) gone = p.seen + 2 < g_frame;
                else {
                    float v[3], mid[3], size = 0;
                    for (int j = 0; j < 3; j++) { mid[j] = c->mid[0] * p.world.m[0][j] + c->mid[1] * p.world.m[1][j] + c->mid[2] * p.world.m[2][j] + p.world.m[3][j]; size += p.world.m[0][j] * p.world.m[0][j]; }
                    for (int j = 0; j < 3; j++) v[j] = mid[0] * view.m[0][j] + mid[1] * view.m[1][j] + mid[2] * view.m[2][j] + view.m[3][j];
                    float z = -v[2], rad = c->radius * sqrtf(size);
                    // in plain view and yet not drawn: broken, opened, behind a wall, or taken away by the game for the camera (a wall or
                    // roof between it and the hero). Not there, as long as we look. In view: its middle on screen; or, close to the camera
                    // (where the game takes walls away for it), any part of it, or such a culled wall whose middle was off screen still cast a
                    // shadow with no caster to be seen. Any part anywhere (as tried in step 2) dropped walls and roofs just off screen too, and
                    // light and reflections went through where they stood
                    const float sx = sqrtf(1 + e.tan_x * e.tan_x), sy = sqrtf(1 + e.tan_y * e.tan_y), r_in = rad * 0.7f;   // (0.7: a sphere is loose around a wall)
                    const bool middle = z > 10 && fabsf(v[0]) < z * e.tan_x * 0.95f && fabsf(v[1]) < z * e.tan_y * 0.95f;
                    const bool part = z + r_in > 10 && (fabsf(v[0]) - z * e.tan_x) / sx < r_in && (fabsf(v[1]) - z * e.tan_y) / sy < r_in;
                    bool looked = middle || (part && z - rad < 400);
                    if (looked) gone = p.seen + 900 < g_frame && z < 1500;
                    else if (n < max && v[0] * v[0] + v[1] * v[1] + v[2] * v[2] < (5000 + rad) * (5000 + rad)) { instance(&out[n++], c, mul(p.world, view), e, true); g_rtx_unseen++; }
                }
            }
            if (gone) { p = c->places.back(); c->places.pop_back(); } else i++;
        }
    }
    return n;
}

void rtx_normals(const void* code, size_t n) {
    if (g_cs || !g_ready) return;
    D3D12_ROOT_PARAMETER p[5] = {};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[0].Constants = {0, 0, 8};
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    p[2].ParameterType = p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV; p[3].Descriptor.ShaderRegister = 1;
    D3D12_DESCRIPTOR_RANGE pic = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 0};
    p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[4].DescriptorTable = {1, &pic};
    D3D12_ROOT_SIGNATURE_DESC rd = {5, p, 0, NULL, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ID3DBlob *b = NULL, *e = NULL;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &b, &e))) return;
    D3D12_COMPUTE_PIPELINE_STATE_DESC d = {};
    ID3D12PipelineState* cs = NULL;
    HRESULT hr = r_root(g_dev, 0, b->GetBufferPointer(), b->GetBufferSize(), IID_PPV_ARGS(&g_cs_root));
    b->Release();
    d.pRootSignature = g_cs_root; d.CS = {code, n};
    if (SUCCEEDED(hr)) hr = g_dev->CreateComputePipelineState(&d, IID_PPV_ARGS(&cs));
    if (SUCCEEDED(hr) && make(&g_norms, 4ull * (KEPT_VERTS + DYN_VERTS), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, true) &&
        make(&g_hash, 262144 * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, true)) g_cs = cs;
    else mlog("ray tracing: no smooth surfaces (%08lx)\n", hr);
}
// the corners' directions of a run of caught vertices
static void find_normals(ID3D12GraphicsCommandList* cl, const Eye& eye, u32 first, u32 count, float lo, float hi) {
    struct { u32 mode, first, pad[2]; float tan_x, tan_y, lo, hi; } c = {0, first, {}, eye.tan_x, eye.tan_y, lo, hi};
    for (; c.mode < 3; c.mode++) {
        cl->SetComputeRoot32BitConstants(0, 8, &c, 0);
        cl->Dispatch(c.mode ? (count / 3 + 63) / 64 : 262144 / 64, 1, 1);
        barrier(cl, g_hash.r, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
}

int rtx_build(ID3D12GraphicsCommandList* list, const Eye& eye, u32 dyn_at, u64 frame) {
    g_frame = frame;
    for (size_t i = 0; i < g_grave.size();)
        if (g_grave[i].at <= frame) { g_grave[i].r->Release(); g_grave[i] = g_grave.back(); g_grave.pop_back(); } else i++;
    ID3D12GraphicsCommandList4* cl;
    if ((!g_shapes && g_drawn.empty()) || FAILED(list->QueryInterface(IID_PPV_ARGS(&cl)))) return 0;
    cl->Release();          // (the port's list outlives the frame)
    static D3D12_RAYTRACING_GEOMETRY_DESC geo[2][MAX_SHAPES], kept[LEARN];
    static D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC b[LEARN + 3];
    const D3D12_GPU_VIRTUAL_ADDRESS verts = g_verts.r->GetGPUVirtualAddress();
    const u32 table = KEPT_SHAPES + (u32)(frame % RING) * MAX_SHAPES;       // this frame's part of the shapes
    Shape* shapes = (Shape*)g_table_at + table;
    int n[2] = {}, out = 0, nb = 0;
    u64 scratch = 0;
    auto describe = [&](D3D12_RAYTRACING_GEOMETRY_DESC* g, u32 first, u32 count, u32 flags) {
        memset(g, 0, sizeof *g);
        g->Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        g->Flags = flags & 11 ? D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        g->Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        g->Triangles.VertexCount = count;
        g->Triangles.VertexBuffer = {verts + (u64)first * SHAPE_STRIDE, SHAPE_STRIDE};
    };
    auto plan = [&](const D3D12_RAYTRACING_GEOMETRY_DESC* g, u32 count, bool top, bool fast_trace) {
        auto& d = b[nb];
        memset(&d, 0, sizeof d);
        d.Inputs.Type = top ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        d.Inputs.Flags = fast_trace ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        d.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        d.Inputs.NumDescs = count;
        if (!top) d.Inputs.pGeometryDescs = g;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {};
        g_dev->GetRaytracingAccelerationStructurePrebuildInfo(&d.Inputs, &info);
        d.ScratchAccelerationStructureData = scratch;
        scratch += (info.ScratchDataSizeInBytes + 255) & ~255ull;
        nb++;
        return (info.ResultDataMaxSizeInBytes + 255) & ~255ull;
    };
    // the new pieces for the memory
    g_rtx_kept = (u32)g_chunks.size();
    int nk = 0;
    for (Chunk* c : g_new) {
        describe(&kept[nk], c->first, c->verts, ((Shape*)g_table_at)[c->slot].flags);
        u64 size = plan(&kept[nk], 1, false, true);
        if (g_as_used + size > KEPT_BYTES) { nb--; g_forget = true; mlog("ray tracing: memory full (structures %llu MB), starting over\n", g_as_used >> 20); break; }       // full: start over after this frame
        c->as = b[nb - 1].DestAccelerationStructureData = g_kept_as.r->GetGPUVirtualAddress() + g_as_used;
        g_as_used += size;
        c->built = true;
        nk++;
    }
    if (g_slots >= KEPT_SHAPES || g_kept_used + 60000 > KEPT_VERTS) { g_forget = true; mlog("ray tracing: memory full (%u shapes, %u verts), starting over\n", g_slots, g_kept_used); }
    // this frame's own: the solid shapes first, then the glows
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < g_shapes; i++) {
            if ((g_shape[i].flags >> 1 & 1) != (u32)k) continue;
            describe(&geo[k][n[k]++], g_shape[i].first, g_shape_verts[i], g_shape[i].flags);
            g_shape[i].tex = dyn_at + out;
            if (g_shape_tex[i].ptr) g_dev->CopyDescriptorsSimple(1, {g_rtx_heap.ptr + (SIZE_T)(dyn_at + out) * g_rtx_inc}, g_shape_tex[i], D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            shapes[out++] = g_shape[i];
        }
    g_rtx_tris = g_used / 3; g_rtx_solid = n[0]; g_rtx_glow = n[1];
    for (int k = 0; k < 2; k++) {
        if (!n[k]) continue;
        u64 size = plan(geo[k], n[k], false, false);
        if (!make(&g_blas[k], size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, true)) return 0;
        b[nb - 1].DestAccelerationStructureData = g_blas[k].r->GetGPUVirtualAddress();
    }
    const u64 part = sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * (MAX_PLACES + 2) * (frame % RING);
    static D3D12_RAYTRACING_INSTANCE_DESC inst[MAX_PLACES + 2];
    static u32 full, seen_;
    if (g_chunks.empty()) full = seen_ = 0;
    for (auto& k : g_chunks) {
        Chunk* c = k.second;
        if (!c->asked || c->asked + 16 > frame) continue;
        const Shape& s = ((const Shape*)g_table_at)[c->slot];
        const float va = 1 - g_back_at[c->slot * 2] / 65535.f, ta = 1 - g_back_at[c->slot * 2 + 1] / 65535.f, need = s.alpha_ref > 0.93f ? s.alpha_ref : 0.93f;
        c->full = (s.flags & 8 ? va * ta : ta) > need;
        c->asked = 0;
        full += c->full;
        if (++seen_ % 100 == 0) mlog("ray tracing: %u of %u pieces are solid all over\n", full, seen_);
    }
    u32 ni = settle(inst, MAX_PLACES, eye);
    g_rtx_places = ni;
    for (int k = 0; k < 2; k++) {
        if (!n[k]) continue;
        auto& i = inst[ni++];
        memset(&i, 0, sizeof i);
        i.Transform[0][0] = eye.tan_x; i.Transform[1][1] = eye.tan_y; i.Transform[2][2] = 1;
        i.InstanceID = table + (k ? n[0] : 0);                               // its first shape
        i.InstanceMask = k ? 2 : 1 | 8;                                     // (8: what moves)
        i.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
        i.AccelerationStructure = g_blas[k].r->GetGPUVirtualAddress();
    }
    if (!ni) return 0;
    memcpy(g_up_at + part, inst, sizeof inst[0] * ni);
    u64 size = plan(NULL, ni, true, true);
    b[nb - 1].Inputs.InstanceDescs = g_up.r->GetGPUVirtualAddress() + part;
    if (!make(&g_tlas, size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, true) ||
        !make(&g_scratch, scratch, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, true) ||
        !make(&g_cells, 16u << 20, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, true)) return 0;
    g_rtx_cells = g_cells.r->GetGPUVirtualAddress();
    b[nb - 1].DestAccelerationStructureData = g_tlas.r->GetGPUVirtualAddress();
    verts_to(cl, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    g_rtx_norms = 0;
    if (g_cs) {
        static bool used;
        barrier(cl, g_norms.r, used ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (!used) barrier(cl, g_hash.r, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        used = true;
        cl->SetComputeRootSignature(g_cs_root);
        r_setpipe(cl, g_cs);
        cl->SetComputeRootShaderResourceView(1, verts);
        cl->SetComputeRootUnorderedAccessView(2, g_hash.r->GetGPUVirtualAddress());
        cl->SetComputeRootUnorderedAccessView(3, g_norms.r->GetGPUVirtualAddress());
        cl->SetDescriptorHeaps(1, &g_rtx_srv);
        const D3D12_GPU_DESCRIPTOR_HANDLE pics = g_rtx_srv->GetGPUDescriptorHandleForHeapStart();
        cl->SetComputeRootDescriptorTable(4, pics);
        if (!g_new.empty()) find_normals(cl, eye, g_new[0]->first, g_kept_used - g_new[0]->first, 0.74f, 0.86f);      // walls keep their edges, columns lose theirs
        if (g_used) find_normals(cl, eye, KEPT_VERTS, g_used, 0.1f, 0.5f);                                            // bodies are round all over
        {                                                           // have the new pieces holes? (read back 16 frames later; two a frame, or a new area makes the picture stick)
            cl->SetComputeRootUnorderedAccessView(2, g_cover.r->GetGPUVirtualAddress());
            int todo = 2;
            for (auto& k : g_chunks) {
                Chunk* c = k.second;
                if (c->looked || !c->built) continue;
                if (!todo) break;
                c->looked = true;
                if (!c->tex) continue;
                const D3D12_RESOURCE_DESC t = c->tex->GetDesc();
                if (t.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || t.DepthOrArraySize != 1) continue;
                cl->SetComputeRootDescriptorTable(4, {pics.ptr + (u64)(KEPT_AT + c->slot) * g_rtx_inc});
                u32 q[8] = {3, c->first, c->slot, c->verts / 3};
                for (; q[0] < 6; q[0]++) {
                    cl->SetComputeRoot32BitConstants(0, 8, q, 0);
                    cl->Dispatch(q[0] == 3 ? 1 : q[0] == 4 ? (q[3] + 63) / 64 : (UINT)(t.Width + 63) / 64, q[0] == 5 ? t.Height : 1, 1);
                    barrier(cl, g_cover.r, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                }
                c->asked = frame;
                todo--;
                const u64 at = 8ull * c->slot;
                barrier(cl, g_cover.r, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
                cl->CopyBufferRegion(g_back.r, at, g_cover.r, at, 8);
                barrier(cl, g_cover.r, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
        }
        barrier(cl, g_norms.r, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        g_rtx_norms = g_norms.r->GetGPUVirtualAddress();
    }
    D3D12_RESOURCE_BARRIER all = {D3D12_RESOURCE_BARRIER_TYPE_UAV};       // (of every buffer: the frames before are done with them)
    cl->ResourceBarrier(1, &all);
    for (int k = 0; k < nb; k++) {
        b[k].ScratchAccelerationStructureData += g_scratch.r->GetGPUVirtualAddress();
        if (k == nb - 1) cl->ResourceBarrier(1, &all);
        cl->BuildRaytracingAccelerationStructure(&b[k], 0, NULL);
    }
    cl->ResourceBarrier(1, &all);
    g_rtx_tlas = g_tlas.r->GetGPUVirtualAddress(); g_rtx_shapes = g_table.r->GetGPUVirtualAddress(); g_rtx_verts = verts;
    return (int)ni;
}
