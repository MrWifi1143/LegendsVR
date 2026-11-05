#version 450
// A ball model (draw.c): model space -> the eye's (rows of a 3x4: rotation x scale, translation), projected by the
// image's view tangents; depth reversed (near / distance: closer is greater)
layout(push_constant) uniform Mesh {
    vec4 r0, r1, r2;  // model -> eye
    vec4 tn;          // rx, ry, near, unused
    vec4 up;          // the world's up in eye space
    vec4 misc;        // x: highlight, y: 1 the icon on top, z: 1 the paint streak
    vec4 paint;       // the streak's color (sRGB)
} p;
layout(location = 0) in vec3 pos;
layout(location = 1) in vec3 nrm;
layout(location = 2) in vec2 uv;
layout(location = 0) out vec3 v_n;   // eye space
layout(location = 1) out vec3 v_mn;  // model space
layout(location = 2) out vec2 v_uv;
layout(location = 3) out vec3 v_e;   // eye-space position
void main() {
    vec4 q = vec4(pos, 1.0);
    vec3 e = vec3(dot(p.r0, q), dot(p.r1, q), dot(p.r2, q));
    v_n = normalize(vec3(dot(p.r0.xyz, nrm), dot(p.r1.xyz, nrm), dot(p.r2.xyz, nrm)));
    v_mn = nrm, v_uv = vec2(uv.x, 1.0 - uv.y), v_e = e;  // (the game's UVs count v from the bottom)
    gl_Position = vec4(e.x / p.tn.x, -e.y / p.tn.y, p.tn.z, -e.z);
}
