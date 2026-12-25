// Shared by graphics.hlsl and rtx.hlsl: what src/graphics.cpp hands over (K), and the space everything is in.
// Camera space: x right, y up, z forward, in game units (Kratos is about 45 tall). Colours are light values: the
// picture is turned back into light (to_light), worked on, and turned into a picture again (to_screen).
cbuffer K : register(b0) {
    float4 size;
    float tan_x, tan_y, zn, zf;
    float3 right; float frame; float3 up; float debug; float3 fwd; float split;
    float3 sun; float sun_len;
    float ao, bounce, shadows, reflections;
    float bloom, contrast, saturation, exposure;
    float radius, relight, fade, rt;
    float vignette, torches, haze, lights;
    float4 back[3];
    float2 last_tan; float keep, sun_size;
    float3 sun_color; float albedo_gain;       // sunlight or moonlight, with its brightness
    float3 ambient; float sky_light;           // the sky's light where the level names one; how much all sky light counts
    float base, detail, shine, shafts;
    float glow, fresh, wet, sharp;             // fresh: another place, forget what was measured; wet: puddles on the ground
    float3 eye; float fine;                    // where the camera is in the world; fine: grain of stone and wood close up
    float quality, metal, polish, key;      // quality 1..3: rays per pixel; metal: how much bronze, gold and steel mirror; polish: how much smooth stone floors do; key: how bright a picture of this place should be
    float3 base_sun; float time;               // the sun before graphics.cpp turned it to the side that lights the place
    float fogg, dof, motion_, rim;
    float bars; float3 balance;
    float materials, leaves, new_sky, clouds;
    float mist, rain, surface, closeup;        // closeup 0..2: stone, wood, metal, skin and cloth get a finer surface of their own up close
    float lit_gain, preset_, fog_bright, fog_tint;  // fog_bright: how bright the air is against what it covers; fog_tint: -1 cool .. 1 warm; lit_gain: the new light brought to the game's brightness (graphics.cpp read_match); only on what is lit, not on the game's own glows
    float blacks, glare, fog_cap, body_light;  // blacks: depth of the film's toe; glare: how bright one pixel may glow; fog_cap: most a view may fog over; body_light: least light on bodies
    float lamp_size, fog_height, ripples, upscale;  // lamp_size: how wide torches and fires shine (softer shadows); fog_height: how fast fog thins upward (units, 0 = evenly); ripples: water moves; upscale: window height / our picture's (graphics.cpp)
    float gold, water, bold, place;            // gold, water: how readily textures count as gold trim or open water (0: never; per level in places.ini); bold: how far the new light may leave the makers' (0 = close to the game)
    float lift, gamma_, gain_, warmth;          // the place's own grade after the film (places.ini): lift the blacks, gamma the middle, gain the whites; warmth -1 moonlit blue .. 1 gold
    float halation, streaks, film_grain, indoor;   // indoor: 0 under the open sky .. 1 a closed room, where sun and moon come in only through openings; the film and the lens: red glow around lights, drawn-out blue lines of light, grain
    // an area's own light (areas.ini). fixed 1: it has one. expose: how far the lens is opened there, multiplied into every light on the
    // way in (graphics.cpp); rescale: that over the last frame's, for light remembered from then; trim: the measured correction
    float fixed_, expose, rescale, trim;
    float adapt, darkest, brightest, fire_cap;  // adapt: stops the eye may move; darkest, brightest: how far from the game's own picture the new one may go; fire_cap: many fires give together at most this many times the strongest
    float3 sky_fill; float sky_own;             // the sky's light in the shade; sky_own 1: the sky is drawn from sky_low to sky_high
    float3 sky_low; float hours; float3 sky_high; float sunset;      // hours: 0 the story's own time of day, else 1 + how much the stars show (graphics.cpp, the clock); sunset: how red the horizon is on the sun's side
    float3 shade_tint; float by_night; float3 light_tint; float heaven;   // by_night: it is night, but the makers painted day (0..1); heaven: how far the stars have turned
    float flash, flash_now, bolt_side, bolt_seed;   // lightning (graphics.cpp storm): its light, the same as 0..1, where it strikes (radians round the compass), its shape
    float eclipse, moon_off, blood, shown;   // the omens (graphics.cpp Hours::omen): how dark the eclipse is, where the moon stands before the sun (its radii; 9: none), how red the moon, shown 0: it has gone out for a moment
    float thrift; float3 thrift_pad;            // 0..1: bounce rays left out while the card falls behind (graphics.cpp steady)
};
cbuffer P : register(b1) { float src_w, src_h, step_, pad_; };
Texture2D<float4> t0 : register(t0);
Texture2D<float4> t1 : register(t1);
Texture2D<float4> t2 : register(t2);
Texture2D<float4> t3 : register(t3);
Texture2D<float4> t4 : register(t4);
Texture2D<float4> t5 : register(t5);
Texture2D<float4> t6 : register(t6);
Texture2D<float4> t7 : register(t7);
Texture2D<float4> t8 : register(t8);
Texture2D<float4> t9 : register(t9);
Texture2D<float4> t10 : register(t10);
Texture2D<float4> t11 : register(t11);
Texture2D<float4> t12 : register(t12);
SamplerState lin : register(s0);
SamplerState wrap : register(s1);
static const float3 LUM = float3(0.2126, 0.7152, 0.0722);

