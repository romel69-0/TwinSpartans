// The game's meshes come without directions at their corners, so every triangle would catch the light as a flat plate.
// This finds them: all triangles that meet in a point add up their directions (in a hash table, by place), and each
// corner gets the sum, unless the edge there is a sharp one. build.bat compiles it to rtx_cs.cso; src/rtx.cpp runs it
// over what was caught this frame and, once, over each piece that goes into the memory.
cbuffer C : register(b0) { uint mode, first, sharp_from, pad0; float tan_x, tan_y, crease_lo, crease_hi; };
ByteAddressBuffer verts : register(t0);
RWByteAddressBuffer table : register(u0);          // key, x, y, z
RWByteAddressBuffer norms : register(u1);          // one packed direction per vertex, 0: none
Texture2D<float4> pic : register(t1);
#define STRIDE 36
// modes 3..5: is a remembered piece solid all over? Two words per piece in table: the most its corners and its texture lack of full alpha
void lack(uint at, float a) { uint m = WaveActiveMax(uint((1 - saturate(a)) * 65535 + 0.5)), o; if (WaveIsFirstLane()) table.InterlockedMax(at, m, o); }
#define SLOTS 262144u

uint3 cell(float3 p) { return asuint(int3(round(p * 64))); }
uint hash1(uint3 c) { uint h = c.x * 73856093u ^ c.y * 19349663u ^ c.z * 83492791u; h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; return h; }
uint hash2(uint3 c) { uint h = c.x * 0x9E3779B1u + c.y * 0x85EBCA77u + c.z * 0xC2B2AE3Du; h ^= h >> 13; h *= 0x27D4EB2Fu; h ^= h >> 16; return h | 1u; }
float3 corner(uint i) { return asfloat(verts.Load3(i * STRIDE)) * float3(tan_x, tan_y, 1); }
uint pack_(float3 n) {                              // octahedral, 16 bits each
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    float2 e = n.z >= 0 ? n.xy : (1 - abs(n.yx)) * float2(n.x >= 0 ? 1 : -1, n.y >= 0 ? 1 : -1);
    uint2 u = uint2(round(e * 32767 + 32768));
    return u.x | u.y << 16;
}

[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID) {
    if (mode == 3) { if (id.x == 0) table.Store2(sharp_from * 8, uint2(0, 0)); return; }
    if (mode == 4) {                                // sharp_from: its slot, pad0: its triangles
        const uint i = (first + id.x * 3) * STRIDE;
        if (id.x >= pad0 || !any(verts.Load3(i) | verts.Load3(i + STRIDE) | verts.Load3(i + 2 * STRIDE))) return;      // (never written: a strip's end)
        lack(sharp_from * 8, min(asfloat(verts.Load(i + 32)), min(asfloat(verts.Load(i + STRIDE + 32)), asfloat(verts.Load(i + 2 * STRIDE + 32)))));
        return;
    }
    if (mode == 5) {
        uint2 d;
        pic.GetDimensions(d.x, d.y);
        if (all(id.xy < d)) lack(sharp_from * 8 + 4, pic.Load(int3(id.xy, 0)).a);
        return;
    }
    if (mode == 0) { table.Store4(id.x * 16, uint4(0, 0, 0, 0)); return; }
    uint at = first + id.x * 3;
    float3 p[3] = {corner(at), corner(at + 1), corner(at + 2)};
    float3 n = cross(p[1] - p[0], p[2] - p[0]);
    float area = length(n);
    if (!(area > 1e-7)) { if (mode == 2) norms.Store3(at * 4, uint3(0, 0, 0)); return; }
    n /= area;
    for (uint i = 0; i < 3; i++) {
        uint3 c = cell(p[i]);
        // two sums per point: the directions as the triangles are wound, and all turned towards the camera. Mirrored halves of a body
        // are wound the other way round: along their seam the first sum cancels out (a hard crease down every back and face), and
        // there the second one is the longer. Everywhere else the first is, which is right at the outline too
        float3 both[2] = {float3(0, 0, 0), float3(0, 0, 0)};
        [unroll] for (uint v = 0; v < 2; v++) {
        const uint h = hash1(c) ^ (v * 0x9E3779B1u), key = hash2(c) ^ (v * 0x5bd1e994u);
        const float3 m = v && dot(n, p[0]) > 0 ? -n : n;
        [loop] for (uint k = 0; k < 12; k++) {
            uint slot = ((h + k) % SLOTS) * 16, was;
            if (mode == 1) {
                table.InterlockedCompareExchange(slot, 0, key, was);
                if (was != 0 && was != key) continue;
                // by the angle at that corner, so that it does not matter how a face is cut into triangles
                float3 a = normalize(p[(i + 1) % 3] - p[i]), b = normalize(p[(i + 2) % 3] - p[i]);
                int3 q = int3(m * acos(clamp(dot(a, b), -1, 1)) * 65536);
                uint o;
                table.InterlockedAdd(slot + 4, asuint(q.x), o); table.InterlockedAdd(slot + 8, asuint(q.y), o); table.InterlockedAdd(slot + 12, asuint(q.z), o);
                break;
            }
            uint4 e = table.Load4(slot);
            if (e.x == 0) break;
            if (e.x == key) { both[v] = float3(asint(e.yzw)); break; }
        }
        }
        if (mode == 1) continue;
        float3 sum = length(both[1]) > length(both[0]) * 1.25 ? both[1] : both[0];
        float l = length(sum);
        float3 s = l > 1 ? sum / l : n;
        if (dot(s, n) < 0) s = -s;
        s = normalize(lerp(n, s, smoothstep(crease_lo, crease_hi, dot(s, n))) + n * 1e-4);
        norms.Store((at + i) * 4, pack_(normalize(s / float3(tan_x, tan_y, 1))));      // (so that the instance's matrix turns it the right way)
    }
}
