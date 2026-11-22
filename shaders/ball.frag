#version 450
#ifdef SCENE
#extension GL_GOOGLE_include_directive : require
#endif
// A Poke Ball, ray-traced: the top half colored, the bottom white, a black band with the button facing `face`
layout(push_constant) uniform Ball {
    vec4 c_r;
    vec4 up;
    vec4 face;
    vec4 tn;
    vec4 top;
#ifdef SCENE
    vec4 dz;  // (scene.glsl)
    vec4 px;  // 1 / the target's width, height
#endif
} p;
layout(set = 0, binding = 0) uniform sampler2D icon;  // (the Pokemon's icon: a sticker on the top, when up.w is 1)
#ifdef SCENE
#include "scene.glsl"
#endif
layout(location = 0) in vec2 v_t;
layout(location = 0) out vec4 o;
void main() {
    vec3 d = normalize(vec3(v_t, -1.0));
    vec3 c = p.c_r.xyz;
    float r = p.c_r.w, b = dot(d, c);
    vec3 q = c - d * b;
    float miss = length(q) - r;                                  // (meters off the silhouette; < 0: on the ball)
    float px = max(fwidth(v_t.x), 1e-6) * b;                      // (meters a pixel spans there)
    float cov = clamp(0.5 - miss / px, 0.0, 1.0);
    if (cov <= 0.0) discard;
    float t = b - sqrt(max(r * r - dot(q, q), 0.0));
#ifdef SCENE
    vec2 suv = gl_FragCoord.xy * p.px.xy;
    if (scene_hidden(suv, d.z * t, p.dz)) discard;
#endif
    vec3 n = normalize(d * t - c);
    vec3 up = normalize(p.up.xyz), fc = normalize(p.face.xyz);
    float hu = dot(n, up), bo = dot(n, fc);
    vec3 base = abs(hu) < 0.06 ? vec3(0.02) : hu > 0.0 ? p.top.rgb : vec3(0.85);
    if (bo > 0.9) base = bo > 0.955 ? vec3(0.9) : vec3(0.02);   // (the button: white, a black ring)
    if (p.up.w > 0.5 && hu > 0.3) {  // (the icon on the top cap, upright for you looking down: its up away from you)
        vec3 e1 = normalize(cross(fc, up));
        vec2 uv = vec2(dot(n, e1), -dot(n, fc)) * 0.56 + 0.5;
        if (all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)))) {
            vec4 ic = texture(icon, uv);
            base = mix(base, ic.rgb, ic.a);
        }
    }
    vec3 L = normalize(up * 0.8 + vec3(0.3, 0.0, 0.6));
    vec3 H = normalize(L - d);
    float lam = max(dot(n, L), 0.0), spec = pow(max(dot(n, H), 0.0), 48.0);
#ifdef SCENE
    vec3 li = scene_light(suv);
    vec3 col = base * (0.3 + 0.8 * lam) * li + vec3(spec * 0.45) * min(li, vec3(1.0));
#else
    vec3 col = base * (0.3 + 0.8 * lam) + vec3(spec * 0.45);
#endif
    float rim = pow(1.0 - abs(dot(n, -d)), 2.0);  // (in reach: a warm rim)
    col = mix(col, vec3(1.0, 0.9, 0.45), p.face.w * clamp(0.1 + 0.9 * rim, 0.0, 1.0) * 0.8);
#ifdef SCENE
    o = vec4(scene_out(col, p.dz), cov * p.top.a);
#else
    o = vec4(col, cov * p.top.a);
#endif
}