float4 vs(uint id : SV_VertexID) : SV_Position { float2 u = float2((id << 1) & 2, id & 2); return float4(u * float2(2, -2) + float2(-1, 1), 0, 1); }

float3 to_light(float3 c) { c = pow(saturate(c), 2.2); return c / (1 - 0.85 * max(c.r, max(c.g, c.b))); }
float3 to_screen(float3 c) { c = max(c, 0); c = c / (1 + 0.85 * max(c.r, max(c.g, c.b))); return pow(saturate(c), 1 / 2.2); }
float hash(float3 p) { p = frac(p * 0.1031); p += dot(p, p.zyx + 31.32); return frac((p.x + p.y) * p.z); }
float lumps(float3 p) {                        // smooth noise, 0..1
    float3 i = floor(p), f = frac(p);
    f = f * f * (3 - 2 * f);
    return lerp(lerp(lerp(hash(i), hash(i + float3(1, 0, 0)), f.x), lerp(hash(i + float3(0, 1, 0)), hash(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(hash(i + float3(0, 0, 1)), hash(i + float3(1, 0, 1)), f.x), lerp(hash(i + float3(0, 1, 1)), hash(i + float3(1, 1, 1)), f.x), f.y), f.z);
}
float3 in_world(float3 p) { return eye + right * p.x + up * p.y + fwd * p.z; }
// the clouds: one layer far above, drifting in the wind. q: where on it (cloud_uv); n: how fine
float clouds_at(float2 q, int n) {
    float s = 0, a = 0.55, w = 0;
    [loop] for (int i = 0; i < n; i++) { s += lumps(float3(q, time * 0.004 * (i + 1))) * a; w += a; q = q * 2.07 + 17.3; a *= 0.5; }
    return s / w;
}
float2 cloud_uv(float3 w, float3 d) { return (w.xz + d.xz * (9000 / max(d.y, 0.02))) * 0.00011 + float2(time * 0.006, time * 0.0022); }
float cloud_cover(float v) { return saturate((v - (0.52 - 0.12 * (clouds - 1))) * 3.2); }
// how much of the sun the clouds leave at a point in the world (their shadows drift over the ground)
float cloud_shade(float3 w, float3 s) { return clouds > 0 && s.y > 0.03 ? 1 - 0.35 * min(clouds, 1) * cloud_cover(clouds_at(cloud_uv(w, s), 3)) : 1; }
float3 at(float2 uv, float z) { return float3((uv.x * 2 - 1) * tan_x, (1 - uv.y * 2) * tan_y, 1) * z; }
float2 uv_of(float3 p) { return float2(p.x / (p.z * tan_x) * 0.5 + 0.5, 0.5 - p.y / (p.z * tan_y) * 0.5); }
float depth_at(float2 uv) { return t1.Load(int3(clamp(uv * size.xy, 0, size.xy - 1), 0)).r; }
float noise(float2 p) { p += frame * 5.588238; return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }
float3 in_camera(float3 w) { w -= eye; return float3(dot(w, right), dot(w, up), dot(w, fwd)); }
// where a point of this frame was in the last one's picture; z: its distance then. m: the game's own motion there, if it moves by itself
float2 was_at(float2 uv, float z, float4 m, out float old_z) {
    float4 P = float4(at(uv, z), 1);
    float3 q = float3(dot(back[0], P), dot(back[1], P), dot(back[2], P));
    old_z = q.z;
    return m.w > 0.5 ? uv + m.xy * float2(0.5, -0.5) : float2(q.x / (q.z * last_tan.x) * 0.5 + 0.5, 0.5 - q.y / (q.z * last_tan.y) * 0.5);
}
// the textures do not say what is metal. On bodies, strong yellow to orange is bronze or gold, cold grey is steel
float metal_of(float3 paint) {
    float hi = max(paint.r, max(paint.g, paint.b)), lo = min(paint.r, min(paint.g, paint.b)), full = (hi - lo) / (hi + 0.02);
    float gold = smoothstep(0.55, 0.8, full) * smoothstep(0.35, 0.55, paint.g / (paint.r + 0.01)) * step(paint.b, paint.g) * step(paint.g, paint.r * 1.05);
    float steel = smoothstep(0.16, 0.06, full) * smoothstep(0.03, 0.10, hi) * smoothstep(0.30, 0.14, hi) * 0.5 * step(paint.r, paint.b * 1.08);
    return max(gold, steel) * smoothstep(0.015, 0.06, hi) * metal;
}
bool sky(float z) { return z > zf * 0.98; }
// the trace's paint.a holds two things: how open to the sky the spot is (0..1; -1: the sky) and, in steps of 2, how much of the
// game's own glowing effects (magic, flames, health and save points) lies over it there (0..8 eighths)
float open_of(float a) { return a < 0 ? a : a - 2 * floor(a * 0.5); }
float effect_of(float a) { return a < 0 ? 0 : floor(a * 0.5) / 8; }

// A colour that runs over pales, as on film. Cut off instead, red stops first and green catches up: sunlit sand, gold clouds and storms
// burned to flat yellow. Above 0.8 the brightest part eases into 1, and about half of the brightness lost that way comes back as white (more, and flames lose their colour)
float3 pale(float3 c) {
    c = max(c, 0);
    const float m = max(c.r, max(c.g, c.b)), k = 0.8;
    if (m <= k) return c;
    const float s = (1 - (1 - k) * exp((k - m) / (1 - k))) / m, l = dot(c, LUM);
    // firelight pales through gold, as on film: straight to white it turns the pink of salmon
    const float3 one = lerp(c, 1 - (1 - k) * exp((k - c) / (1 - k)), step(k, c));
    return lerp(lerp(c * s, 1, 0.45 * (1 - exp(-l * (1 - s) / max(1 - l * s, 1e-3)))), one, 0.6 * saturate((c.r - c.b) / m * 2.5));
}
// The film (AgX, Troy Sobotka; the curve as Benjamin Wrensch fitted it): bright colours pale towards white as they do on film
// instead of turning into flat yellow and pink
float3 film(float3 c) {
    c = mul(float3x3(0.842479, 0.078434, 0.079224, 0.042328, 0.878469, 0.079166, 0.042376, 0.078434, 0.879143), max(c, 1e-6));
    float3 x = saturate((log2(c) + 12.47393) / 16.5), x2 = x * x, x4 = x2 * x2;
    x = 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
    x = pow(max(x, 0), 1 + 0.6 * contrast);
    x = lerp(dot(x, LUM).xxx, x, 1.25 * saturation);
    x = saturate(mul(float3x3(1.196879, -0.098021, -0.099030, -0.052897, 1.151903, -0.098961, -0.052972, -0.098043, 1.151074), x));
    // a real black point: AgX alone leaves the darkest tenth grey. A smooth toe on the brightness, l^2/(l+t) scaled to keep white
    // at 1, takes the floor down to black with no clipped step; the middle hardly moves (0.5 stays about 0.47). On the brightness
    // only: per colour it would drive the weak colours to nothing (lava light all orange)
    float l = dot(x, LUM), t = 0.06 * blacks + 1e-4;
    // and white that reaches white: AgX leaves sunlit marble near 0.75, the game drew it near 1. Without that the picture,
    // brought to the game's average brightness, has its darks lifted to make up for the dull top. A lift with the square of the
    // brightness, as strong as contrast says (0.95: 0.4 -> 0.44, 0.6 -> 0.72, 0.75 -> 1)
    return x * (l * (1 + t) / (l + t)) * (1 + 0.6 * contrast * l * l);
}
// the film, then the colour of the dark and of the light after the light of the place: night blue, daylight teal and gold, embers
// (rtx.hlsl suns grades the same way, to compare the result with the game's own picture)
float3 graded_auto(float3 c) {
    c = film(c);
    float warm = saturate((sun_color.r - sun_color.b) / (max(sun_color.r, sun_color.b) + 0.01) * 2), ember = saturate((warm - 0.8) * 5) * step(sun_color.b * 2.5, sun_color.r);
    float3 low = lerp(lerp(float3(0.85, 0.97, 1.19), float3(0.93, 1.01, 1.05), warm), float3(1.05, 0.95, 0.96), ember), high = lerp(float3(1.05, 1.0, 0.92), float3(1.09, 1.0, 0.87), warm);
    if (fixed_ > 0.5) { low = shade_tint / max(dot(shade_tint, LUM), 0.01); high = light_tint / max(dot(light_tint, LUM), 0.01); }
    c *= lerp(low, high, smoothstep(0.08, 0.65, dot(c, LUM)));
    // vibrance, as saturation says: the weak colours of stone, sky and cloth grow, the strong ones (skin, blood, fire) stay
    // (AgX takes much of the colour out; graded remasters show the light's colour in the whole picture)
    float l = dot(c, LUM), mx = max(c.r, max(c.g, c.b)), weak = 1 - saturate((mx - min(c.r, min(c.g, c.b))) / max(mx, 1e-4) * 1.6);
    return pale(l + (c - l) * (1 + max(saturation - 1, 0) * 2.5 * weak));
}
// and the place's own grade on top (places.ini): lift, gamma, gain as a colourist has them, and warmth (golden Olympus, moonlit
// Athens). Not in what suns measures: the colour match would undo it
float3 graded(float3 c) {
    c = graded_auto(c);
    c = pow(saturate(c * gain_ + lift * (1 - c)), 1 / max(gamma_, 0.1));
    float3 tint = lerp(lerp(1, float3(0.9, 0.97, 1.12), saturate(-warmth)), float3(1.1, 1.0, 0.86), saturate(warmth));
    return pale(c * tint / dot(tint, LUM));
}
