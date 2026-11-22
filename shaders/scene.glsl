// In the scene (draw.c vr_draw_balls_scene, the recomp's larecomp_plugin_scene_draw): a fragment of the mod's own
// drawing tested against the game's depth, lit by the picture's brightness around it, written as the picture stores it.
//   dz.x, dz.y: the game's depth of its eye space z (negative ahead) is (dz.x z + dz.y) / -z (its projection, from its
//   per-view constants); dz.z: the game's units a meter of ours; dz.w flags: 1 write sRGB-encoded values (the picture's
//   format isn't an sRGB one), 2 the depth there, 4 the game's depth ran -1..1 (stored as 0..1)
layout(set = 2, binding = 0) uniform sampler2D scene_depth;  // (its depth aspect, nearest)
layout(set = 3, binding = 0) uniform sampler2D scene_avg;    // (the picture shrunk to 64 x 64, its mips down to one texel)
// hidden: the game drew something nearer there (ze: the fragment's own eye space z, meters - negative ahead)
bool scene_hidden(vec2 uv, float ze, vec4 dz) {
    int fl = int(dz.w + 0.5);
    if ((fl & 2) == 0) return false;
    float d = textureLod(scene_depth, uv, 0.0).r;
    if ((fl & 4) != 0) d = d * 2.0 - 1.0;
    float den = d + dz.x;
    if (abs(den) < 1e-12) return false;   // (nothing drawn there: the sky)
    float zs = -dz.y / den;               // (the scene's eye space z there)
    float zb = ze * dz.z;                 // (ours, in the game's units)
    return zs < 0.0 && zs > zb + 0.004 * dz.z;  // (the scene nearer by more than 4 mm)
}
// the picture's light where it is: the brightness around it (a region of the picture) and of the whole picture -
// in daylight about 1, in the shade or at night less; a little of its color
vec3 scene_light(vec2 uv) {
    vec3 r = textureLod(scene_avg, uv, 3.0).rgb, g = textureLod(scene_avg, vec2(0.5), 6.0).rgb;
    vec3 a = pow(mix(g, r, 0.6), vec3(2.2));
    float l = dot(a, vec3(0.2126, 0.7152, 0.0722));
    float k = clamp(pow(l / 0.16, 0.6), 0.22, 1.2);
    return k * mix(vec3(1.0), a / max(l, 1e-4), 0.2);
}
vec3 scene_out(vec3 c, vec4 dz) {
    int fl = int(dz.w + 0.5);
    c = clamp(c, 0.0, 1.0);
    return (fl & 1) != 0 ? pow(c, vec3(1.0 / 2.2)) : c;
}
