// Shaders of the modern graphics option (src/graphics.cpp). Saved changes are picked up while the game runs.
// The ray tracing itself is in rtx.hlsl; here are its clean-up (past, smooth), the older effects and the final picture.
#include "shared.hlsl"

struct Prep { float4 c : SV_Target0; float z : SV_Target1; };
Prep prep(float4 p : SV_Position) {
    Prep o;
    float d = t1.Load(int3(p.xy, 0)).r;
    o.c = float4(to_light(t0.Load(int3(p.xy, 0)).rgb), 1);
    o.z = zn * zf / (zf - d * (zf - zn));
    return o;
}

// the surface's direction from the depth: of each pair of neighbours the one on the same surface
float3 normal_at(int2 c) {
    int2 hi = int2(size.xy) - 1;
    c = clamp(c, 0, hi);
    float z = t1.Load(int3(c, 0)).r;
    float l = t1.Load(int3(max(c.x - 1, 0), c.y, 0)).r, r = t1.Load(int3(min(c.x + 1, hi.x), c.y, 0)).r;
    float u = t1.Load(int3(c.x, max(c.y - 1, 0), 0)).r, d = t1.Load(int3(c.x, min(c.y + 1, hi.y), 0)).r;
    float2 uv = (c + 0.5) * size.zw;
    float3 p = at(uv, z);
    float3 dx = abs(l - z) < abs(r - z) ? p - at(uv - float2(size.z, 0), l) : at(uv + float2(size.z, 0), r) - p;
    float3 dy = abs(u - z) < abs(d - z) ? at(uv - float2(0, size.w), u) - p : p - at(uv + float2(0, size.w), d);
    float3 n = cross(dy, dx);       // x right, y up, z forward: towards the camera
    return n / max(length(n), 1e-9);
}
static const int2 AROUND[8] = {int2(2, 0), int2(-2, 0), int2(0, 2), int2(0, -2), int2(4, 4), int2(-4, 4), int2(4, -4), int2(-4, -4)};
float4 normals(float4 p : SV_Position) : SV_Target {   // smoothed over a few pixels, so flat polygons show less
    int2 c = int2(p.xy);
    float z = t1.Load(int3(c, 0)).r;
    float3 n0 = normal_at(c), n = n0;
    [unroll] for (int i = 0; i < 8; i++) {
        int2 q = c + AROUND[i];
        float zq = t1.Load(int3(clamp(q, 0, int2(size.xy) - 1), 0)).r;
        float3 m = normal_at(q);
        n += m * saturate(1 - abs(zq - z) / (0.01 * z)) * saturate(dot(m, n0) * 3 - 1.5);
    }
    return float4(n / max(length(n), 1e-9), 1);
}

// near surfaces shut out light (a) and give off their own colour (rgb)
float4 gi(float4 p : SV_Position) : SV_Target {
    float2 uv = p.xy * size.zw;
    float z = t1.Load(int3(p.xy, 0)).r;
    if (sky(z)) return float4(0, 0, 0, 1);
    float3 P = at(uv, z), N = t2.Load(int3(p.xy, 0)).xyz;
    float rnd = noise(p.xy), turn = rnd * 6.2831853;
    float reach = radius * 3;                                       // the light comes from farther than the dark
    float px = min(reach / (z * tan_y) * 0.5, 0.35);                // as a share of the picture's height
    float occ = 0, w = 0;
    float3 light = 0;
    const int M = 20;
    [loop] for (int i = 0; i < M; i++) {
        float r = (i + frac(rnd * 7.31 + 0.5)) / M;
        float a = turn + i * 2.3999632;
        float2 q = uv + float2(cos(a) * size.y * size.z, sin(a)) * (r * r * px + 1.5 * size.w);
        if (any(q != saturate(q))) continue;
        float3 v = at(q, depth_at(q)) - P;
        float d = length(v) + 1e-4;
        v /= d;
        float face = dot(N, v);
        occ += saturate(face * 1.1 - 0.1) * saturate(1 - d / radius) * (1 - r * 0.5);
        w += 1 - r * 0.5;
        if (face > 0.02 && d < reach) {
            float3 Nq = t2.Load(int3(q * size.xy, 0)).xyz;
            light += min(t0.SampleLevel(lin, q, 0).rgb, 6) * face * saturate(dot(Nq, -v) + 0.15) * saturate(1 - d / reach);
        }
    }
    float near_ = saturate(1 - z / fade);
    return float4(light / M * 4 * near_, lerp(1, saturate(1 - 2.6 * occ / max(w, 1)), near_));
}

// sun shadows (a) and reflections on floors (rgb): rays walked over the depth picture
float4 rays(float4 p : SV_Position) : SV_Target {
    float2 uv = p.xy * size.zw;
    float z = t1.Load(int3(p.xy, 0)).r;
    if (sky(z)) return float4(0, 0, 0, 1);
    float3 P = at(uv, z), N = t2.Load(int3(p.xy, 0)).xyz;
    float rnd = noise(p.xy + 17.3), near_ = saturate(1 - z / fade);
    float lit = 1;
    P += N * (0.3 + z * 0.0012);
    if (shadows > 0 && dot(N, sun) > 0.02) {
        const int M = 28;
        [loop] for (int i = 0; i < M; i++) {
            float t = (i + rnd) / M;
            t = t * t * sun_len + 0.4;
            float3 q = P + sun * t;
            float2 s = uv_of(q);
            if (q.z < zn || any(s != saturate(s))) break;
            float gap = q.z - depth_at(s);
            if (gap > 0.15 + t * 0.02 + z * 0.0006 && gap < 10 + t * 0.35) { lit = smoothstep(0.35, 1, t / sun_len); break; }
        }
    }
    float3 refl = 0;
    float level_ = saturate((dot(N, float3(right.y, up.y, fwd.y)) - 0.75) * 5);      // how much the surface faces the sky
    if (reflections > 0 && level_ > 0) {
        float3 V = normalize(P), R = reflect(V, N);
        float fres = 0.03 + 0.97 * pow(1 - saturate(dot(N, -V)), 5);
        const int M = 36;
        float last = 0;
        [loop] for (int i = 0; i < M; i++) {
            float t = (i + rnd) / M;
            t = t * t * 420 + 1;
            float3 q = P + R * t;
            float2 s = uv_of(q);
            if (q.z < zn || any(s != saturate(s))) break;
            float gap = q.z - depth_at(s);
            if (gap > 0.2 && gap < 4 + (t - last) * 1.5) {
                float2 e = saturate(min(s, 1 - s) * 8);
                refl = min(t0.SampleLevel(lin, s, 0).rgb, 4) * e.x * e.y * saturate(1 - t / 430) * fres * level_ * near_;
                break;
            }
            last = t;
        }
    }
    return float4(refl, lerp(1, lit, near_));
}

float4 blur(float4 p, int2 dir) {   // keeps to one surface
    int2 c = int2(p.xy), hi = int2(size.xy) - 1;
    float z = t1.Load(int3(c, 0)).r;
    float3 n = t2.Load(int3(c, 0)).xyz;
    float4 s = t0.Load(int3(c, 0));
    float w = 1;
    [unroll] for (int i = -5; i <= 5; i++) {
        if (i == 0) continue;
        int2 q = clamp(c + dir * i, 0, hi);
        float k = exp(-i * i / 14.0) * saturate(1 - abs(t1.Load(int3(q, 0)).r - z) / (0.004 * z + 0.6 * abs(i))) * pow(saturate(dot(n, t2.Load(int3(q, 0)).xyz)), 8);
        s += t0.Load(int3(q, 0)) * k;
        w += k;
    }
    return s / w;
}
float4 blur_x(float4 p : SV_Position) : SV_Target { return blur(p, int2(1, 0)); }
float4 blur_y(float4 p : SV_Position) : SV_Target { return blur(p, int2(0, 1)); }

