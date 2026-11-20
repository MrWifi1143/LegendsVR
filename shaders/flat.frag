#version 450
// The height menu's panel (its pixels, drawn by menu.c; the pointer's dot on it) or a laser (bright at the hand, fading)
layout(push_constant) uniform Flat {
    vec4 c[4];
    vec4 color;
    vec4 misc;
    vec4 misc2;
} p;
layout(set = 0, binding = 0) uniform sampler2D panel;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
void main() {
    if (p.misc.x > 0.5) {  // (a laser: across u its width, soft edges; along v from the hand)
        float across = 1.0 - abs(v_uv.x * 2.0 - 1.0);
        float a = smoothstep(0.0, 0.6, across) * mix(1.0, 0.35, v_uv.y);
        o = vec4(p.color.rgb, p.color.a * a);
        return;
    }
    vec4 t = texture(panel, v_uv);
    if (p.misc.y >= 0.0) {  // (the pointer: a dot with a dark ring)
        vec2 d = (v_uv - p.misc.yz) * vec2(p.misc2.x, 1.0);
        float r = length(d), px = max(fwidth(v_uv.y), 1e-5);
        float dot_ = 1.0 - smoothstep(p.misc.w - px, p.misc.w + px, r);
        float ring = 1.0 - smoothstep(p.misc.w * 1.6 - px, p.misc.w * 1.6 + px, r);
        t.rgb = mix(t.rgb, vec3(0.02), ring * 0.8);
        t.a = max(t.a, ring * 0.8);
        t.rgb = mix(t.rgb, vec3(0.35, 0.85, 1.0), dot_);
        t.a = max(t.a, dot_);
    }
    o = t;
}
