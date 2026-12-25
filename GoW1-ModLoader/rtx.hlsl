// The rays of the modern graphics option, for cards with hardware ray tracing (DXR 1.1). build.bat compiles this file to
// rtx_vs.cso and rtx_ps.cso; a running game picks up new ones.
// What they are shot at: the triangles the game draws, and those it drew before that are now out of sight (src/rtx.cpp),
// in camera space, each with its texture.
#include "shared.hlsl"

struct Shape { uint first, flags; float alpha_ref; uint tex; float2 uv; uint2 pad2; };
struct Light { float3 pos; float range; float3 color; float size; };
RaytracingAccelerationStructure scene : register(t0, space1);
StructuredBuffer<Shape> shapes : register(t1, space1);
ByteAddressBuffer verts : register(t2, space1);
StructuredBuffer<Light> lamps : register(t3, space1);
ByteAddressBuffer norms : register(t4, space1);      // the direction at each corner (normals.hlsl)
Texture2D<float4> tex[] : register(t0, space2);
#define TEX(s) tex[NonUniformResourceIndex((s).tex)]
#define STRIDE 36
#define SOLID 1
#define LAYER 16        // blended layers without holes: only for what a pixel shows (rtx.cpp instance)
#define GLOW 2
#define MOVING 8

// ---------------------------------------------------------------- chance
static uint g_seed;
float rnd() { g_seed = g_seed * 747796405u + 2891336453u; uint w = ((g_seed >> ((g_seed >> 28u) + 4u)) ^ g_seed) * 277803737u; return ((w >> 22u) ^ w) * 2.3283064e-10; }
void frame_of(float3 n, out float3 a, out float3 b) {
    float s = n.z >= 0 ? 1 : -1, q = -1 / (s + n.z), r = n.x * n.y * q;
    a = float3(1 + s * n.x * n.x * q, s * r, -s * n.x); b = float3(r, s + n.y * n.y * q, -n.y);
}
float3 around(float3 n, float power) {             // 1: as a matt surface scatters; higher: closer to n
    float3 a, b;
    frame_of(n, a, b);
    float u = 6.2831853 * rnd(), c = pow(rnd(), 1 / (1 + power)), s = sqrt(saturate(1 - c * c));
    return normalize(a * cos(u) * s + b * sin(u) * s + n * c);
}
float3 in_ball() { return around(float3(0, 0, 1), 0) * (rnd() < 0.5 ? -1 : 1) * pow(rnd(), 1.0 / 3); }

// ---------------------------------------------------------------- triangles
struct Vert { float3 p; float2 uv; float4 c; };
Vert vert(uint i) {
    Vert v;
    float4 a = asfloat(verts.Load4(i * STRIDE)), b = asfloat(verts.Load4(i * STRIDE + 16));
    v.p = a.xyz; v.uv = float2(a.w, b.x); v.c = float4(b.yzw, asfloat(verts.Load(i * STRIDE + 32)));
    return v;
}
float4 texel(uint shape, uint prim, float2 bc, float lod_) {       // the texture there, without the vertex colour
    Shape s = shapes[shape];
    uint i = s.first + prim * 3;
    float3 w = float3(1 - bc.x - bc.y, bc);
    float2 uv = asfloat(verts.Load2(i * STRIDE + 12)) * w.x + asfloat(verts.Load2((i + 1) * STRIDE + 12)) * w.y + asfloat(verts.Load2((i + 2) * STRIDE + 12)) * w.z;
    return TEX(s).SampleLevel(wrap, uv * s.uv, lod_);
}

static float g_full = 0.5;                                      // how much a layer must cover to count
static bool g_any = false;                                      // any layer counts, however thin (for a pixel whose surface was not found otherwise)
static float g_cut = 2;                                         // how small a picture of the texture holes are looked up in (0: the full one, for what a pixel shows)
// a layer this ray never stops at, whatever its texture says (decided before the texture is read)
#define NEAR_BY 60.0
bool passes(uint shape, float t) {
    uint f = shapes[shape].flags;
    return !g_any && (f & 8) && g_full < 0.6 && (((f & 36) == 0 && (t < NEAR_BY || (f & 1) == 0)) || t < 1.5);
}
bool solid(uint shape, uint prim, float2 bc, float a, float t) {         // is there something at that point of a shape with holes?
    Shape s = shapes[shape];
    if (s.flags & 8) {
        if (passes(shape, t)) return false;                                         // dirt and moss laid over the ground: it often floats a little above it, and would be a lid; or laid over the very surface the ray left
        uint i = (s.first + prim * 3) * STRIDE + 32;
        const float va = asfloat(verts.Load(i)) * (1 - bc.x - bc.y) + asfloat(verts.Load(i + STRIDE)) * bc.x + asfloat(verts.Load(i + 2 * STRIDE)) * bc.y;
        // (bodies: most have 0 there at every corner, which is no cover but "not used". Counted in, every ray went through Kratos
        // and his foes: no new light on them, no shadow from them)
        if ((s.flags & 4) && va < 0.004) return a > max(s.alpha_ref, 0.05);
        a *= va;
        return a > (g_any ? max(s.alpha_ref * 0.5, 0.05) : max(s.alpha_ref, g_full));
    }
    return a > max(s.alpha_ref, 0.05);
}

