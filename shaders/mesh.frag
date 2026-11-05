#version 450
// A ball model: its color texture lit simply (light from above), the Pokemon's icon on its top (model +y up, +z the
// button's side, away from you on the belt), a warm rim when your hand can take it
layout(push_constant) uniform Mesh {
    vec4 r0, r1, r2;
    vec4 tn;
    vec4 up;
    vec4 misc;
    vec4 paint;
} p;
layout(set = 0, binding = 0) uniform sampler2D icon;
layout(set = 1, binding = 0) uniform sampler2D alb;
layout(location = 0) in vec3 v_n;
layout(location = 1) in vec3 v_mn;
layout(location = 2) in vec2 v_uv;
layout(location = 3) in vec3 v_e;
layout(location = 0) out vec4 o;
void main() {
    vec3 n = normalize(v_n), d = normalize(v_e), mn = normalize(v_mn);
    vec3 base = texture(alb, v_uv).rgb;
    if (p.misc.y > 0.5 && mn.y > 0.55) {
        vec2 iuv = vec2(-mn.x, -mn.z) * 0.85 + 0.5;  // (a sticker on the top, the ball around it)
        if (all(greaterThan(iuv, vec2(0.0))) && all(lessThan(iuv, vec2(1.0)))) {
            vec4 ic = texture(icon, iuv);
            base = mix(base, ic.rgb, ic.a);
        }
    }
    if (p.misc.z > 0.5) {  // (a streak of paint over the top: a tilted great circle, brushed edges, fading at its ends)
        vec3 pn = normalize(vec3(0.8, 0.1, -0.55)), a2 = normalize(vec3(0.0, 1.0, 0.0) - pn * pn.y), a1 = cross(a2, pn);  // (a2: the top's way)
        float ang = atan(dot(mn, a2), dot(mn, a1));             // (along the stroke)
        float across = dot(mn, pn);                             // (off its middle)
        float wob = 0.03 * sin(ang * 9.0 + 1.3) + 0.02 * sin(ang * 23.0);
        float width = 0.2 + wob, ends = smoothstep(1.25, 0.85, abs(ang - 1.57) + 0.08 * sin(across * 40.0));  // (about 100 degrees long)
        float m = smoothstep(width, width - 0.035, abs(across + 0.02 * sin(ang * 5.0))) * ends;
        float bristle = 0.85 + 0.15 * sin(across * 140.0 + ang * 3.0);
        vec3 pc = pow(p.paint.rgb, vec3(2.2)) * bristle;           // (sRGB to linear)
        base = mix(base, pc, m * 0.92);
    }
    vec3 up = normalize(p.up.xyz), L = normalize(up * 0.8 + vec3(0.3, 0.0, 0.6)), H = normalize(L - d);
    float lam = max(dot(n, L), 0.0), spec = pow(max(dot(n, H), 0.0), 40.0);
    vec3 col = base * (0.35 + 0.8 * lam) + vec3(spec * 0.25);
    float rim = pow(1.0 - abs(dot(n, -d)), 2.0);
    col = mix(col, vec3(1.0, 0.9, 0.45), p.misc.x * clamp(0.1 + 0.9 * rim, 0.0, 1.0) * 0.8);
    o = vec4(col, 1.0);
}