// ---------------------------------------------------------------- the rays' noise
// One ray per pixel and frame is a noisy picture. past: each point's result is averaged with what the same point had in
// the frames before (found with the game's motion and the camera's). smooth: then over ever wider neighbourhoods of the
// same surface, less where many frames have come together.
struct Past { float4 a : SV_Target0; float4 b : SV_Target1; float4 n : SV_Target2; float4 c : SV_Target3; float4 d : SV_Target4; };
void spread(Texture2D<float4> t, int2 c, out float4 lo, out float4 hi) {      // what the neighbours make likely
    float4 m = 0, q = 0;
    [unroll] for (int y = -2; y <= 2; y++) [unroll] for (int x = -2; x <= 2; x++) {
        float4 v = t.Load(int3(clamp(c + int2(x, y) * 2, 0, int2(size.xy) - 1), 0));
        m += v; q += v * v;
    }
    m /= 25;
    float4 d = sqrt(max(q / 25 - m * m, 0));
    lo = m - d * 1.25 - 0.02; hi = m + d * 1.25 + 0.02;
}
Past past(float4 p : SV_Position) {
    Past o;
    int2 c = int2(p.xy);
    float2 uv = p.xy * size.zw;
    float z = t1.Load(int3(c, 0)).r;
    o.a = t0.Load(int3(c, 0));
    o.b = t3.Load(int3(c, 0));
    o.c = t8.Load(int3(c, 0)); o.d = t10.Load(int3(c, 0));
    float now_ = dot(o.a.rgb, LUM);
    o.n = float4(min(z, 60000), 1, min(now_, 200), min(now_ * now_, 40000));                                     // a: distance, frames, brightness and its square
    float4 lo, hi;
    spread(t0, c, lo, hi);
    o.a = min(o.a, hi * 2);                                                    // (one ray that met something very bright)
    if (keep < 0.5) return o;
    float4 P = float4(at(uv, z), 1), q = float4(dot(back[0], P), dot(back[1], P), dot(back[2], P), 1);
    float2 was = float2(q.x / (q.z * last_tan.x) * 0.5 + 0.5, 0.5 - q.y / (q.z * last_tan.y) * 0.5);
    float4 m = t7.Load(int3(c, 0));
    if (m.w > 0.5) was = uv + m.xy * float2(0.5, -0.5);                        // (moving things have their own way)
    if (q.z < zn || any(was != saturate(was))) return o;
    // how far the history's distance may differ: as much as the surface's own slope across a pixel and a half, plus a little.
    // A fixed 2 % + 2 units let the wall behind a thin railing or a fast body leak into it (shimmer, ghost trails)
    float zx = abs(t1.Load(int3(min(c.x + 1, int(size.x) - 1), c.y, 0)).r - t1.Load(int3(max(c.x - 1, 0), c.y, 0)).r);
    float zy = abs(t1.Load(int3(c.x, min(c.y + 1, int(size.y) - 1), 0)).r - t1.Load(int3(c.x, max(c.y - 1, 0), 0)).r);
    float tol = 0.006 * q.z + 0.4 + max(zx, zy) * 0.75;
    float2 f = was * size.xy - 0.5;
    int2 base = int2(floor(f));
    f -= base;
    float4 a = 0, b = 0, way = 0, air = 0;
    float w = 0, n = 0;
    float2 m2 = 0;
    [unroll] for (int i = 0; i < 4; i++) {
        int2 d = int2(i & 1, i >> 1), k = base + d;
        if (any(k < 0) || any(k >= int2(size.xy))) continue;
        float4 old = t6.Load(int3(k, 0));
        float g = (d.x ? f.x : 1 - f.x) * (d.y ? f.y : 1 - f.y) * (abs(old.x - q.z) < tol ? 1 : 0);
        a += t4.Load(int3(k, 0)) * g; b += t5.Load(int3(k, 0)) * g; way += t9.Load(int3(k, 0)) * g; air += t11.Load(int3(k, 0)) * g; n += old.y * g; m2 += old.zw * g; w += g;
    }
    if (w < 0.05) return o;
    a.rgb *= rescale; b.rgb *= rescale; way.xyz *= rescale; air.rgb *= rescale; m2 *= float2(rescale, rescale * rescale);      // (an area with another exposure)
    a /= w; b /= w; way /= w; air /= w; n = min(n / w + 1, m.w > 0.5 ? 8 : 48);      // (what moves by itself: a short past, no trail)
    float2 mom = lerp(m2 / w, float2(now_, now_ * now_), max(1 / n, 0.12));
    // the past may not be far from what the neighbours say now: within about two of their spreads, fully. Half kept (as it was),
    // old light lingered in patches where a lamp went out or a body passed, and edges of the patches showed for seconds
    // (what they say now: each one's own quick average of about 8 frames, as NVIDIA's ReLAX does it. Measured against this one frame's
    // few rays, as it was, the noise itself pulled the past about, and still walls boiled)
    float fm = 0, fq = 0, fw = 0;
    [unroll] for (int y = -2; y <= 2; y++) [unroll] for (int x = -2; x <= 2; x++) {
        float4 e = t6.Load(int3(clamp(base + int2(x, y) * 2, 0, int2(size.xy) - 1), 0));
        float g = abs(e.x - q.z) < 0.02 * q.z + 2 && e.y > 0.5 ? 1 : 0;
        fm += e.z * g * rescale; fq += e.z * e.z * g * rescale * rescale; fw += g;
    }
    if (fw > 3) {
        fm = lerp(fm / fw, mom.x, 0.2); fq /= fw;
        const float room = sqrt(max(fq - fm * fm, 0)) * 1.5 + fm * 0.12 + 0.01, l = dot(a.rgb, LUM);
        a.rgb *= clamp(l, fm - room, fm + room) / max(l, 1e-4);
    }
    const float mid_ = (lo.w + hi.w) * 0.5, half_ = (hi.w - lo.w) * 0.8;
    a.w = lerp(a.w, clamp(a.w, mid_ - half_, mid_ + half_), 0.3);
    spread(t3, c, lo, hi);
    b = lerp(b, clamp(b, lo, hi), 0.6);
    o.a = lerp(a, o.a, 1 / n);
    o.b = lerp(b, o.b, max(1 / n, 0.06));
    o.c = lerp(way, o.c, float4((1 / n).xxx, max(1 / n, 0.12)));                // (a: a body's shade, which walks along)
    o.d = lerp(air, o.d, max(1 / n, 0.05));
    if (any(isnan(o.c)) || any(isnan(o.d))) o.c = o.d = 0;
    if (any(isnan(o.a)) || any(isnan(o.b))) { o.a = float4(0, 0, 0, 1); o.b = float4(0, 0, 0, 1); }
    o.n.y = n; o.n.zw = any(isnan(mom)) ? 0 : mom;
    return o;
}
struct Four { float4 a : SV_Target0; float4 b : SV_Target1; float4 c : SV_Target2; float4 d : SV_Target3; };
// the direction that counts when light is spread over a surface: a body's is the round one, not its flat plates'
float4 side(int2 q) { float4 f = t7.Load(int3(q, 0)); return f.w < 0 ? float4(f.xyz, 1) : float4(t2.Load(int3(q, 0)).xyz, 0); }
Four smooth(float4 p : SV_Position) {
    Four o;
    int2 c = int2(p.xy), hi = int2(size.xy) - 1;
    float z = t1.Load(int3(c, 0)).r, n = t4.Load(int3(c, 0)).y;
    const float4 own_side = side(c);
    float3 N = own_side.xyz, P = at(p.xy * size.zw, z);
    o.a = t0.Load(int3(c, 0)); o.b = t3.Load(int3(c, 0)); o.c = t5.Load(int3(c, 0)); o.d = t6.Load(int3(c, 0));
    float w = 1, wb = 1, wc = 1, wd = 1, own = dot(o.a.rgb, LUM);
    // how different a neighbour may be: as much as the rays' results differ here from frame to frame (SVGF, Schied et al. 2017).
    // A shadow's edge that has settled stays sharp, a spot that still boils is spread out
    float sd = 0, sw = 0;
    [unroll] for (int j = -1; j <= 1; j++) [unroll] for (int i = -1; i <= 1; i++) {
        float4 m = t4.Load(int3(clamp(c + int2(i, j) * 2, 0, hi), 0));
        float k = abs(m.x - z) < 0.02 * z + 2 ? 1 : 0.001;
        sd += max(m.w - m.z * m.z, 0) * k; sw += k;
    }
    float loose = 0.02 + own * 0.06 + sqrt(sd / sw) * 2.5 / (1 + step_ * 0.35) * lerp(2.5, 1, saturate(n / 12)) + (n < 5 ? 0.3 + own : 0);
    float flat_ = 0.35 + z * 0.0016 * step_;
    // the sun is seen or not: after n frames the share still errs by this much, and only so much may be evened out
    float doubt = 0.04 + 1.6 * sqrt(max(o.b.a * (1 - o.b.a), 0.02) / min(n, 16)) + (n < 5 ? 0.6 : 0);
    [unroll] for (int y = -2; y <= 2; y++) [unroll] for (int x = -2; x <= 2; x++) {
        if ((x == 0 && y == 0) || x * x + y * y > (step_ > 2.5 ? 4 : 5)) continue;
        int2 q = c + int2(x, y) * int(step_);
        if (any(q < 0) || any(q > hi)) continue;
        float zq = t1.Load(int3(q, 0)).r;
        float3 Q = at((q + 0.5) * size.zw, zq);
        float g = exp(-(x * x + y * y) * 0.35), kd = g * exp(-abs(zq - z) / (40 + 0.2 * z));      // (the air is soft, whatever is behind)
        const float4 other = side(q);
        float k = g * exp(-abs(dot(Q - P, N)) / (flat_ + own_side.w * 2)) * pow(saturate(dot(N, other.xyz)), own_side.w > 0.5 ? 8 : 24) * (other.w == own_side.w ? 1 : 0);
        float4 a = t0.Load(int3(q, 0)), b = t3.Load(int3(q, 0));
        float ka = k * exp(-abs(dot(a.rgb, LUM) - own) / loose), kb = k * (step_ > 4.5 ? 0.15 : 1) * exp(-abs(b.a - o.b.a / wb) / doubt);
        const float kc = k * (step_ > 2.5 ? 0.1 : 1);
        o.a += a * ka; o.c += t5.Load(int3(q, 0)) * float4(ka.xxx, kc); w += ka; wc += kc;
        o.d += t6.Load(int3(q, 0)) * kd; wd += kd;
        o.b += b * kb; wb += kb;
    }
    o.a /= w; o.b /= wb; o.c /= float4(w.xxx, wc); o.d /= wd;
    return o;
}

