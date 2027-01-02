// The sharpening setting, for a replacement shader the runtime brings (an
// #include line names this file; tools/shaders/o2n_ownshaders.py puts it
// in): SHARPENING is 1 at full strength and 0 for none. The block is the
// runtime's (docs/profile.md, Shader swaps).
layout (binding = 0, std140) uniform _support
{
    vec4 translator[128];
    uvec4 runtime; // x: 1 when sampler 0 filters, y: the setting as a float
} support;

#define SHARPENING uintBitsToFloat(support.runtime.y)
