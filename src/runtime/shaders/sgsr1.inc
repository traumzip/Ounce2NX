// SGSR 1's core, for every shader here that upscales with it (an #include
// line names this file; tools/shaders/o2n_ownshaders.py puts it in): after
// Qualcomm's Snapdragon Game Super Resolution 1 with its edge direction
// (BSD-3-Clause, notice in src/runtime/shaders/LICENSE-SGSR1.txt).
//
// A pixel starts as the bilinear stretch. Where the green of the texels
// around it changes, the twelve nearest are weighed by a Lanczos-like kernel
// that is narrow across the edge and wide along it, and red, green and blue
// all move by what that changes in the green. Values are on an even scale
// (as shown on a screen), 0 to 1.
//
//    b c      left  = i j f e, right = k l h g: textureGather at the corners
//  e f g h    e-f-i-j and g-h-k-l
//  i j k l    up    = b c: .wz of the corner above f-g-j-k
//    n o      down  = n o: .xy of the corner below it

// One texel: d from it to the pixel, c its green over the mean.
vec2 sgsr_tap(vec2 d, float c, float k, vec2 dir)
{
    float across = d.x * dir.y + d.y * dir.x;
    // a + 4 is the distance squared; the kernel is (a + 3) * a^3.
    float a = across * across * (clamp(c * c * k, 0.0, 1.0) * 0.7 - 1.0) +
              (d.x * d.x + (d.y * d.y - 4.0));
    float a2 = a * a;
    float w = (a * 3.0 + a2) * a2;
    return vec2(w, w * c);
}

// Whether the pixel, its green `centre`, is at an edge.
bool sgsr_edge(float centre, vec4 left)
{
    return abs(left.z - left.y) + abs(centre - left.y) + abs(centre - left.z) > 8.0 / 255.0;
}

// Whether the twelve texels around f are all in the picture, which goes from
// texel `first` to `last`: at its border a pixel stays bilinear.
bool sgsr_inside(vec2 f, vec2 first, vec2 last)
{
    vec2 room = min(f - first - 1.0, last - f - 2.0);
    return min(room.x, room.y) >= 0.0;
}

// What an edge's pixel moves by; p from texel f to it, in texels; strength
// of the sharpening, 0 (only the upscale) to 1 (twice the kernel's contrast,
// Qualcomm's setting).
float sgsr_move(vec2 p, float centre, vec4 left, vec4 right, vec2 up, vec2 down, float strength)
{
    float mean = (left.y + left.z + right.x + right.w) * 0.25;
    left -= mean;
    right -= mean;
    up -= mean;
    down -= mean;
    float k = 10.14185 / (dot(abs(left), vec4(1.0)) + dot(abs(right), vec4(1.0)) +
                          dot(abs(up), vec2(1.0)) + dot(abs(down), vec2(1.0)));
    k *= k;
    float a = right.x - left.z, b = right.w - left.y;
    vec2 dir = vec2(a + b, a - b);
    dir *= inversesqrt(dot(dir, dir) + 3.07574e-05);
    vec2 t = sgsr_tap(p, left.z, k, dir);
    t += sgsr_tap(p - vec2(1.0, 0.0), right.w, k, dir);
    t += sgsr_tap(p - vec2(0.0, 1.0), left.y, k, dir);
    t += sgsr_tap(p - vec2(1.0, 1.0), right.x, k, dir);
    t += sgsr_tap(p - vec2(-1.0, 0.0), left.w, k, dir);
    t += sgsr_tap(p - vec2(2.0, 0.0), right.z, k, dir);
    t += sgsr_tap(p - vec2(-1.0, 1.0), left.x, k, dir);
    t += sgsr_tap(p - vec2(2.0, 1.0), right.y, k, dir);
    t += sgsr_tap(p - vec2(0.0, -1.0), up.x, k, dir);
    t += sgsr_tap(p - vec2(1.0, -1.0), up.y, k, dir);
    t += sgsr_tap(p - vec2(0.0, 2.0), down.x, k, dir);
    t += sgsr_tap(p - vec2(1.0, 2.0), down.y, k, dir);
    // No ringing: within the four nearest texels.
    float hi = max(max(left.y, left.z), max(right.x, right.w));
    float lo = min(min(left.y, left.z), min(right.x, right.w));
    float move = clamp((1.0 + strength) * t.y / t.x, lo, hi) - (centre - mean);
    return clamp(move, -23.0 / 255.0, 23.0 / 255.0);
}