// ---------------------------------------------------------------- the ray traced picture
// The game paints its light into the scene. Part of that stays (base); on top comes what the rays found, each surface
// answering with its own colour. a: how far the brightness meter below may touch the point (not the sky, not fire).
float shiny(float3 n, float3 v, float3 l, float rough) {               // a highlight (GGX, simplified visibility)
    float3 h = normalize(l + v);
    float a = rough * rough, a2 = a * a, nh = saturate(dot(n, h)), lh = saturate(dot(l, h)), d = nh * nh * (a2 - 1) + 1;
    return min(a2 / (d * d) / (max(lh * lh, 0.1) * (rough * 4 + 2)), 12) * (0.04 + 0.96 * pow(1 - lh, 5)) * saturate(dot(n, l));
}
// ---------------------------------------------------------------- the sky
// A sky as it is: brighter and paler towards the horizon, a glow around the sun, its own clouds drifting in the wind and lit
// by the sun from above, stars at night. Its colour and brightness are those of the level's own painted sky around the
// point, so every place keeps its mood; the painted mountains and the clouds low over the horizon stay as they were.
float3 new_sky_at(float3 V, float3 painted, float3 around_) {
    float3 d = normalize(right * V.x + up * V.y + fwd * V.z), s = normalize(right * sun.x + up * sun.y + fwd * sun.z);
    float h = d.y, mu = dot(d, s), l_ = dot(around_, LUM) + 1e-4;
    float night = saturate((sun_color.b - sun_color.r) / (dot(sun_color, LUM) + 0.01) * 2);
    // what the makers painted here, over the colour around it: statues, mountains, their clouds. It stays, in the new light
    float3 detail = clamp(painted / (around_ + 1e-4), 0, 4);
    float busy = saturate(abs(log(dot(detail, LUM) + 1e-3)) * 2.5);
    // the gradient: the colour of the painted sky about here, a little deeper overhead and paler low down
    // (an area may have a sky of its own, another time of day: its two colours, with what is painted as shapes in it)
    const float up2 = pow(saturate(h + 0.02), 0.45);
    if (sky_own > 0.5) { around_ = lerp(sky_low, sky_high, up2); l_ = dot(around_, LUM) + 1e-4; }
    float3 hue = around_ / l_;
    float3 deep = lerp(hue, hue * float3(0.8, 0.92, 1.18), 0.6 * (1 - night)), pale = lerp(hue, dot(hue, LUM), 0.3);
    float3 c = sky_own > 0.5 ? around_ * detail : lerp(pale * 1.12, deep * 0.9, up2) * l_ * detail;
    // the air lit by the sun: a wide glow and a closer one, warmer when the sun is low
    float3 sc = sun_color / (dot(sun_color, LUM) + 1e-3), low_ = lerp(float3(1.2, 0.9, 0.7), 1, saturate(s.y * 3));
    c += l_ * sc * low_ * (pow(saturate(mu), 6) * 0.22 + pow(saturate(mu), 64) * 0.5) * (1 - 0.6 * night);
    c += sun_color * pow(saturate(mu), 2500) * 1.5 * step(0, s.y) * (1 - busy);                 // the disc
    // stars where the night is clear and nothing is painted
    float3 cell = floor(d * 420);
    c += night * step(0.9975, hash(cell)) * smoothstep(0.02, 0.2, h) * l_ * 4 * (1 - busy) * (0.6 + 0.4 * sin(time * 3 + hash(cell + 7) * 40));
    // the clouds: a layer high above, seen from below; each lit by how much cloud lies between it and the sun. Thin where
    // the makers painted something
    if (clouds > 0 && h > 0.01) {
        float2 q = cloud_uv(eye, d);
        float k = cloud_cover(clouds_at(q, 5));
        if (k > 0) {
            float toward = cloud_cover(clouds_at(q + s.xz * 0.04, 5)), lit_ = exp(-toward * 2.2);
            float3 shade = l_ * lerp(hue, dot(hue, LUM), 0.6) * 0.72, bright_ = l_ * sc * low_ * (1.15 + 0.9 * pow(saturate(mu), 8));
            float3 cc = lerp(shade, bright_ * (1 - 0.7 * night) + shade * 0.3, lit_);
            c = lerp(c, cc, k * smoothstep(0.01, 0.12, h) * min(clouds, 1) * (1 - busy * 0.85) * 0.85);
        }
    }
    return min(c, sky_own > 0.5 ? around_ * (detail + 3) : painted * 1.6 + l_ * 0.6);                                                   // (never much brighter than it was)
}
// The eclipse: the moon goes before the sun. A bright sickle, then the black disc with a burning rim and the corona's streamers
float3 eclipsed(float3 c, float3 d, float3 s) {
    if (dot(d, s) < 0.5) return c;
    const float3 a = normalize(cross(s, float3(0, 1, 0))), b = cross(a, s); const float2 q = float2(dot(d, a), dot(d, b)) / 0.048, m = q - float2(moon_off, moon_off * 0.25);
    const float r = length(q), rm = length(m), px_ = 2 * tan_y * size.w / 0.048 + 0.01, total = smoothstep(0.35, 0.02, abs(moon_off));
    const float sun_ = smoothstep(1 + px_, 1 - px_, r), moon_ = smoothstep(1.03 + px_, 1.03 - px_, rm);
    const float2 w = q / max(r, 1e-3);
    const float ray = lumps(float3(w * 2.2, time * 0.03)) * 0.55 + lumps(float3(w * 6.5, 4 - time * 0.05)) * 0.45, out_ = max(r - 1, 0);
    const float corona = exp(-out_ * lerp(3.4, 0.75, smoothstep(0.3, 0.75, ray))) * (0.35 + 1.1 * ray) + 0.10 * exp(-out_ * 0.35);
    c += total * corona * float3(0.80, 0.90, 1.10) * 0.75;
    c += total * exp(-abs(r - 1.03) * 26) * float3(2.6, 1.05, 0.42);                          // the rim: the sun's own fire
    c = lerp(c, float3(14, 12.5, 10), sun_ * (1 - moon_));
    c = lerp(c, float3(0.004, 0.005, 0.009), moon_ * max(sun_, total));
    return c + (1 - total) * eclipse * exp(-out_ * 0.8) * float3(1.0, 0.8, 0.55) * 0.35 * (1 - moon_ * sun_);
}
// The sky of any hour (graphics.cpp, the clock): the hour's own gradient, red where the sun went down, the moon with its seas,
// stars and the milky way that turn through the night. What the makers painted stays as shapes in it
float3 hour_sky(float3 d, float3 painted, float3 around_, float other_) {   // other_: how far this hour is from the painted one
    const float3 s = normalize(right * sun.x + up * sun.y + fwd * sun.z);
    const float h = max(d.y, 0), mu = dot(d, s), stars = saturate(hours - 1), night = stars;
    float3 base_ = lerp(sky_low, sky_high, pow(saturate(h + 0.01), 0.5));
    const float side = saturate(dot(normalize(d.xz + 1e-5), normalize(s.xz + 1e-5)) * 0.5 + 0.5);
    base_ += sunset * float3(0.95, 0.30, 0.05) * pow(side, 4) * exp(-h * 6) + sunset * float3(0.30, 0.09, 0.14) * exp(-abs(h - 0.16) * 7) * (0.35 + 0.65 * side);
    const float l_ = dot(base_, LUM);
    float shape = clamp(dot(painted, LUM) / (dot(around_, LUM) + 1e-3), 0.3, 2.2);
    shape = lerp(1, max(shape, 0.55), 0.45 - 0.35 * other_);
    const float busy = saturate(abs(log(shape)) * 3);
    const float3 sc = sun_color / (dot(sun_color, LUM) + 1e-3), lit_by = lerp(sc, float3(1.35, 0.62, 0.32), sunset * 0.6);
    float3 c = base_;
    c += l_ * lit_by * (pow(saturate(mu), 6) * 0.35 + pow(saturate(mu), 64) * 0.9) * saturate(dot(sun_color, LUM) * 4) * (1 - 0.75 * night);
    if (stars > 0) {
        // the heavens turn about the pole, a tilted one
        const float3 pole = float3(0, 0.62, 0.785); float cs, sn; sincos(heaven, sn, cs);
        const float3 e = d * cs + cross(pole, d) * sn + pole * dot(pole, d) * (1 - cs);
        const float band = exp(-pow(dot(e, normalize(float3(0.75, 0.25, 0.6))), 2) * 22), dust = lumps(e * 9) * 0.6 + lumps(e * 23) * 0.4;
        c += stars * smoothstep(0.02, 0.35, h) * band * smoothstep(0.35, 0.8, dust) * float3(0.055, 0.062, 0.085);
        const float3 g = e * 210, cell = floor(g), o_ = frac(g) - 0.5; const float r = hash(cell);
        const float there = step(0.985 - 0.02 * band - 0.012 * eclipse, r), big = pow(hash(cell + 11), 6);
        const float dot_ = saturate(1 - length(o_) * (3.2 - 1.4 * big));
        c += stars * smoothstep(0.02, 0.2, h) * there * dot_ * dot_ * (0.35 + 3 * big) * (0.75 + 0.25 * sin(time * 2.5 + r * 900)) * lerp(float3(0.7, 0.85, 1.25), float3(1.2, 0.95, 0.7), hash(cell + 5)) * (1 - busy);
        // the moon: a ball with its dark seas, lit a little from one side
        const float3 a = normalize(cross(s, float3(0, 1, 0))), b = cross(a, s); const float2 q = float2(dot(d, a), dot(d, b)) / lerp(0.034, 0.055, blood); const float rr = dot(q, q);
        const float full = moon_off < 3 ? 0 : saturate(dot(sun_color, LUM) * 1.5);
        if (mu > 0) c += full * lerp(float3(0.10, 0.13, 0.19), float3(0.20, 0.026, 0.014), blood) * exp(-max(sqrt(rr) - 1, 0) * 0.55) * 0.9;
        if (mu > 0 && rr < 1.1) {
            const float3 n = float3(q, sqrt(saturate(1 - rr)));
            const float seas = smoothstep(0.42, 0.62, lumps(n * 2.1 + 4.7) * 0.65 + lumps(n * 5.3 + 1.3) * 0.35), spots = lumps(n * 14) * 0.25;
            c = lerp(c, lerp(float3(1.0, 0.97, 0.90) * 1.9, float3(1.9, 0.20, 0.07), blood) * (1 - 0.5 * seas - spots * 0.5) * saturate(0.25 + dot(n, normalize(float3(-0.45, 0.35, 0.85)))), full * smoothstep(1.1, 0.96, rr));
        }
    } else if (moon_off > 3) c += sun_color * (pow(saturate(mu), 2500) * 4 + pow(saturate(mu), 400) * 0.35);
    if (clouds > 0 && d.y > 0.01) {
        const float2 q = cloud_uv(eye, d); const float k = cloud_cover(clouds_at(q, 5));
        if (k > 0) {
            const float toward = cloud_cover(clouds_at(q + s.xz * 0.04, 5)), lit_ = exp(-toward * 2.2);
            const float3 shade = lerp(base_, l_, 0.5) * 0.62, bright_ = lerp(l_, dot(sky_low, LUM), 0.6 - 0.4 * night) * lit_by * (1.25 + 1.6 * pow(saturate(mu), 5)) * (1 - 0.4 * night);
            c = lerp(c, lerp(shade, bright_ + shade * 0.3, lit_), k * smoothstep(0.01, 0.14, d.y) * min(clouds, 1) * 0.88);
        }
    }
    c *= shape;
    return moon_off < 3 ? lerp(c, eclipsed(c, d, s), shown) : c;
}
// The bolt and the clouds it lights, from the skyline up
float3 bolt_sky(float3 d) {
    if (flash_now < 0.004) return 0;
    const float off = atan2(d.x, d.z) - bolt_side, a = off - 6.2831853 * round(off / 6.2831853), e = d.y;
    float x = 0, k = 0.16, f = 5;
    [unroll] for (int i = 0; i < 5; i++) { x += (lumps(float3(e * f, bolt_seed, i * 7.3)) - 0.5) * k; k *= 0.55; f *= 2.3; }
    const float w = 1.6 * tan_y * size.w, branch = 0.18 + 0.2 * hash(float3(bolt_seed, 3, 5)), y = max(branch - e, 0);
    float l = saturate(1.6 - abs(a - x) / w) + 0.0035 / (abs(a - x) + 0.012);
    if (e < branch) l += saturate(1.1 - abs(a - x - y * 0.7 - (lumps(float3(e * 40, bolt_seed, 50)) - 0.5) * 0.05) / w) * saturate(1 - y * 7) * 0.6;       // (a side arm that dies out)
    l *= smoothstep(0.75, 0.45, e) * step(-0.05, e);
    const float cloud = exp(-(a * a * 2.5 + (e - 0.35) * (e - 0.35) * 5)) * (0.35 + 1.1 * lumps(float3(d.xz / (abs(e) + 0.25) * 2.2, bolt_seed)));
    return (l * 5 * saturate(flash_now * 2.5) + cloud * 0.55 * flash_now) * float3(0.78, 0.86, 1.2);
}
float4 lit(float4 p : SV_Position) : SV_Target {
    int3 px = int3(p.xy, 0);
    float3 c = t0.Load(px).rgb, air = t9.Load(px).rgb;
    float z = t1.Load(px).r;
    if (sky(z) || t6.Load(px).a < 0) {
        float3 V = normalize(at(p.xy * size.zw, z)), around_ = 0;
        float lc = dot(c, LUM);
        float3 h_ = normalize(right * V.x + up * V.y + fwd * V.z);
        const bool out_ = indoor < 0.7 || (sky(z) && lc > 0.015 && h_.y > 0.03);      // (indoors only what has no depth at all is surely the view outside: a wall no ray found became sky)
        if (out_) air += bolt_sky(h_);
        if (t6.Load(px).a < -1.5) return float4(c + air, 0);
        if (hours > 0.5 ? (lc < 0.015 && indoor > 0.3) || !out_ :     /* (a closed hall: where no ray finds its floor it is no sky) */ new_sky <= 0 || lc < 0.015) return float4(c + air * lerp(0.2, 1, saturate(lc / 0.015)), -0.004);    // (a: just below 0 says "the sky", see bright)                          // (a black sky is a cave's roof)
        [unroll] for (int k = 0; k < 8; k++) { float2 o_ = float2(cos(k * 0.785), sin(k * 0.785)) * size.y * 0.07; around_ += t0.SampleLevel(lin, (p.xy + o_) * size.zw, 0).rgb; }
        around_ = min(around_ / 8, 4);
        if (hours > 0.5) {                                             // (only from the sky around it: beside a mountain a dark or bright rim ran along it)
            float3 sum_ = c; float w_ = 1;
            [unroll] for (int j = 0; j < 8; j++) { const int2 q_ = clamp(p.xy + float2(cos(j * 0.785), sin(j * 0.785)) * size.y * 0.07, 0, size.xy - 1); const float s_ = sky(t1.Load(int3(q_, 0)).r) || t6.Load(int3(q_, 0)).a < 0; sum_ += t0.Load(int3(q_, 0)).rgb * s_; w_ += s_; }
            around_ = sum_ / w_;
        }
        if (hours > 0.5) return float4(hour_sky(h_, c, around_, max(by_night, saturate(1 - lc * 5) * (1 - saturate(hours - 1)))) + air * lerp(1, 0.3, saturate(hours - 1)), -0.004);
        float keep_ = 1 - new_sky * smoothstep(0.03, 0.22, h_.y) * smoothstep(0.015, 0.05, lc);     // (low down: the painted mountains)
        return float4(lerp(new_sky_at(V, c, around_), c, keep_) + air, -0.004);
    }
    float3 N = t2.Load(px).xyz, V = normalize(at(p.xy * size.zw, z));
    float4 g = t3.Load(px), r = t4.Load(px), paint = t6.Load(px), face = t7.Load(px);
    const float paint_a = paint.a, effect = saturate(effect_of(paint.a));                                    // the game's glowing effects over this spot: kept as it drew them
    paint.a = open_of(paint.a);
    const float foot = 1 - 0.75 * saturate(t8.Load(px).a * 1.6);                      // the shade of a body on the ground it stands on, in the light from all around
    float3 way = t8.Load(px).xyz, n = face.xyz, up_ = float3(right.y, up.y, fwd.y);
    const bool body = face.a < 0;                                               // a body: round, and light goes a little way into skin
    face.a = abs(face.a);
    if (body) N = n;
    // (the game colours its characters by the lamps near: Kratos went yellow as brass beside a lantern. Half of it goes, his own ash and red show)
    if (body) c = lerp(c, paint.rgb * (dot(c, LUM) / (dot(paint.rgb, LUM) + 1e-3)), 0.5 * (1 - metal_of(paint.rgb / max(albedo_gain, 0.2))));
    float l = dot(c, LUM), e = dot(g.rgb, LUM), far_ = saturate(1 - z / fade);
    float fire = saturate(c.r / (c.b + 0.05) - 2) * saturate((l - 0.5) * 1.5), emits = fire;
    // How open to the sky a spot is, and how strongly the makers painted light on it, both come from their baked light, which
    // ends at polygon edges: taken as it is, sky light and sun fall in hard-edged patches on floors. Averaged over about 60 units
    // of the same surface (depth within 6 %), the edge becomes a falloff. The sun's own shadow still comes from its ray (r.a)
    // (painted by day and seen by night: the sunlight in the makers' picture is not there now)
    fire *= 1 - by_night * (1 - effect); emits = fire;                          // (yellow stone in the painted sun is no fire)
    const float gone = lerp(1, 0.12, by_night * (1 - (effect_of(paint_a) > 1.06 ? 0 : effect * smoothstep(2.0, 4.0, l))));
    // (by the moon the eye sees hardly any colour: orange sand went olive in its blue light)
    paint.rgb = lerp(paint.rgb, dot(paint.rgb, LUM) * float3(0.96, 1.0, 1.06), saturate(hours - 1) * (body ? 0.25 : 0.3 + 0.35 * by_night));
    // the beams the makers drew below windows and gratings have the hour's colour too, and fade at night (magic and fire are colourful: they stay)
    if (hours > 0.5 && indoor > 0.6 && effect > 0) {
        const float hi_ = max(c.r, max(c.g, c.b)), full_ = (hi_ - min(c.r, min(c.g, c.b))) / (hi_ + 1e-3);
        const float3 t_ = lerp(1, sun_color / (dot(sun_color, LUM) + 1e-4), 0.7) * lerp(1.1, 0.4, saturate(hours - 1));
        c *= lerp(1, t_, effect * smoothstep(0.55, 0.3, full_)); l = dot(c, LUM);
    }
    float open_s = paint.a, l_s = l, ws = 1;
    float R = clamp(30 * size.y / (z * tan_y + 1e-3), 3, size.y * 0.06);
    [unroll] for (int k = 0; k < 8; k++) {
        float2 q = clamp(p.xy + float2(cos(k * 0.785 + 0.4), sin(k * 0.785 + 0.4)) * R * ((k & 1) ? 1 : 0.5), 0, size.xy - 1);
        const float zq = t1.Load(int3(q, 0)).r;
        // (the same surface: in its plane too. Lava in its gutter and Kratos's pale legs left pale copies of themselves on the floor beside)
        const float w = abs(zq - z) > z * 0.06 ? 0 : body ? 1 : t7.Load(int3(q, 0)).a < 0 ? 0 : saturate(2 - abs(dot(at((floor(q) + 0.5) * size.zw, zq) - at(p.xy * size.zw, z), N)) / (2 + z * 0.002));
        open_s += open_of(t6.Load(int3(q, 0)).a) * w; l_s += dot(t0.Load(int3(q, 0)).rgb, LUM) * w; ws += w;
    }
    open_s /= ws; l_s *= gone / ws; c *= gone; l *= gone;
    // the makers painted strong light white. It is light on a surface: the surface has to show in it
    float flood = smoothstep(0.35, 1.6, lerp(l, l_s, 0.75)) * (1 - fire);
    float open_ = pow(saturate(lerp(0.08, 1, g.a)), ao * (body ? 0.45 : 1));      // (on bodies and faces weaker: the round shape is not that crumpled)
    // a rest of the painted light, so that nothing is lost in the dark; what the sun does not reach has less of it
    float sees = saturate(dot(N, sun) * 4 + 0.3) * r.a;
    float3 old = c * open_ * lerp(1, 1 - 0.5 * shadows * paint.a, 1 - sees) * base;
    old *= clamp(1 + dot(n - N, normalize(up_ - V * 0.6)) * 1.2, 0.3, 1.9);
    // the rays' light came in for the plain surface: turned to the relief by where most of it comes from
    float lw = length(way), one = saturate(lw / (e + 1e-4));
    float3 d = way / max(lw, 1e-5);
    float relief = lerp(1, clamp((dot(n, d) + 0.12) / (max(dot(N, d), 0) + 0.12), 0.1, 2.2), one);
    const float3 bolt_ = flash * float3(0.78, 0.86, 1.2);
    float3 s = (sun_color + bolt_) * r.a * (body ? paint.a : open_s) * far_;
    g.rgb += bolt_ * 0.10 * open_s * (0.6 + 0.4 * dot(n, up_));
    float3 falls = saturate(dot(n, sun)) * saturate(dot(N, sun) * 6);
    // Kratos is pale as ash, and that is how one knows him: on bodies the colour of fire and moon counts half (gold and steel take all of it)
    if (body) { const float k_ = 0.55 * (1 - metal_of(paint.rgb / max(albedo_gain, 0.2))); g.rgb = lerp(g.rgb, e, k_); s = lerp(s, dot(s, LUM), k_); }
    if (body) { const float3 in_ = float3(0.30, 0.12, 0.07); falls = saturate((dot(n, sun) + in_) / (1 + in_)); falls *= falls; }
    float hard = body ? metal_of(paint.rgb / max(albedo_gain, 0.2)) : 0;
    float3 o = (old + paint.rgb * (1 - hard * 0.6) * g.rgb * relief * lerp(1, open_, 0.6)) * foot;
    float3 day = paint.rgb * (1 - hard * 0.6) * s * falls;                     // the sun's own share: not held back below, or day would look like shade
    // skin and cloth glow a little at the edge towards the light
    if (shine > 0) o += shine * (s * shiny(n, -V, sun, face.a) + g.rgb * one * one * shiny(n, -V, d, max(face.a, 0.3))) * (body ? lerp(0.3, 2.2, hard) : 1) * lerp(1, saturate(paint.rgb * 3 + 0.2), hard);
    o += r.rgb;
    o = lerp(o, max(o, paint.rgb * lerp(1, c / (l + 1e-4), 0.5) * 1.3 + 0.03), flood);
    // the light behind a body draws its outline, as a film crew would have it
    if (body && rim > 0) {
        float edge = pow(1 - saturate(dot(n, -V)), 3) * saturate(dot(n, normalize(up_ * 0.7 + float3(0, 0, 0.6))) + 0.25);
        // (lit by what the rays found; where they found nothing, by a little of the light around, so the outline still shows)
        o += edge * rim * lerp(0.3, 1, g.a) * max(g.rgb * 0.55 + sun_color * 0.10, l_s * 0.35 + 0.004) * (0.25 + paint.rgb);
        // and at night the moon itself, from behind and above, whatever stands between: so the hero comes off the dark ground
        o += edge * rim * 0.05 * sun_color * saturate((sun_color.b - sun_color.r) / (dot(sun_color, LUM) + 0.01) * 3);
    }
    // a body is never much darker than the makers lit it (about a stop under): in a dark corridor Kratos keeps his shape instead
    // of turning into a silhouette, and the new light still models him above that
    // bold: a soft fill from the camera's side, as bright as the place around, as a film crew sets for the hero (the moon or the
    // fire behind him no longer leaves only a black shape)
    if (body) o += paint.rgb * (l_s * 0.6 + 0.03) * 0.8 * bold * saturate(dot(n, -V) * 0.7 + 0.3);
    if (body) o = max(o, (c * 0.45 + paint.rgb * max(0.012, l_s * (0.3 + 0.25 * bold))) * body_light * (1 + 0.6 * bold));      // (bold: the shade is deeper, the hero must still read)      // (and at least a little of the light around)
    // (an area with its own light: a figure reads against the middle of the picture that area aims at, whatever the game had there)
    if (body && fixed_ > 0.5) o = max(o, paint.rgb * key * (1.2 + (5 - 3.2 * eclipse) * saturate(hours - 1)) * body_light * (0.35 + 0.65 * saturate(dot(n, normalize(up_ * 0.5 - V)))) / (keep > 0.5 ? clamp(t5.Load(int3(0, 0, 0)).x, 0.1, 5) : trim));
    // nowhere much darker than the makers had it: one has to see the way
    float rest = saturate(base * 2) * (1 - 0.6 * saturate(bold));              // (only as much as the painted light may stay; bold: shade may go deeper)
    o += c * lerp(open_, 1, 0.3) * foot * rest * saturate(1 - dot(o, LUM) / (rest * l * open_ * foot + 1e-4));
    o /= 1 + max(dot(o, LUM) / (l + 0.04) - 1, 0) / (9 + 30 * bold);           // (a room the makers left black has its reasons; bold: the new light may outshine them)
    day *= 1 + 0.5 * bold;                                                    // (bold: the sun stands out against the shade, as on a clear day)
    o += day / (1 + dot(day, LUM) * 0.35 * (1 - 0.5 * saturate(bold)));
    float much = dot(o, LUM);
    o *= much > 1 ? (1 + log(much)) / much : 1;                                // (the film curve does the rest)
    float mine = saturate(far_ * 4) * (1 - emits) * (1 - effect);              // clouds and mountains stay as they were painted; so do magic and flames
    float3 kept = c * lerp(1, glow * 0.6, fire);
    // the wall behind a flame's glow is relit as well, and the brighter of the two shows: kept as drawn, a dark stain with a hard edge stood around every torch
    if (effect > 0 && effect_of(t6.Load(px).a) < 1.06) {
        const float now_ = keep > 0.5 ? clamp(t5.Load(int3(0, 0, 0)).x * lit_gain, 0.1, 5) : 1, over_ = saturate(far_ * 4) * (1 - emits);      // (what lens will make of it)
        const float3 new_ = o * now_;
        kept = lerp(kept, lerp(max(kept, new_), new_, 1 - effect), over_);
        mine = lerp(mine, over_, saturate(dot(new_, LUM) / (dot(kept, LUM) + 1e-3)));
        return float4(kept / lerp(1, now_, mine) + air, mine);
    }
    return float4(lerp(kept, o, mine) + air, mine);
}
// The meter: how bright the picture was (as the makers wanted it) and how bright the light made it. x: what brings it back.
// sky: the sky's colour, as far as it shows; its light comes from there.
struct Meter { float4 gain : SV_Target0; float4 sky : SV_Target1; };
Meter measure(float4 p : SV_Position) {
    Meter o;
    float was = 0, now_ = 0, w = 0, skies = 0, far_ = 0, fw = 0, flo = 0, fn = 0;
    float3 blue = 0;
    [loop] for (int y = 0; y < 18; y++) [loop] for (int x = 0; x < 32; x++) {
        float2 uv = float2(x + noise(float2(x, y)), y + noise(float2(y + 40, x))) / float2(32, 18);
        int3 q = int3(uv * size.xy, 0);
        float3 a = t0.Load(q).rgb;
        if (sky(t1.Load(q).r)) { blue += min(a, 2); skies++; continue; }
        float4 b = t2.Load(q);
        float k = b.a * (1 - 0.5 * length(uv - 0.5));
        // what the lens is sharp on: the bodies about the middle of the picture, or what else is there
        float z = t1.Load(q).r, f = exp(-dot(uv - float2(0.5, 0.55), uv - float2(0.5, 0.55)) * 14) * (t5.Load(q).w < 0 ? 1 : 0.015) / (z * z + 1);      // (the nearest body counts most: that is the hero, as a rule)
        if (z < 2500) { far_ += log(z) * f; fw += f; }
        if (uv.y > 0.62 && abs(uv.x - 0.5) < 0.3 && z < 2500 && t6.Load(q).a >= 0) { flo += in_world(at(uv, z)).y; fn++; }   // the ground about the hero
        was += log(dot(a, LUM) + 0.01) * k; now_ += log(dot(b.rgb, LUM) + 0.01) * k; w += k;
    }
    // as bright as the makers had it, and halfway from there to what a picture of such a place should be
    float want = clamp(exp((lerp(was / max(w, 1), log(key + 0.01), 0.6) - now_ / max(w, 1)) * 0.85), 0.3, 4);
    // an area with its own light: the lens stands where its sheet says. The eye moves only `adapt` stops from there, and gives way half
    const float shown = exp(now_ / max(w, 1)) * trim;
    if (fixed_ > 0.5) want = trim * exp2(clamp(0.5 * log2((key + 1e-4) / (shown + 1e-4)), -adapt, adapt));
    float4 old = t3.Load(int3(0, 0, 0)), seen = t4.Load(int3(0, 0, 0));
    bool first = fresh > 0.5 || !(old.x > 0.1) || any(isnan(seen));
    float focus_ = fw > 1e-9 ? far_ / fw : first ? 6 : old.y;
    // z: how high the ground is (mist lies on it)
    float flo_ = fn > 0 ? flo / fn : first ? eye.y - 200 : old.z;
    o.gain = first ? float4(want, focus_, flo_, 1) : float4(fixed_ > 0.5 && keep < 0.5 ? want : lerp(old.x, want, fixed_ < 0.5 ? 0.015 : want < old.x ? 0.05 : 0.02), lerp(old.y, focus_, 0.04), lerp(old.z, flo_, 0.05), 1);
    if (first) seen = 0;
    o.sky = float4(skies > 8 ? lerp(seen.rgb, blue / skies, seen.a > 0.05 ? 0.05 : 1) : seen.rgb, skies > 8 ? 1 : seen.a * 0.998);
    return o;
}

