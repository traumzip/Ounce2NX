// Replacement for the game's NDSR networks (agl_ndsr.pck, 24 compute shaders;
// shader_swap in patches/40-upscaling.ini): SGSR 1 in one pass. Same bindings
// and push constants as the networks: texture 0 the scene, image 0 the
// picture, bank 24 data[0] the input rectangle and data[1] the output one
// (x, y and the last pixel's offset).
//
// The networks' workgroups cover the picture in tiles of their own size;
// here each takes every n-th tile of 16x8 pixels, n the number that comes.
// 32 threads that run together make a block of 8x4, so most blocks are
// either flat or at an edge as a whole. The game reads the scene by texel:
// its sampler is one the runtime makes linear (docs/profile.md).
#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#extension GL_ARB_compute_shader : enable

layout (binding = 1, std140) uniform _cp_c24
{
    precise vec4 data[4096];
} cp_c24;

layout (binding = 0) uniform sampler2D cp_t_tcb_8;
layout (binding = 0, rgba8) uniform image2D cp_i_tcb_4A_rgba8;
layout (local_size_x = 128, local_size_y = 1, local_size_z = 1) in;

#include "sharpening.inc"
#include "sgsr1.inc"

// a / b for 0 <= a < 2^22 and b > 0: the GPU has no integer divide.
int quot(int a, int b)
{
    int q = int((float(a) + 0.5) / float(b));
    if (q * b > a) {
        q--;
    }
    if ((q + 1) * b <= a) {
        q++;
    }
    return q;
}

// The input rectangle's first and last texel, its texture's texel size, and
// the input pixels for one of the picture.
struct Scene {
    vec2 first, last, texel, step1;
};

vec4 green(Scene s, vec2 p)
{
    return textureGather(cp_t_tcb_8, p * s.texel, 1);
}

vec3 upscale(Scene s, ivec2 o)
{
    vec2 at = (vec2(o) + 0.5) * s.step1 + s.first;
    vec3 c = textureLod(cp_t_tcb_8, clamp(at, s.first + 0.5, s.last + 0.5) * s.texel, 0.0).rgb;
    vec2 p = at - 0.5, f = floor(p);
    p -= f;
    vec4 left = green(s, f + vec2(0.0, 1.0));
    if (sgsr_edge(c.g, left) && sgsr_inside(f, s.first, s.last)) {
        vec4 right = green(s, f + vec2(2.0, 1.0));
        vec2 up = green(s, f + vec2(1.0, 0.0)).wz;
        vec2 down = green(s, f + vec2(1.0, 2.0)).xy;
        c = clamp(c + sgsr_move(p, c.g, left, right, up, down, SHARPENING), 0.0, 1.0);
    }
    return c;
}

void main()
{
    ivec4 src = floatBitsToInt(cp_c24.data[0]);
    ivec4 dst = floatBitsToInt(cp_c24.data[1]);
    ivec2 size = dst.zw + 1;
    if (size.x < 1 || size.y < 1) {
        return;
    }
    Scene s;
    s.first = vec2(src.xy);
    s.last = vec2(src.xy + src.zw);
    s.texel = 1.0 / vec2(textureSize(cp_t_tcb_8, 0));
    s.step1 = vec2(src.zw + 1) / vec2(size);
    // This thread's pixel in a tile, and its first tile and the step to the
    // next in columns and rows of tiles.
    int l = int(gl_LocalInvocationID.x);
    ivec2 in_tile = ivec2((l & 7) + ((l >> 2) & 8), ((l >> 3) & 3) + ((l >> 4) & 4));
    int across = (size.x + 15) >> 4, down = (size.y + 7) >> 3;
    int groups = max(int(gl_NumWorkGroups.x * gl_NumWorkGroups.y), 1);
    int mine = int(gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x);
    ivec2 tile, next;
    tile.y = quot(mine, across);
    tile.x = mine - tile.y * across;
    next.y = quot(groups, across);
    next.x = groups - next.y * across;
    while (tile.y < down) {
        ivec2 o = tile * ivec2(16, 8) + in_tile;
        if (o.x < size.x && o.y < size.y) {
            imageStore(cp_i_tcb_4A_rgba8, dst.xy + o, vec4(upscale(s, o), 1.0));
        }
        tile += next;
        if (tile.x >= across) {
            tile.x -= across;
            tile.y++;
        }
    }
}