// a glow triangle's own colour at a point (taken from one corner only, beams and mist showed as hard-edged wedges)
float4 tint_at(uint shape, uint prim, float2 bc) {
    uint i = (shapes[shape].first + prim * 3) * STRIDE + 20;
    return asfloat(verts.Load4(i)) * (1 - bc.x - bc.y) + asfloat(verts.Load4(i + STRIDE)) * bc.x + asfloat(verts.Load4(i + 2 * STRIDE)) * bc.y;
}
float3 unpack(uint u) {
    float2 e = (float2(u & 0xffff, u >> 16) - 32768) / 32767;
    float3 n = float3(e, 1 - abs(e.x) - abs(e.y));
    if (n.z < 0) n.xy = (1 - abs(n.yx)) * float2(n.x >= 0 ? 1 : -1, n.y >= 0 ? 1 : -1);
    return normalize(n);
}
struct Hit { bool yes, body, holes, blend, kept, shine; uint shape; float t; float3 paint, baked, n, round_, glow, slope; float4 mean; float fine, cavity, shade, kind, dens; };   // dens: texels per square unit   // kind: what close-up detail it got (1 stone, 2 wood, 3 metal, 4 skin, 5 cloth)   // cavity: how deep in a crack; shade: the sun its own relief leaves   // mean: the whole texture's colour (what it is made of)   // slope: how the texture's relief rises along the surface
float height(Shape s, float2 uv, float l) { return sqrt(dot(TEX(s).SampleLevel(wrap, uv, l).rgb, LUM)); }
// per kind (none, stone, wood, metal, skin, cloth): features per texel across, how deep, how much they shade, shade around
static const float4 MICRO[6] = { float4(1, 0, 0, 0), float4(5, 0.012, 0.12, 0), float4(8, 0.006, 0.25, 0.5), float4(10, 0.003, -0.2, 0), float4(8, 0.003, 0.08, 0), float4(4, 0.008, 0.15, 0) };
static const float3 KIND_COLOR[6] = { float3(0, 0, 0), float3(0.5, 0.5, 0.5), float3(0.9, 0.4, 0.1), float3(0.9, 0.8, 0.1), float3(1, 0.55, 0.65), float3(0.2, 0.35, 1) };
// the finer surface each kind of thing has, smaller than one texel of its texture (q: where, already scaled to its size)
float micro(float kind, float2 q) {
    if (kind > 4.5) return sin(q.x * 3.1416) * sin(q.y * 3.1416) * 0.5;            // cloth: threads over and under (no noise needed)
    float n = lumps(float3(q, kind * 7.1));
    if (kind > 3.5) return -smoothstep(0.68, 0.9, n);                             // skin: small pores
    if (kind > 2.5) return -saturate(1 - abs(n - 0.5) * 14);                      // metal: thin scratches where the stretched noise crosses its middle
    if (kind > 1.5) return n;                                                     // wood: streaks (the noise is stretched along the grain)
    return n * 0.4 - smoothstep(0.62, 0.85, n);                                   // stone: rough, with pits
}
// the first solid thing on a ray, and the glows before it
Hit shoot(float3 from, float3 dir, float tmin, float tmax, uint mask, float wide, bool relief) {
    Hit h = (Hit)0;
    h.shade = 1;
    RayDesc r = {from, tmin, dir, tmax};
    RayQuery<RAY_FLAG_NONE> q;
    // first the solid thing: the glows (their own instance) do not slow this walk. Pieces without any holes (rtx.cpp: full) stop the
    // ray by themselves; only the others are asked, triangle by triangle
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask & ~GLOW, r);
    while (q.Proceed()) {
        uint shape = q.CandidateInstanceID() + q.CandidateGeometryIndex();
        if (passes(shape, q.CandidateTriangleRayT())) continue;
        float4 c = texel(shape, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), g_cut);
        if (solid(shape, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), c.a, q.CandidateTriangleRayT())) q.CommitNonOpaqueTriangleHit();
    }
    h.yes = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    h.t = h.yes ? q.CommittedRayT() : tmax;
    if (mask & GLOW) {                                                          // then the glows in front of it only (before, those behind a wall counted too)
        RayDesc g = {from, tmin, dir, h.t};
        RayQuery<RAY_FLAG_NONE> u;
        u.TraceRayInline(scene, RAY_FLAG_NONE, GLOW, g);
        uint steps = 0;
        while (u.Proceed() && steps++ < 12) {
            uint shape = u.CandidateInstanceID() + u.CandidateGeometryIndex();
            float4 c = texel(shape, u.CandidatePrimitiveIndex(), u.CandidateTriangleBarycentrics(), 2);
            float4 v = tint_at(shape, u.CandidatePrimitiveIndex(), u.CandidateTriangleBarycentrics());
            h.glow += pow(saturate(c.rgb * v.rgb * 1.5), 2.2) * saturate(c.a) * saturate(v.a);
        }
        u.Abort();
    }
    if (!h.yes) return h;
    uint shape = q.CommittedInstanceID() + q.CommittedGeometryIndex(), prim = q.CommittedPrimitiveIndex();
    Shape s = shapes[shape];
    Vert a = vert(s.first + prim * 3), b = vert(s.first + prim * 3 + 1), c = vert(s.first + prim * 3 + 2);
    h.kept = q.CommittedInstanceContributionToHitGroupIndex() != 0; h.shape = shape;
    float2 bc = q.CommittedTriangleBarycentrics();
    float3x3 place = (float3x3)q.CommittedObjectToWorld3x4();
    float3 w = float3(1 - bc.x - bc.y, bc), e1 = mul(place, b.p - a.p), e2 = mul(place, c.p - a.p), n = cross(e1, e2);
    h.body = (s.flags & 4) != 0; h.holes = (s.flags & 1) != 0; h.blend = (s.flags & 8) != 0; h.shine = (s.flags & 32) != 0;
    float area = length(n) + 1e-6;
    h.n = n / area;
    float slope = abs(dot(h.n, dir));
    if (dot(h.n, dir) > 0) h.n = -h.n;
    h.round_ = h.n;
    if (relief) {
        uint3 d = norms.Load3((s.first + prim * 3) * 4);
        if (all(d != 0)) {
            float3 m = mul(place, unpack(d.x) * w.x + unpack(d.y) * w.y + unpack(d.z) * w.z);
            m /= max(length(m), 1e-6);
            h.round_ = dot(m, h.n) < 0 ? -m : m;
        }
    }
    float2 dim, u1 = (b.uv - a.uv) * s.uv, u2 = (c.uv - a.uv) * s.uv;
    TEX(s).GetDimensions(dim.x, dim.y);
    float texels = abs(u1.x * u2.y - u1.y * u2.x) * dim.x * dim.y / area;             // per square unit
    h.dens = texels;
    float lod_ = 0.5 * log2(max(texels, 1e-6)) + log2(max(h.t * wide / max(slope, 0.2), 1e-4));
    float raw = lod_;                                                    // below 0: the texture is blown up, one texel covers more than a pixel
    lod_ = max(lod_, 0);
    float2 uv = (a.uv * w.x + b.uv * w.y + c.uv * w.z) * s.uv;
    h.paint = pow(saturate(TEX(s).SampleLevel(wrap, uv, lod_).rgb), 2.2);
    if (relief) {
        h.mean = TEX(s).SampleLevel(wrap, uv, 14); h.mean.rgb = pow(saturate(h.mean.rgb), 2.2);   // (the smallest picture of the texture)
        // what it is made of, for the close-up detail below: told by the texture's colour as a whole (on bodies by the texel: one
        // texture holds skin, cloth and metal). Wood and stone are told by the colour as seen (light values make warm grey look orange)
        float3 m = h.body ? h.paint : h.mean.rgb, ms = sqrt(m);
        float hi = max(m.r, max(m.g, m.b)), full = (hi - min(m.r, min(m.g, m.b))) / (hi + 0.02), gr = m.g / (m.r + 0.01);
        float his = max(ms.r, max(ms.g, ms.b)), fulls = (his - min(ms.r, min(ms.g, ms.b))) / (his + 0.02), grs = ms.g / (ms.r + 0.01);
        bool gold = full > 0.65 && gr > 0.63 && gr < 0.82 && m.b <= m.g && hi > 0.07;    // (as gold_ in trace)
        bool wood = fulls > 0.3 && grs > 0.45 && grs < 0.8 && m.b <= m.g && m.g <= m.r;
        bool cloth = hi < 0.006 || (full > 0.6 && m.b > m.r * 0.6);                     // dark, or strongly coloured but not red (red is tattoo and blood)
        h.kind = h.holes && h.mean.a < 0.675 ? 0 : gold ? 3 : h.body ? (cloth ? 5 : 4) : wood ? 2 : fulls < 0.45 ? 1 : 0;   // (stone and plaster: the rest that is not strongly coloured)
    }
    float det = u1.x * u2.y - u1.y * u2.x;
    if (relief && abs(det) > 1e-9) {                                     // light texels stand out, dark ones are cracks
        float3 along_u = (e1 * u2.y - e2 * u1.y) / det, along_v = (e2 * u1.x - e1 * u2.x) / det;
        float2 d = exp2(lod_) / dim;
        float hu = height(s, uv + float2(d.x, 0), lod_) - height(s, uv - float2(d.x, 0), lod_), hv = height(s, uv + float2(0, d.y), lod_) - height(s, uv - float2(0, d.y), lod_);
        // the old textures are small: up close their own pattern, six times finer, gives them grain again
        float close = fine * saturate(1 - (lod_ + 2.6) / 5) * (h.body ? 0.4 * closeup : 1);   // (bodies weaker: their textures hold small faces and trim)
        h.fine = 1;
        if (close > 0.01) {
            float2 k = uv * 6.37 + 0.31;
            float l = lod_ + 2.67, mean = height(s, k, 6) + 0.02, g0 = height(s, k, l);
            float2 e = exp2(l) / dim;
            hu += (height(s, k + float2(e.x, 0), l) - height(s, k - float2(e.x, 0), l)) * close * 0.5 * d.x / e.x * 6.37;
            hv += (height(s, k + float2(0, e.y), l) - height(s, k - float2(0, e.y), l)) * close * 0.5 * d.y / e.y * 6.37;
            h.fine = lerp(1, clamp(g0 * g0 / (mean * mean), 0.35, 1.9), close * 0.65);
        }
        // close-up detail: pits in stone, streaks in wood, scratches in metal, pores in skin, weave in cloth, laid out in the
        // texture's own texels so it moves with bodies. Its features never get smaller than about 1.5 pixels (smaller, they
        // would flicker): further away they grow, and become breakup of the surface (mottling, grain, wear) instead
        float4 mk = MICRO[(uint)h.kind];                                         // x: features per texel, y: how deep, z: how much it shades, w: shade around
        float grow = min(1, 1 / (1.5 * exp2(raw) * mk.x));                       // 1: the class's own size; less: grown to 1.5 pixels
        float cu = closeup * saturate((5 - lod_) / 3) * (h.kind > 0.5 ? 1 : 0) * (h.kind > 4.5 && grow < 0.99 ? 0 : 1);   // (weave too small to see: none)
        if (cu > 0.01) {
            float2 tc = uv * dim, sc = float2(1, 1);
            if (h.kind > 3.5) sc = 8;                                            // skin and cloth: even
            else if (h.kind > 2.5) { tc = float2(tc.x * 0.8 + tc.y * 0.6, tc.y * 0.8 - tc.x * 0.6); sc = float2(1, 10); }   // metal: long scratches, at a slant
            else if (h.kind > 1.5) sc = dot(along_u, along_u) * dim.y * dim.y > dot(along_v, along_v) * dim.x * dim.x ? float2(1, 8) : float2(8, 1);   // wood: along the longer way of the texels
            else sc = 5;
            sc *= grow;
            float e = 0.25 / (mk.x * grow), h0 = micro(h.kind, tc * sc);
            float2 g = (float2(micro(h.kind, (tc + float2(e, 0)) * sc), micro(h.kind, (tc + float2(0, e)) * sc)) - h0) / e * mk.y * cu;   // rise per texel
            g *= min(1, 0.3 / max(length(g), 1e-6));                             // never steeper than the texture's own relief can be
            hu += g.x * 2 * exp2(lod_); hv += g.y * 2 * exp2(lod_);
            float spot = h.kind < 1.5 ? (hash(float3(floor(tc * 6 * grow), 4)) - 0.5) * 0.16 : 0;   // stone: speckle of other grains
            h.fine *= clamp(1 + ((h0 - mk.w) * mk.z + spot) * cu, 0.85, 1.15);   // (more would look painted on)
        }
        // the larger shapes: stones stand out of the mortar, planks out of the gaps (four times coarser). Cracks lie deeper
        // than what is around them; the sun low over the surface leaves shadows behind what stands up
        float deep = surface * (h.body ? 0.35 : 1) * saturate(1 - lod_ / 6);
        if (deep > 0.01) {
            float l2 = lod_ + 2, h0 = height(s, uv, lod_);
            float2 d2 = d * 4;
            hu += (height(s, uv + float2(d2.x, 0), l2) - height(s, uv - float2(d2.x, 0), l2)) * 0.5 * deep;
            hv += (height(s, uv + float2(0, d2.y), l2) - height(s, uv - float2(0, d2.y), l2)) * 0.5 * deep;
            h.cavity = saturate((height(s, uv, l2 + 1) - h0) * 3) * deep;
            float ndl = dot(h.n, sun);
            float2 t = float2(dot(sun, along_u) / max(dot(along_u, along_u), 1e-9), dot(sun, along_v) / max(dot(along_v, along_v), 1e-9));
            float per = length(t / d);                                     // texels passed per unit of way towards the sun
            if (ndl > 0.02 && per > 1e-6) {
                float tw = exp2(lod_) / sqrt(max(texels, 1e-9)), rise = ndl / per, occ = 0;       // tw: one texel, in the world
                float2 st = t / per;
                [unroll] for (int k = 1; k <= 4; k++) {
                    float j = k * k * 0.5 + 0.5;                            // 1, 2.5, 5, 8.5 texels away
                    occ = max(occ, saturate(((height(s, uv + st * j, lod_) - h0) * 2.5 * tw - rise * j) / (0.35 * tw)));
                }
                h.shade = 1 - 0.8 * occ * deep;
            }
        }
        h.slope = along_u * (hu / (2 * d.x) / max(dot(along_u, along_u), 1e-6)) + along_v * (hv / (2 * d.y) / max(dot(along_v, along_v), 1e-6));
    }
    h.baked = saturate((a.c * w.x + b.c * w.y + c.c * w.z).rgb);
    return h;
}
// dirt, moss, blood: what is laid over a surface in half transparent layers, as much as each of them covers
// over: what the ray stopped at is no layer itself (a layer covering all counts too then: shields and doors are drawn as a shine first
// and their carved texture over it, at the same depth, and the ray stopped at the shine: the carving was gone)
float3 layered(float3 paint, float3 dir, float tmin, float tmax, float lod_, bool over, out float bare) {      // bare: how much of what lies below still shows
    bare = 1;
    RayDesc r = {float3(0, 0, 0), tmin, dir, tmax};
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(scene, RAY_FLAG_FORCE_NON_OPAQUE, SOLID | LAYER, r);
    uint n = 0;
    while (q.Proceed() && n++ < 16) {
        uint shape = q.CandidateInstanceID() + q.CandidateGeometryIndex(), prim = q.CandidatePrimitiveIndex();
        if ((shapes[shape].flags & 40) != 8) continue;
        float2 bc = q.CandidateTriangleBarycentrics();
        float4 c = texel(shape, prim, bc, lod_);
        uint i = (shapes[shape].first + prim * 3) * STRIDE + 32;
        float a = c.a * (asfloat(verts.Load(i)) * (1 - bc.x - bc.y) + asfloat(verts.Load(i + STRIDE)) * bc.x + asfloat(verts.Load(i + 2 * STRIDE)) * bc.y);
        if ((over || a < 0.93) && a > max(shapes[shape].alpha_ref, 0.01)) { paint = lerp(paint, pow(saturate(c.rgb), 2.2), min(a, 1)); bare *= 1 - min(a, 1); }
    }
    return paint;
}
// the game's own glowing effects (drawn added on, their own instance) along a ray: how much light they put on the picture
float3 glows_on(float3 dir, float tmax) {
    float3 g = 0;
    if (tmax <= 1) return g;
    RayDesc r = {float3(0, 0, 0), 1, dir, tmax};
    RayQuery<RAY_FLAG_NONE> u;
    u.TraceRayInline(scene, RAY_FLAG_NONE, GLOW, r);
    uint steps = 0;
    while (u.Proceed() && steps++ < 8) {
        uint shape = u.CandidateInstanceID() + u.CandidateGeometryIndex();
        float4 c = texel(shape, u.CandidatePrimitiveIndex(), u.CandidateTriangleBarycentrics(), 2);
        float4 v = tint_at(shape, u.CandidatePrimitiveIndex(), u.CandidateTriangleBarycentrics());
        g += pow(saturate(c.rgb * v.rgb * 1.5), 2.2) * saturate(c.a) * saturate(v.a);
    }
    u.Abort();
    return g;
}
bool stops(uint shape, uint prim, float2 bc, float t) {                      // does a ray of light end there?
    if (passes(shape, t)) return false;
    // alpha as the game tests it: the full texture (a smaller one smears the holes shut, and leaves and grates cast blobs), and
    // at least half covered where the shape has holes (a ragged half-clear edge made noisy, pixelated shadow edges)
    float a = texel(shape, prim, bc, 0).a;
    if (shapes[shape].flags & 1) a = a > max(shapes[shape].alpha_ref, 0.4) ? 1 : 0;
    if ((shapes[shape].flags & 13) == 8) a *= 0.7;                                      // (blended: smoke, blood spray, fading things cast no shadow unless nearly solid)
    return solid(shape, prim, bc, a, t);
}
// a piece out of the picture (rtx.cpp settle keeps those) at a spot the camera looks right through: the game has taken it away there
bool gone(float3 p, uint kept) {
    if (kept == 0 || p.z < zn) return false;
    const float2 s = uv_of(p);
    return all(s == saturate(s)) && depth_at(s) > p.z * 1.01 + 3;
}
bool clear_(float3 from, float3 dir, float tmax, uint mask = SOLID) {       // nothing solid in between
    RayDesc r = {from, 0.05, dir, tmax};
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, r);
    while (q.Proceed()) if (stops(q.CandidateInstanceID() + q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), q.CandidateTriangleRayT())) q.CommitNonOpaqueTriangleHit();
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return true;
    if (!gone(from + dir * q.CommittedRayT(), q.CommittedInstanceContributionToHitGroupIndex())) return false;
    [loop] for (uint i = 0; i < 4; i++) {                                    // (from one thing in the way to the next: is any of them there?)
        RayQuery<RAY_FLAG_NONE> u;
        u.TraceRayInline(scene, RAY_FLAG_NONE, mask, r);
        while (u.Proceed()) if (stops(u.CandidateInstanceID() + u.CandidateGeometryIndex(), u.CandidatePrimitiveIndex(), u.CandidateTriangleBarycentrics(), u.CandidateTriangleRayT())) u.CommitNonOpaqueTriangleHit();
        if (u.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return true;
        if (!gone(from + dir * u.CommittedRayT(), u.CommittedInstanceContributionToHitGroupIndex())) return false;
        r.TMin = u.CommittedRayT() + 0.1;
    }
    return true;
}

