#version 450
#ifdef SCENE
#extension GL_GOOGLE_include_directive : require
#endif
// A ball model: its color texture lit simply (light from above), the Pokemon's icon on its top (model +y up, +z the
// button's side, away from you on the belt), a warm rim when your hand can take it
layout(push_constant) uniform Mesh {
    vec4 r0, r1, r2;
    vec4 tn;          // (SCENE: w 1 / the target's width)
    vec4 up;
    vec4 misc;        // (SCENE: w 1 / the target's height)
    vec4 paint;
#ifdef SCENE
    vec4 dz;          // the game's depth (a z + b) / -z of its eye space z (a, b), its units a meter, flags (scene.glsl)
#endif
} p;
layout(set = 0, binding = 0) uniform sampler2D icon;
layout(set = 1, binding = 0) uniform sampler2D alb;
#ifdef SCENE
#include "scene.glsl"
#endif
layout(location = 0) in vec3 v_n;
layout(location = 1) in vec3 v_mn;
layout(location = 2) in vec2 v_uv;
layout(location = 3) in vec3 v_e;
layout(location = 0) out vec4 o;
float hash(vec2 q) { return fract(sin(dot(q, vec2(12.9898, 78.233))) * 43758.5453); }
float vnoise(vec2 q) {  // (value noise)
    vec2 i = floor(q), f = fract(q), s = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1, 0)), s.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), s.x), s.y);
}
void main() {
#ifdef SCENE
    vec2 suv = gl_FragCoord.xy * vec2(p.tn.w, p.misc.w);
    if (scene_hidden(suv, v_e.z, p.dz)) discard;
#endif
    vec3 n = normalize(v_n), d = normalize(v_e), mn = normalize(v_mn);
    vec3 base = texture(alb, v_uv).rgb;
    if (p.misc.y > 0.5 && mn.y > 0.55) {
        vec2 iuv = vec2(-mn.x, -mn.z) * 0.85 + 0.5;  // (a sticker on the top, the ball around it)
        if (all(greaterThan(iuv, vec2(0.0))) && all(lessThan(iuv, vec2(1.0)))) {
            vec4 ic = texture(icon, iuv);
            base = mix(base, ic.rgb, ic.a);
        }
    }
    if (p.misc.z > 0.5) {  // (a short dry-brush dab of paint on its upper side toward you - clear of the top's knob and the button)
        vec3 cn = normalize(vec3(0.0, 0.75, -0.66));  // (centered on the face toward you, between the knob and the band)
        vec3 t = normalize(cross(vec3(0.0, 1.0, 0.0), cn)), b = cross(cn, t);
        float on = dot(mn, cn);
        if (on > 0.6) {
            float u = dot(mn, t), v = dot(mn, b);                      // (along the stroke, across it)
            float L = 0.27, W = 0.075;  // (inside the plain face - clear of the balls' own stripes)
            float k = clamp(u / L * 0.5 + 0.5, 0.0, 1.0);             // (0 its start, 1 its dry end)
            float w = W * (1.05 - 0.35 * k * k) + 0.012 * (vnoise(vec2(u * 26.0, 3.1)) - 0.5);
            float endL = L + 0.05 * (vnoise(vec2(v * 34.0, 7.7)) - 0.5) - 0.06 * k * vnoise(vec2(v * 90.0, 1.3));
            float body = smoothstep(w, w - 0.012, abs(v)) * smoothstep(endL, endL - 0.03, abs(u));
            float bristle = vnoise(vec2(v * 160.0, u * 4.0));            // (lines along it)
            float dry = smoothstep(0.35, 1.0, k) * 0.75;                // (gaps toward the end)
            float m = body * smoothstep(dry - 0.08, dry + 0.08, bristle);
            vec2 cell = floor(vec2(u, v) * 55.0);                       // (a few specks off its ends)
            float sp = step(0.985, hash(cell)) * step(L * 0.7, abs(u)) * step(abs(v), W * 1.8) * step(abs(u), L * 1.25);
            m = max(m, sp * step(length(fract(vec2(u, v) * 55.0) - 0.5), 0.35));
            vec3 pc = pow(p.paint.rgb, vec3(2.2)) * (0.88 + 0.12 * bristle);
            base = mix(base, pc, m * 0.95);
        }
    }
    vec3 up = normalize(p.up.xyz), L = normalize(up * 0.8 + vec3(0.3, 0.0, 0.6)), H = normalize(L - d);
    float lam = max(dot(n, L), 0.0), spec = pow(max(dot(n, H), 0.0), 40.0);
#ifdef SCENE
    vec3 li = scene_light(suv);  // (the picture's own brightness around it: a ball in the shade is darker)
    vec3 col = base * (0.35 + 0.8 * lam) * li + vec3(spec * 0.25) * min(li, vec3(1.0));
#else
    vec3 col = base * (0.35 + 0.8 * lam) + vec3(spec * 0.25);
#endif
    float rim = pow(1.0 - abs(dot(n, -d)), 2.0);
    col = mix(col, vec3(1.0, 0.9, 0.45), p.misc.x * clamp(0.1 + 0.9 * rim, 0.0, 1.0) * 0.8);
#ifdef SCENE
    o = vec4(scene_out(col, p.dz), 1.0);
#else
    o = vec4(col, 1.0);
#endif
}
