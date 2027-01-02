// Replacement for the game's textured quad 97b3b56827e33df2 (shader_swap in
// patches/40-upscaling.ini) with SGSR 1. At a fixed 960x540 the game
// stretches its scene over the 1280x720 window with that shader and never
// runs its own FSR 1. Where the quad is that stretch, the pixel is upscaled
// in the same step; every other quad is drawn as before.
#version 450 core
#pragma optionNV(fastmath off)

layout (binding = 0) uniform sampler2D fp_t_tcb_8;
layout (location = 0) in vec4 in_attr0;
layout (location = 1) in vec4 in_attr1;
layout (location = 0) out vec4 out_attr0;

#include "sharpening.inc"
#include "sgsr1.inc"

// The texture reads as linear light, and SGSR wants an even scale. This is
// a square root in two operations, a few percent off; back() undoes it
// exactly.
#define EVEN(c) intBitsToFloat((floatBitsToInt(c) >> 1) + 0x1FBD1DF5)
vec3 back(vec3 c) { return intBitsToFloat((floatBitsToInt(max(c, vec3(1e-6))) - 0x1FBD1DF5) << 1); }

// The green of the four texels around the corner at p.
vec4 green(vec2 p)
{
    return EVEN(textureGather(fp_t_tcb_8, p * vec2(1.0 / 1280.0, 1.0 / 720.0), 1));
}

void main()
{
    vec2 uv = in_attr1.xy;
    vec4 c = texture(fp_t_tcb_8, uv);
    // One pixel's step, and the share of a texture of the window's size that
    // the whole window shows. The stretch shows the same share across and
    // down, from a quarter to 0.95, starting at the left edge.
    vec2 d = abs(vec2(dFdx(uv.x), dFdy(uv.y)));
    vec2 share = d * vec2(1280.0, 720.0);
    if (share.x > 0.25 && share.x < 0.95 && abs(share.x - share.y) < 0.01 &&
        abs(uv.x - gl_FragCoord.x * d.x) < 0.01) {
        vec2 p = uv * vec2(1280.0, 720.0) - 0.5, f = floor(p);
        p -= f;
        vec3 e = EVEN(c.xyz);
        vec4 left = green(f + vec2(0.0, 1.0));
        // The scene's last texel, and half of one for the step's rounding.
        vec2 last = share * vec2(1280.0, 720.0) - 0.5;
        if (sgsr_edge(e.y, left) && sgsr_inside(f, vec2(0.0), last)) {
            vec4 right = green(f + vec2(2.0, 1.0));
            vec2 up = green(f + vec2(1.0, 0.0)).wz;
            vec2 down = green(f + vec2(1.0, 2.0)).xy;
            c.xyz = back(min(e + sgsr_move(p, e.y, left, right, up, down, SHARPENING), vec3(1.0)));
        }
    }
    out_attr0 = c * in_attr0;
}