float vivid(float3 c) { const float hi = max(c.r, max(c.g, c.b)); return (hi - min(c.r, min(c.g, c.b))) / (hi + 0.003); }

// ---------------------------------------------------------------- light
float3 from_lamp(Light l, float3 p, float3 n) {
    float3 v = l.pos - p;
    float d2 = dot(v, v), k = saturate(1 - d2 / (l.range * l.range)), core = l.range * 0.11;
    // (a little slower than with the square of the distance: the wall behind a torch burned to orange while the room stayed black)
    return l.color * k * k * saturate(dot(n, v) / sqrt(d2 + 1e-3) * 0.97 + 0.03) / pow(1 + d2 / (core * core), 0.8);
}
// the light of all torches, fires and magic at a point: one of them, picked by how much it gives, stands for all
static float4 g_key;                    // the lamp that counts here (a: 1, 0: none does): by chance, the strongest by far the likeliest
float3 lamplight(float3 p, float3 n, out float3 to_) {
    float sum = 0, own = 0, keys = 0, top = 0;
    g_key = 0;
    int pick = -1;
    float3 c = 0;
    to_ = n;
    [loop] for (int i = 0; i < (int)lights; i++) {
        float3 e = from_lamp(lamps[i], p, n);
        float w = dot(e, float3(1, 1, 1));
        if (w <= 1e-4) continue;
        sum += w; top = max(top, w);
        if (rnd() * sum < w) { pick = i; own = w; c = e; }
        const float w3 = w * w * w;
        keys += w3;
        if (rnd() * keys < w3) g_key = float4(lamps[i].pos, 1);
    }
    if (pick < 0) return 0;
    float3 v = lamps[pick].pos + in_ball() * lamps[pick].size * lamp_size - p;      // (a point inside the flame: the shadow is soft away from what casts it and sharp where it touches)
    float d = length(v);
    to_ = v / d;
    if (d > 16 && !clear_(p, to_, d - 14)) return 0;                    // (the torch itself does not stand in its light)
    return c * ((fixed_ > 0.5 ? min(sum, fire_cap * top) : sum) / own);       // (a hall full of torches: not all orange)
}
// does a body (Kratos, a foe) stand in the way?
bool body_in(float3 from, float3 dir, float tmax) {
    const RayDesc r = {from, 0.05, dir, tmax};
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(scene, RAY_FLAG_NONE, MOVING, r);
    while (q.Proceed()) {
        const uint shape = q.CandidateInstanceID() + q.CandidateGeometryIndex();
        if ((shapes[shape].flags & 4) && stops(shape, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), q.CandidateTriangleRayT())) q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}
#define FAR_AWAY 3000
// how much of the sun's or moon's disc a point sees
float sunlight(float3 p) {
    float3 a, b;
    frame_of(sun, a, b);
    float u = 6.2831853 * rnd(), s = sqrt(rnd()) * sun_size;
    if (!clear_(p, normalize(sun + (a * cos(u) + b * sin(u)) * s), FAR_AWAY)) return 0;
    return cloud_shade(in_world(p), normalize(right * sun.x + up * sun.y + fwd * sun.z));
}
static float3 g_up_;
// Most rooms have no ceiling: the camera never shows it. There the makers' painted light tells that no sky is above.
// how open to the sky a spot is, judged by the light the makers baked on it (the levels often have no roof modelled). A wide, soft
// ramp with a floor: a hard one drew the baked polygons' edges as sharp patches of sky light on the floors
// indoors (places.ini) only the pools of light count that the makers painted below windows, holes in the roof and doors
float open_air(float3 baked, bool body) {
    const float l = dot(baked, LUM), fires_ = smoothstep(0.6, 0.35, baked.b / (baked.r + 0.01));      // (orange: painted there by a torch or lava, not by the sky)
    return lerp(body ? 0.8 : lerp(0.7, 1, smoothstep(0.02, 0.25, l)), body ? 0.3 : lerp(0.03, 1, smoothstep(0.42, 0.85, l) * (1 - fires_)), indoor);
}
float3 sky_at(float3 dir) {
    if (fixed_ > 0.5) return sky_fill * lerp(0.25, 1, smoothstep(-0.3, 0.3, dot(dir, g_up_)));
    float4 m = t3.Load(int3(0, 0, 0));                                    // the sky's colour as seen (graphics.hlsl measure)
    m.rgb *= min(1, 0.3 / (dot(m.rgb, LUM) + 1e-4));                      // (a sky full of fire is no sun)
    // at night the moon draws the picture and the sky only fills: as strong as by day it washed streets and walls in one flat blue
    const float night = saturate((sun_color.b - sun_color.r) / (dot(sun_color, LUM) + 0.01) * 3);
    m.rgb = lerp(m.rgb, dot(m.rgb, LUM), 0.35 * night);
    // by day the sky fills the shade with blue against the warm sun: that pair is what makes a picture look lit (the painted skies are often grey or beige)
    m.rgb = lerp(m.rgb, dot(m.rgb, LUM) * float3(0.72, 0.98, 1.42), 0.55 * bold * saturate((sun_color.r - sun_color.b) / (sun_color.r + 0.01) * 4) * saturate(1.2 - 1.2 * saturate((m.r - m.b) / (m.r + 0.01) * 1.2)));
    // (the painted night skies are nearly black: beside so bright a moon the shade got no light at all and read as a hole. A real night
    // sky scatters its moon as the day's does the sun, about a tenth of it)
    const float3 s_ = max(lerp(ambient, m.rgb, saturate(m.a)) * sky_light * lerp(1, 0.8, night), night * 0.1 * dot(sun_color, LUM) * float3(0.8, 0.98, 1.3));
    return s_ * lerp(0.25, 1, smoothstep(-0.3, 0.3, dot(dir, g_up_)));
}