// glow of bright things: kept, made smaller step by step, then added up again
float4 four(float2 uv, float2 px) {
    return (t0.SampleLevel(lin, uv + px * float2(-1, -1), 0) + t0.SampleLevel(lin, uv + px * float2(1, -1), 0) +
            t0.SampleLevel(lin, uv + px * float2(-1, 1), 0) + t0.SampleLevel(lin, uv + px * float2(1, 1), 0)) * 0.25;
}
// The whole picture made smaller step by step, then added up again: what a lens and the air spread of it. Nothing is cut off
// below some brightness, so it never pops in and out. a: how bright it is hereabouts
float4 bright(float4 p : SV_Position) : SV_Target {
    float2 px = 1 / float2(src_w, src_h), uv = p.xy * 2 * px;
    float gain = rt > 0.5 ? t1.Load(int3(0, 0, 0)).x * lit_gain : 1, sum = 0;
    float3 c = 0;
    [unroll] for (int i = 0; i < 4; i++) {
        float4 a = t0.SampleLevel(lin, uv + px * float2(i & 1 ? 1 : -1, i & 2 ? 1 : -1), 0);
        a.rgb = max(a.rgb * lerp(1, gain, rt > 0.5 ? saturate(a.a) : 0), 0);
        if (rt > 0.5 && a.a < -0.002) a.rgb *= lerp(0.45, 1, smoothstep(1.5, 5, dot(a.rgb, LUM)));      // (bright clouds are no lamps: at full strength they burnt white behind every railing. The sun is)
        a.rgb *= min(1, 6 * glare / max(dot(a.rgb, LUM), 1e-4));            // (one fiery pixel glows no more than a lamp: no blobs; the hue stays)
        float w = 1 / (1 + dot(a.rgb, LUM));                              // (a single glaring pixel would flicker in the glow)
        c += a.rgb * w; sum += w;
    }
    c /= sum;
    return float4(c, log2(dot(c, LUM) + 0.004));
}
float4 half_size(float4 p : SV_Position) : SV_Target { float2 px = 1 / float2(src_w, src_h); return four(p.xy * 2 * px, px); }
float4 add_up(float4 p : SV_Position) : SV_Target {
    float w, h;
    t1.GetDimensions(w, h);
    float2 uv = p.xy / float2(w, h);
    float4 a = four(uv, 1 / float2(src_w, src_h)) * 0.5 + t0.SampleLevel(lin, uv, 0) * 0.5, b = t1.Load(int3(p.xy, 0));
    return lerp(a, b, float4(0.36, 0.36, 0.36, 0.12));
}

