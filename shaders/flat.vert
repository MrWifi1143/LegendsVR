#version 450
// The height menu (LegendsVR draw.c): a quad given by its four corners in clip space (perspective-correct: each its own
// w) - the panel, or a laser's ribbon. Corners in strip order: uv (0,0), (1,0), (0,1), (1,1).
layout(push_constant) uniform Flat {
    vec4 c[4];   // the corners, clip space
    vec4 color;  // the laser's color (linear), a: opacity
    vec4 misc;   // x: 0 the panel (its texture), 1 a laser; y, z: the pointer on the panel (uv; < 0 none); w: its radius (of the height)
    vec4 misc2;  // x: the panel's width over its height
} p;
layout(location = 0) out vec2 v_uv;
void main() {
    int i = gl_VertexIndex;
    v_uv = vec2((i & 1) != 0 ? 1.0 : 0.0, (i & 2) != 0 ? 1.0 : 0.0);
    gl_Position = p.c[i];
}