// ---------------------------------------------------------------- the world's light, remembered
// What light falls on each patch of the level (a hash table of cells: place, side it faces, size growing with the distance), averaged
// over many rays and frames, as NVIDIA's SHaRC in RTX Remix does. A ray's hit is worth one noisy guess; the cell knows better, and
// it still knows when the camera looks elsewhere: without it bounced light changed as walls left the picture.
// A cell is 16 bytes: key; light (3 x 16 bit); how many guesses (8 bit), when last (8 bit, in steps of 8 frames).
// Pixels write without waiting for each other: a lost guess does not matter
RWByteAddressBuffer cells : register(u0, space1);
#define CELLS (1u << 20)
uint cell_of(float3 w, float3 nw, bool claim, out uint4 e) {
    e = 0;
    const float lod_ = floor(log2(max(length(w - eye) / 500, 1)));
    const int3 c = int3(floor(w / (14 * exp2(lod_))));
    const float3 a = abs(nw);
    const uint side_ = a.x > a.y && a.x > a.z ? (nw.x > 0 ? 0 : 1) : a.y > a.z ? (nw.y > 0 ? 2 : 3) : (nw.z > 0 ? 4 : 5);
    uint h = uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ uint(c.z) * 83492791u ^ (side_ + uint(lod_) * 8u + uint(place) * 256u) * 0x9E3779B1u;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12;
    uint key = h * 0x297a2d39u; key ^= key >> 15; key = (key * 0x85EBCA77u) | 1u;
    const uint now_ = (uint(frame) >> 3) & 255;
    uint free_ = ~0u;
    [loop] for (uint i = 0; i < 6; i++) {
        const uint at_ = ((h + i) % CELLS) * 16;
        e = cells.Load4(at_);
        if (e.x == key) return at_;
        if (free_ == ~0u && (e.x == 0 || ((now_ - (e.w >> 8)) & 255) > 60)) free_ = at_;      // (not touched for some 500 frames)
    }
    e = uint4(key, 0, 0, 0);
    return claim ? free_ : ~0u;
}
// (kept without the lens: areas that open it differently share them)
float3 cell_light(uint4 e) { return float3(f16tof32(e.y), f16tof32(e.y >> 16), f16tof32(e.z)) * expose; }
float cell_count(uint4 e) { return e.w & 255; }
// one more guess for the place; what is known of it then (looked up a little beside, so the cells' borders do not show)
float3 remembered(float3 p, float3 n, float3 guess) {
    const float3 w = in_world(p), nw = right * n.x + up * n.y + fwd * n.z;
    uint4 e;
    uint at_ = cell_of(w, nw, true, e);
    if (at_ != ~0u) {
        const float k = min(cell_count(e) + 1, 128);
        const float3 l = lerp(cell_light(e), min(guess, 12), 1 / k) / expose;
        cells.Store4(at_, uint4(e.x, f32tof16(l.r) | f32tof16(l.g) << 16, f32tof16(l.b), uint(k) | ((uint(frame) >> 3) & 255) << 8));
    }
    float3 a, b;
    frame_of(nw, a, b);
    const float size_ = 14 * exp2(floor(log2(max(length(w - eye) / 500, 1))));
    if (cell_of(w + (a * (rnd() - 0.5) + b * (rnd() - 0.5)) * size_, nw, false, e) == ~0u) return guess;
    const float k = cell_count(e);
    return lerp(guess, cell_light(e), k / (k + 3));
}

static bool g_renew = true;
// what the cells know well needs no lamp, sun and bounce ray of its own; one block of pixels in eight still sends them (g_renew)
bool known(float3 p, float3 n, out float3 l) {
    const float3 w = in_world(p), nw = right * n.x + up * n.y + fwd * n.z;
    float3 a, b;
    uint4 e;
    frame_of(nw, a, b);
    const float size_ = 14 * exp2(floor(log2(max(length(w - eye) / 500, 1))));
    const bool got = cell_of(w + (a * (rnd() - 0.5) + b * (rnd() - 0.5)) * size_, nw, false, e) != ~0u;
    l = cell_light(e);
    return got && cell_count(e) >= 32 && ((((uint(frame) >> 3) & 255) - (e.w >> 8)) & 255) < 30;
}

// the light a ray brings. The painted light comes from the picture where the point is in it, else from the triangle.
// mirror: the ray is a reflection: what is in the picture is shown as it is there
float3 seen(Hit h, float3 from, float3 dir, float open_, bool mirror) {
    float3 q = from + dir * h.t, c, to_, own = max(h.paint * albedo_gain, 0.03);
    if (!h.yes) {
        c = sky_at(dir);
        if (mirror) {                                                      // (water and bronze show the sky as painted, with its clouds: it stands around the camera)
            const Hit d_ = shoot(0, dir, 1, FAR_AWAY, 4, 0.05, false);
            if (d_.yes) c = lerp(c, to_light(pow(d_.paint * pow(d_.baked, 2.2), 1 / 2.2)), 0.7);
        }
        return h.glow * glow + c * open_;
    }
    float2 s = uv_of(q);
    if (q.z > zn && all(s == saturate(s)) && abs(depth_at(s) - q.z) < 0.01 * q.z + 1 && dot(t2.Load(int3(s * size.xy, 0)).xyz, h.n) > 0.3) {
        // in the picture: what the last frame found it to give off, which holds the light of all bounces before it
        if (keep > 0.5) {
            float4 Q = float4(q, 1);
            float3 l = float3(dot(back[0], Q), dot(back[1], Q), dot(back[2], Q));
            float2 was = float2(l.x / (l.z * last_tan.x) * 0.5 + 0.5, 0.5 - l.y / (l.z * last_tan.y) * 0.5);
            if (l.z > zn && all(was == saturate(was))) {
                c = min(t4.SampleLevel(lin, was, 0).rgb * rescale, 6);
                if (mirror || h.body || dot(c, LUM) > 3) return c + h.glow * glow;
                return own * remembered(q, h.n, c / own) + h.glow * glow;
            }
        }
        c = min(t0.SampleLevel(lin, s, 0).rgb, 6);
    } else c = to_light(pow(h.paint * pow(h.baked, 2.2), 1 / 2.2));
    // lava, embers: bright and much redder than blue
    float hot = saturate((c.r - 0.45) * 2) * saturate(c.r / (c.b + 0.02) - 2.5);
    c *= lerp(0.35, 1.5 * glow, hot);              // (out of the picture the painted light stands for the bounces after this one)
    q += h.n * 0.3;
    float3 kept_;
    if (!g_renew && quality > 2.5 && quality < 3.5 && !h.body && hot <= 0.2 && known(q, h.n, kept_)) return own * kept_ + h.glow * glow;
    float ndl = dot(h.n, sun);
    float3 e = lamplight(q, h.n, to_);
    if (ndl > 0.02 && sun_color.g > 0.003) e += sun_color * ndl * (quality > 1.5 ? sunlight(q) : 0.5) * open_air(h.baked, h.body);   // (low: no ray, half in the sun on average)
    if (h.body || hot > 0.2 || quality < 2.5) return c + own * e + h.glow * glow;
    // and what comes to that point by way of others: one ray more, whose end the cells know
    c *= 0.5;                                                              // (in place of half the painted light)
    if (!mirror) {
        const float3 on = around(h.n, 1);
        Hit g = shoot(q, on, 0.05, FAR_AWAY, SOLID, 0.5, false);
        uint4 k;
        const float3 r = q + on * g.t;
        if (!g.yes) e += sky_at(on) * open_air(h.baked, h.body);
        else if (cell_of(in_world(r), right * g.n.x + up * g.n.y + fwd * g.n.z, false, k) != ~0u && cell_count(k) > 3) e += g.paint * albedo_gain * min(cell_light(k), 6);
        else e += to_light(pow(g.paint * pow(g.baked, 2.2), 1 / 2.2)) * 0.35;
    }
    return own * remembered(q, h.n, e + c / own) + h.glow * glow;
}

