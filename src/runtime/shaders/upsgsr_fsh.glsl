#version 460
// "SGSR 1" (o2n/upscale.h): Snapdragon Game Super Resolution 1, the
// upscaler of sgsr1.inc, in one pass. Its tone-mapped variant carries the
// source's alpha.

layout (location = 0) out vec4 out_colour;
layout (binding = 0) uniform sampler2D src;
layout (std140, binding = 0) uniform Up {
    vec4 frag; // output position: x = fc.x + frag.x, y = fc.y * frag.y + frag.z
    vec4 map;  // source texel coordinate = output position * map.xy + map.zw
    vec4 lim;  // texel centres of the crop's edges
    vec4 misc; // xy: 1 / texture size, z: the sharpening's strength
    ivec4 box; // first and last texel of the crop
};

#include "sgsr1.inc"

#ifdef O2N_TM
// The tone-mapped variant (o2n/upscale.h; app/Makefile defines O2N_TM):
// the source is linear light. SGSR wants the even scale of a screen, so it
// reads through the square root of c / (1 + max(r, g, b)), and of its green
// through that of g / (1 + g), the same for a grey.
float even(float g)
{
    g = max(g, 1.0 / 65536.0);
    return g * inversesqrt(g * g + g);
}

vec4 even(vec4 g)
{
    g = max(g, vec4(1.0 / 65536.0));
    return g * inversesqrt(g * g + g);
}

vec2 even(vec2 g)
{
    g = max(g, vec2(1.0 / 65536.0));
    return g * inversesqrt(g * g + g);
}

// c, its green g on that scale, moved by m there. The way back is steep for
// bright light, so no channel goes above the new green or c's brightest.
vec3 moved(vec3 c, float g, float m)
{
    c = max(c, vec3(1.0 / 65536.0));
    c *= inversesqrt(c * (1.0 + max(max(c.r, c.g), c.b)));
    float top = min(max(max(max(c.r, c.g), c.b), g + m), 1.0 - 1.0 / 8192.0);
    c = min(max(c + m, vec3(0.0)), vec3(top));
    c *= c;
    return c / (1.0 - max(max(c.r, c.g), c.b));
}
#else
#define even(g) (g)
#define moved(c, g, m) clamp((c) + (m), 0.0, 1.0)
#endif

// The green of the four texels around the corner at p.
vec4 green(vec2 p)
{
    return even(textureGather(src, p * misc.xy, 1));
}

void main()
{
    vec2 o = vec2(gl_FragCoord.x + frag.x, gl_FragCoord.y * frag.y + frag.z);
    vec2 s = o * map.xy + map.zw;
    vec4 c = textureLod(src, clamp(s, lim.xy, lim.zw) * misc.xy, 0.0);
    vec2 p = s - 0.5, f = floor(p);
    p -= f;
    float centre = even(c.g);
    vec4 left = green(f + vec2(0.0, 1.0));
    if (sgsr_edge(centre, left) && sgsr_inside(f, vec2(box.xy), vec2(box.zw))) {
        vec4 right = green(f + vec2(2.0, 1.0));
        vec2 up = green(f + vec2(1.0, 0.0)).wz;
        vec2 down = green(f + vec2(1.0, 2.0)).xy;
        c.rgb = moved(c.rgb, centre, sgsr_move(p, centre, left, right, up, down, misc.z));
    }
#ifdef O2N_TM
    out_colour = c;
#else
    out_colour = vec4(c.rgb, 1.0);
#endif
}
