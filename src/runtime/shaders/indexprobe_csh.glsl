#version 460
/* The negative index probe (nvn_indexprobe.c): one access at a signed index of
   a storage buffer, compiled as a game's shaders are. */
layout(local_size_x = 1) in;
layout(std140, binding = 0) uniform Params { ivec4 p; }; /* op, index, value, what
                                                      compare-and-swap expects */
layout(std430, binding = 0) coherent buffer Data { uint d[]; };
layout(std430, binding = 1) writeonly buffer Result { uint o[]; };

void main()
{
    int i = p.y;
    uint v = uint(p.z), r = 0u;
    if (p.x == 0) {
        r = d[i];
    } else if (p.x == 1) {
        d[i] = v;
    } else if (p.x == 2) {
        r = atomicAdd(d[i], v);
    } else {
        r = atomicCompSwap(d[i], uint(p.w), v);
    }
    o[0] = d[0];
    o[1] = r;
}
