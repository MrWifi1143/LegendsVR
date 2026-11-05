#version 450
// A ball (LegendsVR belt, draw.c): the square around a sphere in the eye's image - the fragments ray-trace the sphere.
// Eye space: x right, y up, -z ahead; the image spans the view tangents -rx..rx across and ry..-ry down.
layout(push_constant) uniform Ball {
    vec4 c_r;   // the center (eye space, meters), the radius
    vec4 up;    // the world's up in eye space; w: 1 the icon drawn on top
    vec4 face;  // where the button faces (eye space); w: highlight 0..1
    vec4 tn;    // rx, ry: the image's tangents
    vec4 top;   // the top half's color (linear), a: opacity
} p;
layout(location = 0) out vec2 v_t;
void main() {
    vec3 c = p.c_r.xyz;
    float r = p.c_r.w, z = max(-c.z, 1e-3);
    vec2 ct = c.xy / z;
    float rt = r / sqrt(max(z * z - r * r, 1e-6)) * (1.2 + 0.6 * dot(ct, ct));
    vec2 k = vec2((gl_VertexIndex & 1) != 0 ? 1.0 : -1.0, (gl_VertexIndex & 2) != 0 ? 1.0 : -1.0);
    v_t = ct + k * rt;
    gl_Position = vec4(v_t.x / p.tn.x, -v_t.y / p.tn.y, 0.0, 1.0);
}