// ---------------------------------------------------------------- the camera: air, glow, focus, shutter, film
static const float local = 0.1;          // (gentle: stronger flattened the picture, the shadows grey and the sun dull)
// how far out of focus a distance is: -1 (right before the lens) .. 1 (far behind). Around the hero, as far as a fight goes, all is sharp
float blur_of(float z) {
    if (rt < 0.5 || dof <= 0) return 0;
    float f = exp(t8.Load(int3(0, 0, 0)).y), r = z / max(f, 30);
    return dof * (r > 1 ? 0.6 * saturate((r - 2.8) / 8) : -saturate((0.5 - r) / 0.35));
}
float4 lens(float4 p : SV_Position) : SV_Target {
    int3 px = int3(p.xy, 0);
    float2 uv = p.xy * size.zw;
    float3 c = t0.Load(px).rgb;
    float z = t1.Load(px).r;
    float3 V = at(uv, 1);
    if (rt > 0.5) {
        float4 n = t7.Load(px);                                                // (sharpened at the end, in final: after the film curve)
        c = n.rgb * lerp(1, t8.Load(int3(0, 0, 0)).x * lit_gain, n.a);                    // ray traced (lit)
        // a body beside a strong light in a dark room burned to a white shape: past about twice what the makers gave it, it calms down
        if (t10.Load(px).w < 0) {
            const float l_ = dot(c, LUM), k_ = 0.12 + 1.6 * dot(t0.Load(px).rgb, LUM);
            if (l_ > k_) c *= (k_ + (l_ - k_) / (1 + (l_ - k_) / (0.6 * k_))) / l_;
        }
    } else if (!sky(z)) {
        float4 g = t3.Load(px), r = t4.Load(px);
        float l = dot(c, LUM);
        float3 paint = c / (l + 0.08);                                     // the surface's own colour, roughly
        float emits = saturate((l - 0.8) * 1.2);                           // fire and lamps are not shaded
        float dark = pow(saturate(g.a), ao), lit = lerp(1, r.a, shadows);
        float facing = lerp(1, 0.72 + 0.56 * saturate(dot(t2.Load(px).xyz, sun) * 0.6 + 0.4), relight * saturate(1 - z / fade));
        float room = saturate(0.35 + l * 5);                               // what is nearly black stays readable
        // (never below half: screen-space shadows guess what is off screen, and the ray traced look keeps the game's composition,
        // what is bright and what is dark, with a floor of its own)
        c *= lerp(1, lerp(max(dark * lit * facing, 0.5), 1, emits), room);
        c += g.rgb * paint * bounce * 0.35 * dark;
        c += r.rgb * reflections;
    }
    if (rt < 0.5) {
        // not ray traced: the film below darkens the game's picture (its toe), and the ray traced way makes up for it by matching
        // the game's brightness (graphics.cpp read_match). The same here, for the whole frame at once: the gain that brings the
        // frame's average through the film back to what the game showed (a few steps of the film's own answer)
        float m = 0;
        [unroll] for (int i = 0; i < 5; i++) m += dot(t6.SampleLevel(lin, float2(0.5, 0.5) + float2(i % 2 ? 0.25 : -0.25, i / 2 % 2 ? 0.25 : -0.25) * (i < 4), 0).rgb, LUM) / 5;
        float want = to_screen(max(m, 1e-4).xxx).x, g_ = 1;
        [unroll] for (int j = 0; j < 3; j++) g_ *= clamp(pow(want / max(dot(film((m * g_ * exposure).xxx), LUM), 1e-3), 2.2), 0.5, 2);
        c *= clamp(g_, 0.6, 4);
    }
    {   // (both ways, ray traced or not, so the two look alike)
        // as the eye does: dark corners open up, bright ones calm down, and within each the contrast stays
        float here = t5.SampleLevel(lin, uv, 0).a;
        c *= exp2(clamp((-2.6 - here) * local, -0.5, 0.6) * saturate((here + 8) / 2));
        // a shoulder over 4 x glare (middle grey is about 0.15 here): health fountains, magic and save points keep their colour
        // instead of burning to white in the film; at most twice the knee
        float l = dot(c, LUM), k = 4 * glare;
        if (l > k) c *= (k + (l - k) / (1 + (l - k) / k)) / l;
        // bold: clarity, as a photographer has it. Each spot pushed away from the brightness around it (the glow's blur): carved
        // stone, folds and edges stand out and the picture gains depth; the whole frame's brightness stays
        float nl = dot(t5.SampleLevel(lin, uv, 0).rgb, LUM);
        c *= clamp(pow((dot(c, LUM) + 0.02) / (nl + 0.02), 0.2 * bold * saturate(dot(c, LUM) / 0.06)), 0.8, 1.6);      // (not in the darks: a figure against fire stays a figure)      // (darkened at most a third of a stop: a figure against a bright floor stays a figure)
    }
    // the air between: it takes light from what is far and gives back what is around it, in slow drifting banks
    float3 wide = t6.SampleLevel(lin, uv, 0).rgb, near_ = t5.SampleLevel(lin, uv, 0).rgb;
    if (fogg > 0 && !sky(z) && !(hours > 0.5 && indoor < 0.7 && rt > 0.5 && t7.Load(px).a < 0)) {
        float far_ = min(z, 4500), banks = 0, low_ = 0, alt = 0, ground = t8.Load(int3(0, 0, 0)).z;
        [loop] for (int i = 0; i < 3; i++) {
            float3 w = in_world(V * (far_ * (i + noise(p.xy)) / 3));
            float b_ = lumps(w * float3(0.0035, 0.006, 0.0035) + float3(time * 0.04, 0, time * 0.025));
            banks += b_ / 3;
            alt += (fog_height > 0 ? exp(-max(w.y - ground, 0) / fog_height) : 1) / 3;      // (fog thins with height: mountain tops and towers stand out of it)
            low_ += saturate(b_ * 1.8 - 0.35) * exp(-max(w.y - ground, 0) / 110) / 3;      // mist lies low over the ground, in drifting banks
        }
        float thick = fogg * (max(far_ - 400, 0) / 9000 * (0.35 + 1.3 * banks) * alt      /* (the game's own haze is in the picture already: ours only adds depth far off) */ + (rt > 0.5 ? mist * min(far_, 1500) / 600 * low_ : 0));
        // never more than fog_cap of the view fogged over (landmarks and outlines stay readable); thin fog is as it was, thick fog
        // eases into the cap. places.ini sets it per level
        float cap = max(fog_cap, 0.01), through = 1 - cap * (1 - exp(-thick / cap));
        float4 blue = t11.Load(int3(0, 0, 0));
        // the air's colour: the light around (the blurred picture), never brighter than the sky's, as dim as fog_bright says and
        // tinted by fog_tint (places.ini per level). Taken as it was, the bright blur of a sunlit hall lifted the whole frame into
        // flat beige. What the air covers loses only part of its own contrast, so outlines stay readable through it
        float3 air = wide * lerp(1, blue.rgb / (dot(blue.rgb, LUM) + 0.05), 0.35 * saturate(blue.a)) + sun_color * 0.012;
        float sky_l = dot(blue.rgb, LUM);
        if (blue.a > 0.05 && sky_l > 0.01) air *= min(1, sky_l * 1.2 / max(dot(air, LUM), 1e-4));
        if (fixed_ > 0.5) air = (sky_fill * 0.55 + sun_color * 0.02) * t8.Load(int3(0, 0, 0)).x + wide * 0.45;      // (the area's own sky lights its air: far things go blue at night, not black)
        air *= fog_bright * lerp(lerp(1, float3(0.86, 0.95, 1.14), saturate(-fog_tint)), float3(1.14, 1.0, 0.82), saturate(fog_tint));
        c = c * lerp(through, 1, 0.25) + air * (1 - through);
    }
    // rain where the level is wet and the sky shows: streaks at three distances, hidden behind what is nearer
    if (rain > 0 && rt > 0.5) {
        float open_ = saturate(t9.SampleLevel(lin, uv, 0).a * 1.5), drops = 0;
        [unroll] for (int i = 0; i < 3; i++) {
            if (z < 90 * pow(3.2, i)) continue;
            float2 s = float2((uv.x + uv.y * 0.08) * (70 + 90 * i), uv.y * (3 + 2 * i) - time * (2.4 - 0.5 * i));
            float col = floor(s.x), h1 = hash(float3(col, i, 3)), y = frac(s.y + h1 * 7);
            float on = step(0.5, hash(float3(col, i, floor(s.y + h1 * 7))));
            drops += on * smoothstep(0.12, 0, abs(frac(s.x) - 0.5)) * smoothstep(0, 0.04, y) * smoothstep(0.3, 0.04, y) * (0.5 - 0.13 * i);
        }
        c += drops * open_ * min(rain, 2) * (dot(wide, LUM) * 1.1 + 0.045);
    }
    // what the glass scatters: the glow of only what is bright (a soft knee from 1, about 2.5 stops over middle grey), so a lit
    // room keeps its contrast and only lamps, fire, magic and sky glow. It moves light, it does not add it: what spreads out
    // around a bright point is taken from the point (blurred bright part in, this pixel's own bright part out), and there is
    // no veil over the whole frame
    float nl = dot(near_, LUM), knee = clamp(nl - 0.5, 0, 1), cl = dot(c, LUM), ck = clamp(cl - 0.5, 0, 1);
    float over = max(knee * knee * 0.5, nl - 1) / max(nl, 1e-4), own = max(ck * ck * 0.5, cl - 1) / max(cl, 1e-4);
    c = max(c + (near_ * float3(1.06, 1, 0.94) * over - c * own) * bloom * 0.5, c * 0.5);
    // halation: strong light goes through the film, comes back from behind it and reddens the edge around lamps and fire
    const float wl = dot(wide, LUM), wo = max(wl - 0.35, 0) / max(wl, 1e-4);
    c += float3(1, 0.22, 0.04) * (nl * over * 0.35 + wl * wo * 0.25) * halation * saturate(1 - cl * 0.5);
    // streaks: a wide (anamorphic) lens draws the brightest lights out into a level line, a little blue
    if (streaks > 0) {
        float s = 0, sw = 0;
        [loop] for (int j = -14; j <= 14; j += 2) {
            const float w_ = exp(-abs(j) * 0.2), l_ = dot(t5.SampleLevel(lin, float2(uv.x + (j + 2 * noise(p.xy) - 1) * 0.016, uv.y), 0).rgb, LUM);
            s += max(l_ - 1.6, 0) * w_; sw += w_;
        }
        c += float3(0.35, 0.6, 1) * min(s / sw, 1.5) * 0.16 * streaks;
    }
    return float4(c, blur_of(z));
}
// out of focus: each point spreads over a disc (gathered: who around here reaches this pixel?). Half size
#define DISC (size.y * 0.0075)
float4 soft(float4 p : SV_Position) : SV_Target {
    float2 uv = p.xy * 2 * size.zw;
    float4 own = t0.SampleLevel(lin, uv, 0);
    if (dof <= 0) return float4(own.rgb, 0);
    float turn = noise(p.xy) * 6.2831853, w = 1, cover = 0;
    float3 c = own.rgb;
    const int M = 28;
    [loop] for (int i = 0; i < M; i++) {
        float d = sqrt((i + 0.5) / M), a = turn + i * 2.3999632;
        float4 s = t0.SampleLevel(lin, uv + float2(cos(a), sin(a)) * d * DISC * 2 * size.zw, 0);
        s.rgb = min(s.rgb, 3);
        float reach = s.a < 0 ? -s.a : min(s.a, max(own.a, 0) * 1.5);       // (what is behind does not spread over what is sharp before it)
        float k = saturate((reach - d) * 5 + 0.5) * saturate(reach * 8) * (1 + min(dot(s.rgb, LUM), 2) * 0.25);
        c += s.rgb * k; w += k;
        cover += s.a < 0 ? saturate((reach - d) * 5 + 0.5) / M : 0;
    }
    return float4(c / w, max(saturate(abs(own.a) * 4), saturate(cover * 2.5)));
}
float4 soft_even(float4 p : SV_Position) : SV_Target {
    float2 px = 1 / float2(src_w, src_h), uv = p.xy * px;
    return four(uv, px * 0.75) * 0.75 + t0.Load(int3(p.xy, 0)) * 0.25;
}
// The ground must never vanish. c: the finished picture, g: the game's own, both as seen. In shade under a wall or far from every
// lamp the new light can go to nothing, and black ground reads as a hole one sees through: there the game's own picture takes
// over at two thirds of its brightness (less in corners, so the shade keeps its shape), texture and all (a soft maximum, so there is no edge). And a grey wall by a torch may turn
// warm, but not into orange paint: where the new colour is far stronger than the game's, half of it is taken back
float3 readable(float3 c, float3 g, float space_) {
    const float k = (fixed_ > 0.5 ? darkest : lerp(0.8, 0.66, saturate(bold))) * lerp(0.7, 1, saturate(space_)), C = dot(c, LUM), G = dot(g, LUM), a = C * C * C, b = pow(k * G, 3), T = pow(a + b, 1.0 / 3);
    if (G < 0.004) return c;
    c = lerp(g * (T / G), c * (T / max(C, 1e-4)), a / (a + b + 1e-9));
    const float top = 0.1 + (fixed_ > 0.5 ? brightest : 2.2) * (1 + 3 * flash_now) * G;                                           // (and never bleached: moonlight made pale stone a white sheet)
    if (T > top) c *= (top + (T - top) * 0.35) / T;
    const float hi = max(c.r, max(c.g, c.b)), hig = max(g.r, max(g.g, g.b));
    const float more = (hi - min(c.r, min(c.g, c.b))) / (hi + 0.02) - (hig - min(g.r, min(g.g, g.b))) / (hig + 0.02);
    // light runs from blue to amber, not to green or violet: blue moonlight on brown wood came out green, torchlight on grey stone pink.
    // Of both no more than the game's own picture has
    const float was_ = dot(c, LUM), most = max(c.r, c.b) * max(1, g.g / max(max(g.r, g.b), 1e-3)) * 1.02, least = min(c.r, c.b) * min(1, g.g / max(min(g.r, g.b), 1e-3)) * 0.98;
    c.g = lerp(c.g, clamp(c.g, least, most), 0.85);
    c *= was_ / max(dot(c, LUM), 1e-4);
    return lerp(c, g * (dot(c, LUM) / G), (hours > 0.5 ? 0.3 : 0.65) * smoothstep(0.12, 0.5, more));
}
float4 final(float4 p : SV_Position) : SV_Target {
    float2 uv = p.xy * size.zw;
    int3 px = int3(p.xy, 0);
    if (split > 0.5 && uv.x < 0.5) return float4(to_screen(t0.Load(px).rgb), 1);
    float z = t1.Load(px).r;
    float3 c = t5.Load(px).rgb;
    // the shutter is open for part of the frame: what moves fast is drawn out along its way
    bool smeared = false;
    if (motion_ > 0 && keep > 0.5) {
        float old_z;
        float2 v = (uv - was_at(uv, z, t11.Load(px), old_z)) * motion_ * 0.5;
        float len = length(v * size.xy);
        v *= min(1, size.y * 0.02 / max(len, 1e-3));
        if (len > 1) {
            float w = 1, r = noise(p.xy) - 0.5;
            [loop] for (int i = -3; i <= 3; i++) {
                if (i == 0) continue;
                float2 q = uv + v * ((i + r) / 3.5);
                if (any(q != saturate(q)) || depth_at(q) < z * 0.93) continue;       // (the hero does not smear over the ground behind)
                c += t5.SampleLevel(lin, q, 0).rgb; w++;
            }
            c /= w; smeared = true;
        }
    }
    float4 s = t7.SampleLevel(lin, uv, 0);
    c = lerp(c, s.rgb, smoothstep(0.05, 0.7, s.a));
    c = graded(c * exposure * balance);
    // crisper, as AMD's contrast adaptive sharpening does it: each pixel pushed away from its four neighbours, less where the
    // contrast is already high (no halos along hard edges) or the picture is already near black or white. After the film curve,
    // so it works on what is seen. Not over a smeared (motion blurred) pixel: its neighbours are not
    if (sharp > 0 && !smeared) {
        float3 mn = c, mx = c, sum = 0;
        [unroll] for (int i = 0; i < 4; i++) {
            int2 q = clamp(int2(p.xy) + AROUND[i] / 2, 0, int2(size.xy) - 1);
            float4 sq = t7.Load(int3(q, 0));
            float3 n = graded(lerp(t5.Load(int3(q, 0)).rgb, sq.rgb, smoothstep(0.05, 0.7, sq.a)) * exposure * balance);
            mn = min(mn, n); mx = max(mx, n); sum += n;
        }
        float3 amp = sqrt(saturate(min(mn, 1 - mx) / max(mx, 1e-4)));
        // (sharp 0..1: CAS's own sharpness. When the port stretches the picture onto a bigger window (720p on 1080p: x1.5,
        // 1080p on 1440p: x1.33) its filter softens it again, so a little more; never past what CAS allows)
        float k = saturate(sharp * lerp(1, 1.3, saturate((upscale - 1) * 2)));
        float3 w = -amp / lerp(8, 5, k);
        // (and never past the brightest or darkest neighbour: no bright or dark rim along an edge, the halo)
        c = clamp(saturate((c + w * sum) / (1 + 4 * w)), mn, mx);
    }
    // (the shade a body throws may go deeper than what the makers painted there: they drew it as a dark patch, which is left out for it)
    // (the sky of an hour has nothing of the painted one to keep)
    if (!(hours > 0.5 && indoor < 0.7 && rt > 0.5 && t6.Load(px).a < 0)) c = readable(c, to_screen(t0.Load(px).rgb) * (rt > 0.5 ? 1 - 0.65 * saturate(t12.Load(px).a * 1.6) : 1), rt > 0.5 ? t3.Load(px).a : 1);
    float2 e = (uv * 2 - 1) * float2(1, 0.8);
    c *= lerp(1, 1 / pow(1 + dot(e, e) * 0.22, 2), vignette);                // (as light falls off in a lens)
    // grain, as film has it: most in the middle tones, none in black or white, soft over about two pixels
    if (film_grain > 0) {
        const float2 g_ = p.xy / max(size.y / 1080, 1), k_ = float2(hash(float3(frame, 1, 7)), hash(float3(frame, 5, 3))) * 200;
        const float n_ = lumps(float3(g_ * 0.75 + k_, frame * 0.37)) + 0.6 * hash(float3(g_ + k_, 3)) - 0.8, l_ = dot(c, LUM);
        c *= 1 + n_ * 0.16 * film_grain * (1 - l_) * saturate(l_ * 8);
    }
    // magic gates and mirrors show the game's last finished picture, a little moved: ours went in again every frame, graded once more each
    // time, until the gate was black with yellow blots. No ray finds them, so what is near and was not found stays exactly as the game drew it
    if (rt > 0.5 && effect_of(t6.Load(px).a) > 1.06) c = lerp(c, to_screen(t0.Load(px).rgb), saturate((1800 - z) / 600));
    if (bars > 0 && abs(uv.y - 0.5) > lerp(0.5, 0.5 * size.x * size.w / 2.39, bars)) c = 0;
    if (debug > 12.5 && debug < 13.5 && rt > 0.5) return float4(saturate(t12.Load(px).a).xxx, 1);
    if (debug > 0.5 && debug < 14.5) {
        float4 g = t3.Load(px), r = t4.Load(px);
        float3 N = t2.Load(px).xyz;
        if (debug < 1.5) c = N * float3(0.5, 0.5, -0.5) + 0.5;
        else if (debug < 2.5) c = g.a;
        else if (debug < 3.5) c = to_screen(g.rgb);
        else if (debug < 4.5) c = r.a;
        else if (debug < 5.5) c = to_screen(r.rgb * 4);
        else if (debug < 6.5) c = float3(saturate(t5.Load(px).a), s.a * 0.3, saturate(-t5.Load(px).a));      // out of focus: red far, blue near
        else if (debug < 7.5) c = frac(z / 100);
        else if (debug < 8.5) c = dot(N, float3(right.y, up.y, fwd.y));
        else if (debug < 9.5) c = to_screen(t6.Load(px).rgb);
        else if (debug < 10.5) c = t9.Load(px).xyz * float3(0.5, 0.5, -0.5) + 0.5;
        else if (debug < 11.5) c = to_screen(t10.Load(px).rgb * 4);
        else if (debug < 12.5) c = float3(open_of(t6.Load(px).a), effect_of(t6.Load(px).a), 0);      // (red: open to the sky, green: the game's effects)
        else if (debug > 13.5) c = t10.Load(px).rgb;
        else c = t8.Load(int3(0, 0, 0)).x * 0.25;
    }
    return float4(c + (noise(p.xy) - 0.5) / 255, 1);
}
