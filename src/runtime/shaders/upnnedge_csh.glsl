#version 460
// gpu_upscale_standin = edge (src/runtime/nvn_dk.c upsc_run): a listed upscaler
// dispatch replaced by an edge-following resize with sharpening, in one pass.
// Same bindings and local size as the bilinear resize (upnn_csh.glsl), which
// the runtime uses instead when the game's sampler does not filter linearly
// or does not clamp.
//
// The texture's size is read here, so the texture need not be registered with
// the runtime (its table can be full).
//
// Seven bilinear samples at most:
//  - the position and one texel right, left, below and above it: the edge's
//    direction and length as FSR 1's EASU works them out (AMD FidelityFX FSR 1,
//    MIT: LICENSE-FSR1.txt), on the samples;
//  - where there is an edge, two more samples one texel along it;
//  - the centre less the mean of the cross (sharpening), kept within the range
//    of the five samples, so there is no ringing.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D src;
layout(binding = 0, rgba8) uniform writeonly image2D dst;
layout(binding = 0, std140) uniform Par {
    vec4 map;   // xy: 1 / the image's size; z: strength along the edge (0 to 1); w: sharpening (0 to 1.5)
    uvec4 xfer; // x: the output transfer (xfer_out)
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
    ivec2 p = ivec2(gl_GlobalInvocationID.xy); // outside the image the store does nothing
    vec2 px = 1.0 / vec2(textureSize(src, 0));
    vec2 uv = vec2(p) * map.xy + 0.5 * map.xy;
    vec2 hi = uv + px, lo = uv - px;
    vec3 c = textureLod(src, uv, 0.0).rgb;
    vec3 r = textureLod(src, vec2(hi.x, uv.y), 0.0).rgb;
    vec3 l = textureLod(src, vec2(lo.x, uv.y), 0.0).rgb;
    vec3 d = textureLod(src, vec2(uv.x, hi.y), 0.0).rgb;
    vec3 u = textureLod(src, vec2(uv.x, lo.y), 0.0).rgb;
    vec3 mn = min(min(min(r, l), min(d, u)), c);
    vec3 mx = max(max(max(r, l), max(d, u)), c);
    vec3 o = c + map.w * (c - 0.25 * ((r + l) + (d + u)));
    if (mx.g - mn.g > 6.0 / 255.0) {
        vec2 g = vec2(r.g - l.g, d.g - u.g);
        vec2 m = vec2(max(abs(r.g - c.g), abs(c.g - l.g)), max(abs(d.g - c.g), abs(c.g - u.g)));
        vec2 e = min(abs(g) / (m + 1.0 / 1024.0), vec2(1.0));
        float len = dot(e, e) * 0.5;
        vec2 t = vec2(-g.y, g.x) * px * inversesqrt(dot(g, g) + 1.0 / 65536.0);
        vec3 a = textureLod(src, uv + t, 0.0).rgb + textureLod(src, uv - t, 0.0).rgb;
        o += (0.5 * a - c) * (map.z * len * len);
    }
    imageStore(dst, p, vec4(xfer_out(min(max(o, mn), mx), xfer.x), 1.0));
}
