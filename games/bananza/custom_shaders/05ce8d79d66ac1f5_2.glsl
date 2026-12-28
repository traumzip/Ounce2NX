// The fast version of 05ce8d79d66ac1f5.glsl (FXAA in place of the game's
// SMAA blend pass; same bindings): two gathers find an edge, and four more
// reads along its direction smooth it. No walk to the edge's ends. A pixel
// without an edge takes three reads.
#version 450 core

layout (binding = 1, std140) uniform _fp_c24
{
    precise vec4 data[4096];
} fp_c24;

layout (binding = 1) uniform sampler2D fp_t_tcb_8;
layout (location = 0) in vec4 in_attr0;

layout (location = 0) out vec4 out_attr0;

void main()
{
    vec2 px = fp_c24.data[0].xy, c = in_attr0.xy;
    // x: left below, y: right below, z: right above, w: left above (below:
    // the next row).
    vec4 a = sqrt(max(textureGather(fp_t_tcb_8, c - 0.5 * px, 1), vec4(0.0)));
    vec4 b = sqrt(max(textureGather(fp_t_tcb_8, c + 0.5 * px, 1), vec4(0.0)));
    float lm = a.y, lw = a.x, ln = a.z, ls = b.x, le = b.z;
    float lo = min(lm, min(min(ln, ls), min(lw, le)));
    float hi = max(lm, max(max(ln, ls), max(lw, le)));
    vec4 cm = textureLod(fp_t_tcb_8, c, 0.0);
    if (hi - lo < max(0.0312, hi * 0.125)) {
        out_attr0 = cm;
        return;
    }
    // Along the edge: across the change of brightness, the two corners the
    // gathers have included.
    float d1 = b.y - a.w;
    vec2 g = vec2(2.0 * (le - lw) + d1, 2.0 * (ls - ln) + d1);
    vec2 dir = vec2(-g.y, g.x);
    float least = min(abs(dir.x), abs(dir.y)) + (ln + ls + lw + le) * 0.03125 + 0.0078125;
    dir = clamp(dir / least, vec2(-8.0), vec2(8.0)) * px;
    vec4 near = 0.5 * (textureLod(fp_t_tcb_8, c - dir * 0.1666667, 0.0) +
                       textureLod(fp_t_tcb_8, c + dir * 0.1666667, 0.0));
    vec4 wide = 0.5 * near + 0.25 * (textureLod(fp_t_tcb_8, c - dir * 0.5, 0.0) +
                                     textureLod(fp_t_tcb_8, c + dir * 0.5, 0.0));
    float lum = sqrt(max(wide.g, 0.0));
    out_attr0 = lum < lo || lum > hi ? near : wide;
}
