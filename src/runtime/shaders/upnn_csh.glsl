#version 460
// gpu_upscale_standin (src/runtime/nvn_dk.c upsc_run): a listed upscaler
// dispatch replaced by a bilinear resize, from the texture the game's shader
// samples to the image it writes, both bound from the game's own handles as
// the shader declares them (texture 0, image 0 as rgba8: the image's own
// format is what the store writes). Four texel fetches: the texture unit
// decodes the format (a 2D engine copy would move shared-exponent formats
// such as E5BGR9 as raw bits), and the game's sampler plays no part.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D src;
layout(binding = 0, rgba8) uniform writeonly image2D dst;
layout(binding = 0, std140) uniform Par {
    uvec4 dst_size; // x, y: the image's width and height
    uvec4 xfer;     // x: the output transfer (xfer_out)
};

// The output transfer the game's shader applies (the profile's ":<transfer>"
// after its key): 0 none, 1 sqrt-linear (the texture holds sqrt(linear): c * c),
// 2 srgb-linear, 3 sqrt-srgb (sqrt(linear) to sRGB).
vec3 xfer_out(vec3 c, uint mode)
{
    c = max(c, vec3(0.0));
    if (mode == 1u) {
        return c * c;
    }
    if (mode == 2u) {
        vec3 hi = pow(max((c + 0.055) * (1.0 / 1.055), vec3(0.04045)), vec3(2.4));
        return mix(hi, c * (1.0 / 12.92), lessThan(c, vec3(0.04045)));
    }
    if (mode == 3u) {
        vec3 l = c * c;
        vec3 hi = 1.055 * pow(max(l, vec3(0.0031308)), vec3(1.0 / 2.4)) - 0.055;
        return mix(hi, l * 12.92, lessThan(l, vec3(0.0031308)));
    }
    return c;
}

void main()
{
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    ivec2 ds = ivec2(dst_size.xy);
    if (p.x >= ds.x || p.y >= ds.y) {
        return;
    }
    ivec2 ss = max(textureSize(src, 0), ivec2(1));
    vec2 f = (vec2(p) + 0.5) * vec2(ss) / vec2(ds) - 0.5;
    vec2 fl = floor(f);
    vec2 t = f - fl;
    ivec2 a = clamp(ivec2(fl), ivec2(0), ss - 1);
    ivec2 b = clamp(ivec2(fl) + 1, ivec2(0), ss - 1);
    vec3 c00 = texelFetch(src, a, 0).rgb;
    vec3 c10 = texelFetch(src, ivec2(b.x, a.y), 0).rgb;
    vec3 c01 = texelFetch(src, ivec2(a.x, b.y), 0).rgb;
    vec3 c11 = texelFetch(src, b, 0).rgb;
    vec3 o = mix(mix(c00, c10, t.x), mix(c01, c11, t.x), t.y);
    imageStore(dst, p, vec4(xfer_out(o, xfer.x), 1.0));
}
