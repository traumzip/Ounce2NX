// Replacement for the game's FSR 1 EASU pass 97770f7d096c3f6e (shader_swap in
// patches/40-upscaling.ini) with SGSR 1, which sharpens too: a copy replaces
// the RCAS pass after it. Compute, 64 threads, 16x16 pixels a group, 4 pixels
// each. Same bindings, constants and pixel layout as the original:
// cp_c3.data[0] = con0 (input/output scale, offset), data[1] = con1
// (1/texture size), data[4].x == 1 squares the output, as the original does.
// The texture is only gathered, so the game's sampler does not matter.
// The input is the viewport (con0.xy * output size).
#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#extension GL_ARB_compute_shader : enable

layout (binding = 1, std140) uniform _cp_c3
{
    precise vec4 data[4096];
} cp_c3;

layout (binding = 0) uniform sampler2D cp_t_tcb_8;
layout (binding = 0, rgba8) uniform image2D cp_i_tcb_48_rgba8;
layout (local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

#include "sharpening.inc"
#include "sgsr1.inc"

// The channel n of texel i and the ones right, below and diagonally below it:
// x (0,1), y (1,1), z (1,0), w (0,0).
#define AROUND(i, n) textureGather(cp_t_tcb_8, ((i) + 1.0) * rcp, n)

vec3 upscale(vec2 ip, vec4 con0, vec2 rcp, vec2 last)
{
    // Input position with texel centres at whole numbers.
    vec2 pp = clamp(ip * con0.xy + con0.zw, vec2(0.0), last);
    vec2 i = min(floor(pp), last - 1.0);
    vec2 f = pp - i;
    vec4 g = AROUND(i, 1), r = AROUND(i, 0), b = AROUND(i, 2);
    vec4 w = vec4(1.0 - f.x, f.x, f.x, 1.0 - f.x) * vec4(f.y, f.y, 1.0 - f.y, 1.0 - f.y);
    vec3 c = vec3(dot(r, w), dot(g, w), dot(b, w));
    // The left two texels, as sgsr_edge takes them.
    if (sgsr_edge(c.g, vec4(0.0, g.x, g.w, 0.0)) && sgsr_inside(i, vec2(0.0), last)) {
        vec4 left = AROUND(i + vec2(-1.0, 0.0), 1), right = AROUND(i + vec2(1.0, 0.0), 1);
        vec2 up = AROUND(i + vec2(0.0, -1.0), 1).wz, down = AROUND(i + vec2(0.0, 1.0), 1).xy;
        c = clamp(c + sgsr_move(f, c.g, left, right, up, down, SHARPENING), 0.0, 1.0);
    }
    return c;
}

void main()
{
    uint lx = gl_LocalInvocationID.x;
    ivec2 first = ivec2(gl_WorkGroupID.xy) * 16 +
                  ivec2(int(bitfieldExtract(lx >> 1u, 0, 3)),
                        int((lx & 1u) | (bitfieldExtract(lx >> 3u, 0, 3) & ~1u)));
    vec4 con0 = cp_c3.data[0];
    vec2 rcp = cp_c3.data[1].xy;
    vec2 last = max(con0.xy * vec2(gl_NumWorkGroups.xy * 16u) - 1.0, vec2(1.0));
    bool squared = floatBitsToInt(cp_c3.data[4].x) == 1;
    for (int n = 0; n < 4; n++) {
        ivec2 ip = first + ivec2(n & 1, n >> 1) * 8;
        vec3 c = upscale(vec2(ip), con0, rcp, last);
        imageStore(cp_i_tcb_48_rgba8, ip, vec4(squared ? c * c : c, 1.0));
    }
}