// a ray that left the traced scene (what was never seen near enough to be kept): the picture may still show what it meets.
// A short march over the depth picture; false: nothing there either (then it is the sky)
bool on_screen(float3 from, float3 dir, out float3 col) {
    col = 0;
    [loop] for (int i = 1; i <= 12; i++) {
        float t = i * i * 4.0, d;
        float3 q = from + dir * t;
        float2 s = uv_of(q);
        if (q.z < zn || any(s != saturate(s))) return false;
        d = depth_at(s);
        if (q.z > d + 0.5 && q.z < d + 8 + t * 0.08) { col = min(t0.SampleLevel(lin, s, 0).rgb, 5); return true; }
    }
    return false;
}
struct Out {
    float4 light : SV_Target0;         // falling on the surface from all but the sun; a: how open the place is
    float4 ray : SV_Target1;           // mirrored; a: the sun seen
    float4 paint : SV_Target2;         // the surface's own colour; a: under the open sky
    float4 surface : SV_Target3;       // its direction with the relief; a: roughness
    float4 way : SV_Target4;           // where the light comes from, as long as it is strong
    float4 air : SV_Target5;           // lit air in front
    float4 found : SV_Target6;         // the best light found for this pixel so far: where it comes from (world), and that place's direction
    float4 worth : SV_Target7;         // its light (packed), its weight, how many rays it stands for, how far
};
// What the sun would light from each of eight sides: pixel i stands for i x 45 degrees. x: share of the view, y: points tried
float4 suns(float4 p : SV_Position) : SV_Target {
    g_seed = (uint(p.x) * 7919u + uint(frame) * 26699u + uint(time * 60) * 9277u) | 1u;
    rnd(); rnd();
    if (p.x >= 10) {                                                        // pixels 10 to 14: the open sky at five spots, 15: at the sun or moon (graphics.cpp omen)
        const float spot[5] = {0.78, 0.25, 0.62, 0.40, 0.14};
        const int k_ = (int)p.x - 10; const float2 mid = k_ < 5 ? float2(spot[min(k_, 4)], 0.31) : uv_of(sun);
        if (k_ == 5 && (sun.z <= 0.01 || any(mid != saturate(mid)))) return float4(0, 1, 0, 1);
        float open_ = 0;
        [loop] for (int j = 0; j < 24; j++) {
            const float2 o_ = float2(rnd() * 2 - 1, rnd() * 2 - 1) * 0.05 / float2(tan_x, tan_y) * 0.5, u_ = saturate(mid + o_);
            const int3 q = int3(u_ * (size.xy - 1), 0);
            open_ += sky(t1.Load(q).r) || t3.Load(q).a < -0.5 ? 1 : 0;
        }
        return float4(open_ / 24, 1, 0, 1);
    }
    if (p.x >= 8) {                                                         // pixels 8 and 9: the game's own picture and the new one, on average, as seen
        float3 sum = 0;                                                     // (graphics.cpp read_match turns the new picture's colour toward the game's)
        float n = 0;
        g_seed = (uint(frame) * 26699u + uint(time * 60) * 9277u) | 1u;     // (both pixels look at the same places)
        [loop] for (int k = 0; k < 128; k++) {
            int3 q = int3(float2(rnd(), rnd()) * (size.xy - 1), 0);
            float3 g_ = t0.Load(q).rgb;
            if (max(g_.r, max(g_.g, g_.b)) - min(g_.r, min(g_.g, g_.b)) > 0.45 || dot(g_, LUM) > 0.92) continue;   // (not fire, blood or a flash)
            float4 l_ = t5.Load(q);
            float3 c_ = p.x >= 9 ? graded_auto(l_.rgb * lerp(1, t6.Load(int3(0, 0, 0)).x * lit_gain, saturate(l_.a)) * exposure * balance) : to_screen(g_);   // (both as seen on screen)
            if (!all(c_ == c_)) continue;
            sum += min(c_, 8);
            n++;
        }
        return float4(sum / max(n, 1), n);
    }
    float3 w = right * base_sun.x + up * base_sun.y + fwd * base_sun.z;
    float a = floor(p.x) * 0.78539816, c = cos(a), s = sin(a);
    w = float3(w.x * c - w.z * s, w.y, w.x * s + w.z * c);
    float3 dir = float3(dot(w, right), dot(w, up), dot(w, fwd));
    float got = 0, n = 0;
    [loop] for (int i = 0; i < 40; i++) {
        int3 q = int3(float2(rnd(), rnd()) * (size.xy - 1), 0);
        float z = t1.Load(q).r;
        if (sky(z) || z > 2000 || t4.Load(q).w < 0) continue;
        float3 N = t2.Load(q).xyz, P = at((q.xy + 0.5) * size.zw, z) + N * (0.25 + z * 0.001);
        n++;
        if (dot(N, dir) > 0.1 && clear_(P, dir, FAR_AWAY)) got += open_of(t3.Load(q).a);
    }
    return float4(n > 0 ? got / n : 0, n, 0, 1);
}
// ---------------------------------------------------------------- light found by others (ReSTIR GI, Ouyang et al. 2021)
// One ray rarely hits the small bright spot that lights a room. So each pixel keeps the best ray it has met, offers it
// to itself in the next frame (trace) and to its neighbours (share), and only then counts what it gives.
struct Find { float3 at_, n, light; float weight, rays; };
uint pack_dir(float3 n) { n /= abs(n.x) + abs(n.y) + abs(n.z); float2 e = n.z >= 0 ? n.xy : (1 - abs(n.yx)) * float2(n.x >= 0 ? 1 : -1, n.y >= 0 ? 1 : -1); uint2 u = uint2(round(e * 16000 + 16384)); return u.x | u.y << 15; }
float3 unpack_dir(uint u) { float2 e = (float2(u & 0x7fff, u >> 15) - 16384) / 16000; float3 n = float3(e, 1 - abs(e.x) - abs(e.y)); if (n.z < 0) n.xy = (1 - abs(n.yx)) * float2(n.x >= 0 ? 1 : -1, n.y >= 0 ? 1 : -1); return normalize(n); }
float3 to_world(float3 d) { return right * d.x + up * d.y + fwd * d.z; }
float3 to_camera(float3 d) { return float3(dot(d, right), dot(d, up), dot(d, fwd)); }
// (a direction in 30 bits and a colour in 3 x 10 bits never make the bit pattern of a NaN)
uint pack_light(float3 c) { uint3 u = uint3(round(sqrt(saturate(c / 8)) * 1023)); return u.x | u.y << 10 | u.z << 20; }
float3 unpack_light(uint u) { float3 c = float3(u & 1023, (u >> 10) & 1023, (u >> 20) & 1023) / 1023; return c * c * 8; }
Find read(float4 a, float4 b) { Find f; f.at_ = in_camera(a.xyz); f.n = to_camera(unpack_dir(asuint(a.w))); f.light = unpack_light(asuint(b.x)); f.weight = b.y; f.rays = b.z; return f; }
float gives(Find f, float3 p, float3 n) { return dot(f.light, LUM) * saturate(dot(n, normalize(f.at_ - p))); }
Out trace(float4 p : SV_Position) {
    Out o;
    o.light = o.ray = float4(0, 0, 0, 1);
    o.paint = float4(0, 0, 0, 1); o.way = 0; o.air = 0; o.found = o.worth = 0;
    uint2 px = uint2(p.xy);
    g_seed = (px.x * 1973u + px.y * 9277u + uint(frame) * 26699u) | 1u;
    rnd(); rnd();
    g_renew = (((px.x >> 4) + (px.y >> 4) * 3 + uint(frame)) & 7) == 0;
    g_up_ = float3(right.y, up.y, fwd.y);
    float2 uv = p.xy * size.zw;
    float z = t1.Load(int3(px, 0)).r;
    float3 P = at(uv, z), V = normalize(P), N = t2.Load(int3(px, 0)).xyz;
    float far_ = length(P);
    o.surface = float4(N, 0.6);
    if (rain > 0) o.air.a = clear_(V * min(far_ * 0.9, 220), g_up_, FAR_AWAY) ? 1 : 0;      // a: the sky is open above (rain falls there)

    // the air glows around fires: each one's light summed along the line of sight. One picked by its share stands for
    // all, and a ray from its nearest point on the line tells whether a wall is between
    if (haze > 0) {
        float sum = 0, own = 0, at_ = 0;
        float3 c = 0;
        int pick = -1;
        [loop] for (int i = 0; i < (int)lights; i++) {
            Light l = lamps[i];
            float b = dot(l.pos, V), d2 = max(dot(l.pos, l.pos) - b * b, 0), w = l.range * 0.05, r2 = l.range * l.range * 0.25;
            if (d2 > r2) continue;
            float d = sqrt(d2 + w * w), k = 1 - d2 / r2;
            float3 e = l.color * (atan((far_ - b) / d) + atan(b / d)) * w / d * k * k * smoothstep(60, 420, length(l.pos));   // (none when the camera stands in it)
            float g = dot(e, float3(1, 1, 1));
            if (g < 1e-4) continue;
            sum += g;
            if (rnd() * sum < g) { pick = i; own = g; c = e; at_ = b; }
        }
        if (pick >= 0 && (quality > 3.5 || (((px.x >> 1) + (px.y >> 1) + uint(frame)) & 1))) {     // (below high: every other pixel, twice as strong)
            float3 from = V * clamp(at_ + (rnd() - 0.5) * lamps[pick].range * 0.3, 1, far_ - 1), v = lamps[pick].pos - from;
            float d = length(v);
            if (d < 16 || clear_(from, v / d, d - 14)) o.air.rgb = c * (sum / own) * 0.007 * haze * (1 - exp(-far_ / 700)) * (quality > 3.5 ? 1 : 2);      // (the glow builds up with the air in between, as fog does: no veil over what is near)
        }
    }
    // and in beams of sun or moon: one point on the line of sight, in the light or not
    // (below high: every other pixel by turns, twice as strong; the smoothing evens it out)
    const bool beam_here = quality > 3.5 || (((px.x >> 1) + (px.y >> 1) + uint(frame)) & 1);
    float3 shaft = 0;                                                       // (added below, as far as the place is open: see open_)
    if (shafts > 0 && sun_color.g > 0.003 && beam_here) {
        float len = min(far_, 1400), m = dot(V, sun), g = 0.6;
        float phase = 0.16 + (1 - g * g) / pow(1 + g * g - 2 * g * m, 1.5) * 0.35;
        float got = 0;
        const int beams = quality > 3.5 ? 3 : 1;      // (more points along the line: the beams' edges stay clean)
        // (faint beams by chance, brighter in turn)
        const float go = quality > 3.5 ? 1 : clamp(dot(sun_color, LUM) * phase * len / 1400 * 0.08 * shafts * 25, 0.25, 1);
        if (rnd() < go) [loop] for (int j = 0; j < beams; j++) {
            float3 x = V * (len * (j + rnd()) / beams);
            got += sunlight(x) * lerp(1, 0.35 + 1.3 * lumps(in_world(x) * 0.009 + float3(time * 0.05, time * -0.02, time * 0.03)), saturate(fogg));      // dust drifts through the beams
        }
        shaft = sun_color * (got / beams / go * phase * len / 1400 * 0.08 * shafts) * (quality > 3.5 ? 1 : 2);
    }
    if (sky(z)) { o.paint.a = -1; o.air.a = 1; o.air.rgb += shaft; return o; }                            // (-1: the sky, graphics.hlsl lit draws it)

    // the surface's own colour: its texture, without the light painted over it, nor the game's glowing effects drawn over it
    // (counted in, they made the surface look white: it flashed when relit, and its light trailed in the smoothing)
    float3 c = t0.Load(int3(px, 0)).rgb, fx = glow > 0 ? glows_on(V, far_ * 0.996 - 0.5) : 0;
    float effect = saturate(dot(fx, LUM) * 3);
    // where a good part of the pixel is such a glow, it tells nothing about the surface behind: read as the wall's own paint, a dark
    // ring with a ragged edge stood around every torch
    const float plain_ = 1 - saturate(dot(fx, LUM) / (dot(c, LUM) + 1e-3) * 2);
    c *= max(1 - dot(fx, LUM) / (dot(c, LUM) + 1e-3), 0.15);          // (by brightness: taken off per colour, a rainbow ring stood around every torch)
    g_cut = 0;                                                            // (leaves and grates: the holes as drawn; a smaller picture let whole bushes through)
    g_full = 0.93;                                                        // the ground itself, not the dirt and moss laid over it
    Hit me = shoot(0, V, max(far_ * 0.996 - 0.7, 0.1), far_ * 1.004 + 0.7, SOLID | LAYER, 2 * tan_y * size.w, detail > 0);
    // ground inlaid in ground (rings, emblems, paths) is drawn half transparent, and no ray stopped at it: it stood there in the
    // game's old light amid the new, like a hole in the floor
    if (!me.yes) { g_any = true; me = shoot(0, V, max(far_ * 0.996 - 0.7, 0.1), far_ * 1.004 + 0.7, SOLID | LAYER, 2 * tan_y * size.w, detail > 0); g_any = false; }
    g_full = 0.5;
    if (!me.yes) {
        me = shoot(0, V, max(far_ * 0.97 - 2, 0.1), far_ * 1.03 + 2, SOLID, 2 * tan_y * size.w, detail > 0);
        if (me.yes && abs(me.t - far_) > far_ * 0.005 + 1 && abs(dot(me.n, N)) < 0.35) me.yes = false;      // (it stands across the surface seen: the stone ring behind the edge of a magic gate)
    }
    if (!me.yes && far_ > 400) {                                          // the level's sky dome, painted: the sky too
        Hit d_ = shoot(0, V, far_ * 0.95, far_ * 1.05 + 5, 4, 0.05, false);
        if (d_.yes && far_ < 2500 && dot(N, g_up_) > 0.8) me = shoot(0, V, far_ * 0.95, far_ * 1.05 + 5, 4, 2 * tan_y * size.w, detail > 0);      // (hilly ground around the camera: no sky lies flat)
        else if (d_.yes) { o.paint.a = -1; o.air.a = 1; o.air.rgb += shaft; return o; }
    }
    // the seam between two pieces: a ray exactly along it slips through (dotted lines of old light). A little beside it there is one
    [loop] for (int s_ = 0; s_ < 2 && !me.yes; s_++) me = shoot(0, normalize(at(uv + float2(s_ ? -0.8 : 0.8, 0.6) * size.zw, z)), max(far_ * 0.97 - 2, 0.1), far_ * 1.03 + 2, SOLID, 2 * tan_y * size.w, detail > 0);
    g_cut = 2;
    // (some skies are drawn at one fixed depth, so that no ray finds them there: Athens. With an hour of its own the sky has to be drawn new)
    if (!me.yes && (hours > 0.5 || flash_now > 0.004) && indoor < 0.7 && far_ > 400) {      // (-2: only so that lightning shows in it, else kept as painted)
        // (a whole wedge beside it has the very same depth, up to 42 pixels away: at the sky's edge too, but on no far rock, where some
        // neighbours share one step of the depth picture)
        uint same = 0;
        [unroll] for (int s_ = 0; s_ < 8; s_++) {
            const float2 to = float2(cos(s_ * 0.785), sin(s_ * 0.785)) * size.zw;
            same |= (abs(depth_at(uv + to * 9) - z) < z * 1e-6 && abs(depth_at(uv + to * 24) - z) < z * 1e-6 && abs(depth_at(uv + to * 42) - z) < z * 1e-6 ? 0x101u : 0u) << s_;
        }
        if (z > 9000 || (same & same >> 1 & same >> 2) != 0) { o.paint.a = hours > 0.5 ? -1 : -2; o.air.a = 1; o.air.rgb += shaft; return o; }
    }
    // bronze and gilded carvings (rtx.cpp g_before): the metal has one colour, and what it mirrors comes from the rays, not from the painted reflection
    float bare = 1;
    if (me.shine) me.paint = me.mean.rgb;
    if (me.yes && !me.body && (quality > 2.5 || me.shine)) me.paint = layered(me.paint, V, max(far_ * 0.996 - 0.7, 0.1), far_ * 1.004 + 0.7, saturate(z / 400) * 3, !me.blend || me.shine, bare);
    // where the picture is much darker than texture times painted light, the ray met a shine laid over the real surface (bronze doors,
    // shields, carved panels): the picture then is the truth, or the carving fades to a pale sheet
    const float lies = me.yes && !me.body ? smoothstep(0.5, 1.5, log2((dot(to_light(pow(me.paint * pow(me.baked, 2.2), 1 / 2.2)), LUM) + 0.004) / (dot(c, LUM) + 0.004))) * plain_ : 0;
    // (a loud colour that the makers' painted light took back, as the emerald planks of the ship that the game shows grey-brown: the picture counts more)
    const float loud = me.body ? 0 : smoothstep(0.15, 0.45, vivid(me.paint) - vivid(c));
    me.paint = lerp(me.paint, c * (dot(me.paint, LUM) / (dot(c, LUM) + 0.002)), lerp(lerp(0.45, 0.85, loud) * plain_, 1, lies)) * (me.yes ? me.fine : 1);      // (the layers above show in the picture's colour)
    if (me.yes && !me.body) {                                             // what else lies on it (dirt, blood, moss) shows in how the picture differs from texture times painted light
        float was_ = dot(to_light(pow(me.paint * pow(me.baked, 2.2), 1 / 2.2)), LUM);
        me.paint *= pow(clamp((dot(c, LUM) + 0.004) / (was_ + 0.004), lerp(0.3, 0.04, lies), 1.4), lerp(0.7 * plain_, 1, lies));
    }
    if (me.yes && !me.body) me.paint *= lerp(1, clamp(dot(me.baked, LUM) * 1.8, 0.3, 1.25), 0.5);      // (the makers darkened stone and soil with the same colours they painted light with)
    float3 rough = saturate(c / (dot(c, LUM) + 0.08) * 0.35);
    float open_ = me.yes ? open_air(me.baked, me.body) : 0.8;
    // beams of sun only where the place is open to it: most rooms have no roof modelled, so every point of their air saw the sun and
    // the whole room filled with an even veil. How open, the makers' baked light on what lies behind tells (as for sky light)
    o.air.rgb += shaft * lerp(lerp(0.2, 0, indoor), 1, saturate((open_ - 0.2) / 0.8)) * lerp(lerp(0.7, 1, indoor), lerp(0.15, 1.7, indoor), saturate((sun_color.b - sun_color.r) / (dot(sun_color, LUM) + 0.01) * 3));      // (beams belong in rooms; in open air they are one even veil, at night most of all)
    me.paint *= 1 - 0.4 * me.cavity;                                         // (light hardly reaches into cracks and seams)
    // (where the rays found nothing, the game's own pixel is the best there is: kept as drawn, as effects are. A body the scene
    // did not catch, lit only by bounces, went black with the moon behind it)
    if (!me.yes) effect = 1.125;                                           // (one step more than any glow: graphics.hlsl final tells the two apart)
    o.paint = float4(me.yes ? min(me.paint * albedo_gain, me.body ? 0.37 : 0.8) : rough, open_ + 2 * round(effect * 8));
    float3 round_ = me.yes ? me.round_ : N;                                // round where the mesh only means to be
    if (dot(round_, V) > 0) round_ = normalize(round_ - V * dot(round_, V) * 1.02);
    o.surface.xyz = round_;
    if (me.yes) {
        float3 d = me.slope * (me.body ? 0.5 : 1.6) * detail;
        d *= saturate(1 - z / 1800) / max(1, length(d) / 0.8);
        o.surface.xyz = normalize(round_ - (d - round_ * dot(d, round_)));
        o.surface.w = me.body ? -lerp(0.72, 0.45, saturate(dot(me.paint, LUM) * 2.5)) : 0.9;      // stone, wood, sand: dull (below 0: a body)
    }

    // water stands in the hollows of the ground: dark, smooth, a mirror
    float flat_ = saturate((dot(N, g_up_) - 0.8) * 6), pool = 0;
    if (wet > 0 && flat_ > 0 && !me.body) {
        float3 w = in_world(P);
        float n = lumps(w * float3(0.011, 0.004, 0.011)) * 0.65 + lumps(w * float3(0.037, 0.01, 0.037)) * 0.35;
        pool = smoothstep(0.62 - 0.22 * wet, 0.74 - 0.22 * wet, n + (0.25 - dot(me.paint, LUM)) * 0.25) * flat_;
        float damp = pool * flat_;                                        // (what is not under water is dry, and dry ground does not shine)
        o.paint.rgb *= lerp(1, 0.55, damp);
        o.surface.xyz = normalize(lerp(o.surface.xyz, N, pool * 0.92));
        o.surface.w = lerp(lerp(o.surface.w, 0.38, damp), 0.12, pool);
        if (rain > 0 && pool > 0) {                          // drops falling into the puddles: rings spreading out
            float2 g = w.xz * 0.05, cell = floor(g);
            float t_ = frac(time * 0.7 + hash(float3(cell, 5)));
            float2 dd = g - cell - 0.5 - (float2(hash(float3(cell, 7)), hash(float3(cell, 9))) - 0.5) * 0.4;
            float d_ = length(dd), ring = sin((d_ - t_ * 0.3) * 60) * smoothstep(0.06, 0, abs(d_ - t_ * 0.3)) * (1 - t_);
            o.surface.xyz = normalize(o.surface.xyz + to_camera(float3(dd.x, 0, dd.y) / (d_ + 1e-3) * ring * 0.25 * min(rain, 1) * pool));
        }
    }

    // smooth stone floors mirror a little, more where they are worn. Soil, grass and rough ground do not
    float gloss = 0, gloss_rough = 0.3, most = 5;                         // most: the brightest thing it can mirror
    if (polish > 0 && flat_ > 0 && me.yes && !me.body) {
        float hi = max(me.paint.r, max(me.paint.g, me.paint.b)), lo = min(me.paint.r, min(me.paint.g, me.paint.b));
        float stone = lerp(1, 0.35, smoothstep(0.5, 0.78, (hi - lo) / (hi + 0.001))) * (1 - smoothstep(1.02, 1.15, me.paint.g / (me.paint.r + 0.001)) * step(me.paint.b, me.paint.r));
        float worn = smoothstep(0.35, 0.62, lumps(in_world(P) * float3(0.023, 0.01, 0.023)));
        // (only pale marble is polished. Dark and sandy flagstones are honed at most: they looked wet)
        const float marble = smoothstep(0.14, 0.34, dot(me.mean.rgb, LUM)) * smoothstep(0.55, 0.3, (hi - lo) / (hi + 0.001));
        gloss_rough = lerp(lerp(0.55, 0.42, worn), lerp(0.34, 0.16, worn), marble);
        // (a grainy texture is sand, soil or rough stone: it hardly shines)
        gloss = polish * flat_ * stone * lerp(0.4, 1, worn) * lerp(0.3, 1, marble) / (1 + 4 * length(me.slope) * detail) * (1 - pool) * (1 - me.cavity);
        most = lerp(1, 5, marble);                                         // (a window far off lay on dark honed stone as loose pale spots, one per worn patch)
        o.surface.w = lerp(o.surface.w, 0.5, saturate(gloss) * 0.6);
    }

    // where it rains all the ground is wet, not only the puddles: darker, with a soft sheen that draws out moon and torches
    // (as film crews hose down a street at night). Dry and merely damp levels stay dull
    const float soaked = saturate(wet * 2 - 0.9) * flat_ * (me.yes && !me.body ? 1 : 0) * (1 - pool);
    if (soaked > 0) {
        gloss = max(gloss, 0.8 * soaked * (1 - me.cavity)); gloss_rough = lerp(gloss_rough, 0.26, soaked); most = lerp(most, 5, soaked);
        o.paint.rgb *= lerp(1, 0.72, soaked); o.surface.w = lerp(o.surface.w, 0.42, soaked);
    }

    // what the texture is made of, by its colour as a whole: gold and bronze trim on walls mirror; a smooth blue-green layer
    // lying flat is water; leaves, cloth and grates (with holes) never shine, and the sun shines through them from behind
    float3 m_ = me.mean.rgb;
    float hi_ = max(m_.r, max(m_.g, m_.b)), full_ = (hi_ - min(m_.r, min(m_.g, m_.b))) / (hi_ + 0.02);
    // (gold and bronze: strongly coloured, between orange and yellow. Sand-coloured stone and wood are paler or redder: kept out)
    float gold_ = smoothstep(0.55, 0.75, full_) * smoothstep(0.58, 0.68, m_.g / (m_.r + 0.01)) * smoothstep(0.88, 0.76, m_.g / (m_.r + 0.01)) * step(m_.b, m_.g) * smoothstep(0.04, 0.1, hi_);
    float wall_metal = me.yes && !me.body && me.mean.a > 0.75 ? saturate(gold_ * gold) * metal * (1 - flat_) * saturate(materials) : 0;      // (gold: places.ini per level, 0 where sand or wood is taken for it)
    if (me.shine) wall_metal = max(wall_metal, bare * metal * saturate(materials));
    float water_ = me.yes && me.blend && !me.holes && !me.body ? smoothstep(1.15, 1.4, m_.b / (m_.r + 0.01)) * step(m_.r, m_.g) * smoothstep(0.6, 0.35, hi_) * flat_ * saturate(materials) : 0;   // (clearly blue and darkish: pale blue-grey stone is not water)
    water_ = saturate(water_ * water);                                    // (places.ini per level: 0 where blue tiles are taken for water)
    float leaf_ = me.yes && me.holes && !me.body && materials > 0 ? smoothstep(0.8, 0.55, me.mean.a) : 0;   // (most of the world is drawn with holes allowed; leaves really have them)
    leaf_ *= step(m_.b, m_.g * 1.05) * smoothstep(0.15, 0.3, full_);      // (and leaves are coloured: grey or black iron grates and railings are not leaves)
    if (leaf_ > 0.5) { gloss = 0; pool = 0; o.surface.w = max(o.surface.w, 0.9); }
    if (debug > 16.5) { o.air = float4(me.dens < 0.06 ? float3(1, 0, 0) : me.dens < 0.3 ? float3(1, 1, 0) : me.dens < 1 ? float3(0, 1, 0) : me.dens < 4 ? float3(0, 1, 1) : float3(0, 0, 1), 0) * 0.6; return o; }
    if (debug > 15.5) { o.air = float4(KIND_COLOR[(uint)me.kind] * 0.6, 0); return o; }   // (close-up kinds: grey stone, orange wood, yellow metal, pink skin, blue cloth)
    o.paint.rgb *= 1 - 0.65 * wall_metal;                                    // (metal gives light back as a mirror does, hardly as paint does)
    if (debug > 14.5) { o.air = float4(wall_metal, leaf_ * 0.4, water_, 0) * 0.6; return o; }   // (the materials: red metal, green leaves, blue water)
    if (water_ > 0) {
        pool = max(pool, water_); o.surface.xyz = normalize(lerp(o.surface.xyz, N, 0.9 * water_)); o.surface.w = lerp(o.surface.w, 0.1, water_);
        // the water moves: two sets of small waves drifting across each other (their slope tilts the surface a little)
        if (ripples > 0) {
            float3 w = in_world(P);
            float2 q1 = w.xz * 0.035 + float2(time * 0.21, time * 0.13), q2 = w.xz * 0.09 - float2(time * 0.17, time * -0.25);
            float h0 = lumps(float3(q1, 0)) + 0.5 * lumps(float3(q2, 3));
            float2 g = float2(lumps(float3(q1 + float2(0.08, 0), 0)) + 0.5 * lumps(float3(q2 + float2(0.08, 0), 3)) - h0,
                              lumps(float3(q1 + float2(0, 0.08), 0)) + 0.5 * lumps(float3(q2 + float2(0, 0.08), 3)) - h0) / 0.08;
            o.surface.xyz = normalize(o.surface.xyz - to_camera(float3(g.x, 0, g.y)) * 0.06 * ripples * water_ * saturate(1 - z / 1500));
        }
        o.paint.rgb *= lerp(1, float3(0.6, 0.75, 0.8), 0.5 * water_);       // (deep water takes the light in: darker, blue-green)
    }

    float near_ = saturate(1 - z / fade);
    // (a body's light is that of the round shape: rays start a little outside of the flat one, or it would shade itself in steps)
    float3 from = P + N * (0.25 + z * 0.001) + (me.yes && me.body ? round_ * 1.2 : 0), to_;
    o.ray.a = sun_color.g > 0.003 && dot(round_, sun) > -0.05 ? sunlight(from) * me.shade : 0;
    if (leaf_ > 0.01 && dot(N, sun) < -0.05 && sun_color.g > 0.003)        // (the sun behind a leaf: it glows in its own colour)
        o.light.rgb += sun_color * saturate(-dot(N, sun)) * 0.45 * leaf_ * leaves * step(m_.b, m_.g) * smoothstep(0.02, 0.06, m_.g) * sunlight(P - N * (0.25 + z * 0.001));
    if (near_ <= 0) return o;
    if (debug > 13.5) {                                                    // what stands before the sun. Red: a piece out of the picture, green: a body, blue: how far (per 100)
        Hit w = shoot(from, sun, 0.05, FAR_AWAY, SOLID, 0.1, false);
        o.air = w.yes ? float4(w.kept, w.body, frac(w.t / 100), 0) : 0;
        if (debug > 14.35) { o.air = float4(body_in(from, around(normalize(sun + g_up_ * 0.5), 60), 160), body_in(from, g_up_, 160), me.body, 0); return o; }      // (14.4: the shadows of bodies)
        if (debug > 14.1) o.air = w.yes ? float4(uint3(w.shape, w.shape / 12, w.shape / 144) % 12 / 11.0, 0) : 0;      // (14.2: which piece, for the log of GOWC_DRAWS)
        if (debug > 14.25 && w.yes) { const float3 q_ = from + sun * w.t; const float2 s_ = uv_of(q_); const float d_ = depth_at(s_) - q_.z; o.air = any(s_ != saturate(s_)) || q_.z < zn ? float4(0, 0, 0.5, 0) : d_ > q_.z * 0.01 + 3 ? float4(1, 0, 0, 0) : d_ > -q_.z * 0.01 - 3 ? float4(0, 1, 0, 0) : float4(0, 0, 1, 0); }      // (14.3: red: the camera sees through it, green: it is in the picture, blue: hidden or beside it)
        return o;
    }

    // rays to the fires
    float3 e = 0;
    // (below high, on what stands still: every other pixel by turns, twice as strong; the smoothing evens it out. Bodies move
    // and keep a short memory, so they get theirs every frame)
    const bool half_ = quality < 3.5 && !me.body, turn_ = (((px.x >> 1) + (px.y >> 1) + uint(frame)) & 1) != 0;
    const bool sparse = half_ && quality < 2.5;                             // (from high on every pixel: by turns a checkerboard showed on walls close to a torch)
    const int aims = quality > 3.5 ? 2 : sparse && !turn_ ? 0 : 1;
    float4 key4 = 0;
    [loop] for (int j = 0; j < aims && lights > 0; j++) {
        float3 f = lamplight(from, round_, to_) / aims * (sparse ? 2 : 1);
        key4 = g_key;
        o.light.rgb += f;
        o.way.xyz += to_ * dot(f, LUM);
    }
    // and anywhere: the light that comes by way of other surfaces and from the sky
    // below high: each pixel sends its new bounce ray every other frame (the ones kept from before fill in)
    // (high and below: by turns; the ones kept from before fill in, and how closed-in the spot is is kept with them)
    float old_z;
    float4 moved = t8.Load(int3(px, 0)), h0 = 0, h1 = 0;
    float2 was = was_at(uv, z, moved, old_z);
    bool had = false;
    if (keep > 0.5 && all(was == saturate(was))) {
        const int3 q = int3(clamp(int2(was * size.xy + float2(rnd(), rnd()) - 0.5), 0, int2(size.xy) - 1), 0);
        h1 = t7.Load(q);
        had = h1.z > 0.5 && abs(t5.Load(q).x - old_z) < 0.02 * old_z + 2;
        if (had) h0 = t6.Load(q);
    }
    // (by blocks of 16 x 16 pixels in turn, not by single ones: the card works on neighbours together and waits for the slowest, so that
    // rays left out here and there saved nothing. Half of the blocks each frame, a quarter when the card falls behind)
    const bool block_ = (((px.x >> 4) * 5 + (px.y >> 4) * 3 + uint(frame) * 3) & 7) < (thrift > 0.75 ? 2u : thrift > 0.35 ? 3u : 4u);
    const int tries = quality > 3.5 ? 2 : !had || block_ ? 1 : 0;
    Find best = (Find)0;
    float sum = 0, space_ = 0, count = 0;
    Hit h;
    [loop] for (int k = 0; k < tries; k++) {
        float3 dir = around(round_, 1);
        if (dot(dir, N) < 0) dir = reflect(dir, N);
        h = shoot(from, dir, 0.02, FAR_AWAY, quality > 2.5 ? SOLID | GLOW : SOLID, 0.2, false);   // (below high: the glows' light reaches the walls by the lights only)
        Find f;
        f.light = min(seen(h, from, dir, open_, false), 6);
        if (any(isnan(f.light))) f.light = 0;
        f.at_ = from + dir * h.t; f.n = h.yes ? h.n : -dir; f.weight = 0; f.rays = 1;
        float w = dot(f.light, LUM) * 3.14159;                            // (what it gives, over how likely the ray was)
        sum += w; count++;
        if (rnd() * sum < w) best = f;
        space_ += (h.yes ? lerp(1, saturate(h.t / radius), near_) : 1) / tries;
    }
    if (had) {
        Find f = read(h0, h1);
        f.light *= rescale;
        f.rays = min(f.rays, me.body ? 6 : 10);
        float w = gives(f, from, round_) * f.weight * f.rays;
        if (w > 0 && f.weight < 1e4) { sum += w; if (rnd() * sum < w) best = f; }
        count += f.rays;
    }
    float g_ = gives(best, from, round_);
    best.weight = g_ > 1e-5 ? min(sum / (count * g_), 60) : 0;
    best.rays = count;
    o.found = float4(in_world(best.at_), asfloat(pack_dir(to_world(best.n))));
    o.worth = float4(asfloat(pack_light(best.light)), best.weight, best.rays, 0);
    // a body's shadow in the light from all around. That light has no shadow of its own, nor have six torches together: Kratos seemed to
    // float. As a film crew's key light does it, the strongest fire near casts it, or the sun's side (way.a; graphics.hlsl lit)
    const float3 key_ = normalize((key4.a > 0.5 ? normalize(key4.xyz - from) : sun) + g_up_ * 0.5);
    o.way.a = !me.body && near_ > 0.3 && dot(N, key_) > 0.1 && body_in(from, around(key_, 60), 160) ? 1 : 0;
    if (tries < 1) space_ = h1.w;
    else if (me.body) space_ = lerp(space_, 1, 0.35);                     // (a face shades itself less than a corner does)
    o.light.a = o.worth.w = space_;

    // water mirrors; skin, leather and metal do as far as they are smooth
    float shiny_ = me.yes && me.body ? 1 : wall_metal > 0.25 ? 1 : 0;
    if (shiny_ > 0 && reflections > 0) {
        float3 n = normalize(lerp(round_, o.surface.xyz, 0.6));
        float rough_ = me.body ? abs(o.surface.w) : 0.5, hard = me.body ? metal_of(me.paint) : wall_metal, a = rough_ * rough_;
        float3 m = reflect(V, around(n, 2 / max(a * a, 1e-3)));
        if (dot(m, N) < 0) m = reflect(m, N);
        // (doors and shields on walls: old bronze, as bright as its texture is at that point. A smoother mirror showed so much sky that
        // the carving was gone, as if the texture had not loaded)
        float3 f0 = lerp(0.04, saturate(me.body ? me.paint * 2.2 + 0.1 : me.paint * 1.6), hard);
        float3 f = f0 + (max(1 - rough_, f0) - f0) * pow(1 - saturate(dot(n, -V)), 5);
        const float go = quality > 3.5 ? 1 : clamp(max(f.r, max(f.g, f.b)) * 5, 0.25, 1);      // (weak ones by chance)
        if (rnd() < go) {
        Hit g = shoot(from, m, 0.02, FAR_AWAY, SOLID | GLOW, rough_ * 0.5, false);
        float3 got;
        if (g.yes || !on_screen(from, m, got)) got = seen(g, from, m, open_, true);
        o.ray.rgb = min(got, 5) * f / go * near_ * reflections;
        }
    }
    if (reflections > 0 && max(pool, gloss) > 0.02) {
        // the lobe as wide as the surface is rough (GGX's width, a = rough^2): water nearly a mirror, honed stone a soft sheen
        float rr = lerp(gloss_rough, 0.05, pool), a2 = rr * rr * rr * rr;
        float3 m = reflect(V, around(normalize(lerp(N, o.surface.xyz, lerp(0.12, 0.3, pool))), clamp(2 / a2 - 2, 8, 6000)));
        if (dot(m, N) > 0) {
            float side_ = 1 - saturate(dot(N, -V));
            float f = pool * (lerp(0.25, 0.04, water_) + lerp(0.6, 0.92, water_) * pow(side_, 5)) + gloss * (0.16 + 0.6 * pow(side_, 3));      // (open water: Fresnel's own, faint looking down, a mirror toward the horizon)
            if (!half_ || turn_) {                                            // (below high: every other pixel, twice as strong)
                Hit g = shoot(from, m, 0.02, FAR_AWAY, SOLID | GLOW, rr * 0.1, false);
                float3 got;
                if (g.yes || !on_screen(from, m, got)) got = seen(g, from, m, open_, true);
                o.ray.rgb = min(got, lerp(most, 5, pool)) * f * flat_ * near_ * reflections * (half_ ? 2 : 1);
            }
        }
    }
    if (any(isnan(o.light)) || any(isnan(o.ray))) o.light = o.ray = float4(0, 0, 0, 1);
    if (any(isnan(o.worth)) || any(isnan(o.found.xyz))) o.found = o.worth = 0;
    if (any(isnan(o.surface))) o.surface = float4(N, 0.6);
    if (any(isnan(o.way)) || any(isnan(o.air)) || any(isnan(o.paint))) { o.way = o.air = 0; o.paint = float4(rough, 1); }
    return o;
}

// what the neighbours found, offered to this pixel; then the light that really arrives
struct Shared { float4 light : SV_Target0; float4 way : SV_Target1; };
Shared share(float4 p : SV_Position) {
    Shared o;
    uint2 px = uint2(p.xy);
    g_seed = (px.x * 9277u + px.y * 1973u + uint(frame) * 31337u + 77u) | 1u;
    rnd(); rnd();
    o.light = t3.Load(int3(px, 0)); o.way = t4.Load(int3(px, 0));
    float z = t1.Load(int3(px, 0)).r;
    if (sky(z) || z > fade) return o;
    float4 face = t5.Load(int3(px, 0));
    bool body = face.w < 0;
    float3 P = at(p.xy * size.zw, z), N = t2.Load(int3(px, 0)).xyz, R = body ? face.xyz : N;
    float3 from = P + N * (0.25 + z * 0.001) + (body ? R * 1.2 : 0);
    Find best = read(t6.Load(int3(px, 0)), t7.Load(int3(px, 0)));
    float own = gives(best, from, R), sum = own * best.weight * best.rays, count = best.rays;
    const int friends = quality > 3.5 ? 6 : quality > 1.5 ? 3 : 2;      // (medium: 3 since step 19)
    float wide = size.y * 0.03, turn = rnd() * 6.2831853;      // (wider reuse made correlated blotches)
    [loop] for (int i = 0; i < friends; i++) {
        float a = turn + i * 2.4, d = sqrt((i + rnd()) / friends) * wide + 1.5;
        int2 q = int2(p.xy + float2(cos(a), sin(a)) * d);
        if (any(q < 0) || any(q >= int2(size.xy))) continue;
        float zq = t1.Load(int3(q, 0)).r;
        float3 Nq = t2.Load(int3(q, 0)).xyz, Q = at((q + 0.5) * size.zw, zq);
        if (dot(N, Nq) < 0.85 || abs(dot(Q - P, N)) > 1 + z * 0.01 || (t5.Load(int3(q, 0)).w < 0) != body) continue;
        Find f = read(t6.Load(int3(q, 0)), t7.Load(int3(q, 0)));
        if (f.rays < 0.5) continue;
        // the same spot covers another share of this pixel's view than of the neighbour's
        float3 here = from - f.at_, there = Q + Nq * 0.25 - f.at_;
        float h2 = dot(here, here), t2_ = dot(there, there), ch = dot(f.n, here) / sqrt(h2 + 1e-4), ct = dot(f.n, there) / sqrt(t2_ + 1e-4);
        float turned = ch > 0.02 && ct > 0.02 ? ch / ct * t2_ / max(h2, 1e-3) : 0;
        if (turned > 6 || turned < 0.05) continue;
        f.rays = min(f.rays, 8);
        float w = gives(f, from, R) * f.weight * turned * f.rays;
        sum += w; count += f.rays;
        if (w > 0 && rnd() * sum < w) best = f;
    }
    float g = gives(best, from, R);
    if (g > 1e-5 && sum > 0) {
        float3 v = best.at_ - from;
        float d = length(v);
        v /= d;
        if (d < 2 || clear_(from, v, d * 0.995 - 0.6)) {
            float3 e = best.light * saturate(dot(R, v)) * min(sum / (count * g), 40) / 3.14159;
            e *= min(1, 5 / (dot(e, LUM) + 1e-4)) * bounce * saturate(1 - z / fade);
            o.light.rgb += e;
            o.way.xyz += v * dot(e, LUM);
        }
    }
    if (any(isnan(o.light)) || any(isnan(o.way))) { o.light = float4(0, 0, 0, 1); o.way = 0; }
    return o;
}
