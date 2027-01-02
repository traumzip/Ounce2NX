// Donkey Kong Bananza: menu layers drawn into an image of their own take
// the picture's size. Source of patches/85-menu-images.ini: run
// scripts/o2n_cave.py on this file after a change.
//
// The game's menus are laid out on 1920x1080 units. A pane with a
// CaptureOn or DynamicCaptureOn entry is drawn into an image first, which
// the menu then shows as a texture. The game makes two images for it:
//   main+0x14a220  the pane's own image, kept while the menu lives: the
//                  pane's size in units (+0x50, +0x54) times its
//                  CaptureScale entry, rounded
//   main+0x30b754  the image the pane is drawn into, from a pool shared by
//                  all of them: the pane's size again, or with bit 4 of
//                  its flags the pixels it covers on the screen
// So a full-screen layer takes 1920x1080 pixels twice, for a picture of
// 1280x720 at most. Here both take the picture's height over 1080 of it.
// The viewport follows the image and the projection the pane, so the
// content stays the same. An image under 1280 wide keeps its size: a small
// pane may be shown enlarged.
//
// A menu may lay such an image on by its own size, as units of the layout
// (the scene behind the gold banners). The game tells the menu that size
// in the image's texture entry, so the entry keeps the game's numbers:
//   main+0x14a660  CaptureOn: the image's pixels. Here the size from before
//                  the image was made smaller, rounded as the game does
//   main+0x300eb0, main+0x17026f4
//                  DynamicCaptureOn, before the menu is laid out: the
//                  pane's share of the picture. Here its share of 1920x1080,
//                  the Switch 2's picture, where the picture is smaller
// What draws or filters an image takes the size from the image itself. The
// end of main+0x30a560 stores a dynamic image's pixels once it is drawn;
// the two places above replace them before the menu reads the size again.
//
// main+0x14a338 (mov w0, #0xc0): s9 and s8 the width and height, both ways
// into it joined; s0, s1, w0 and w8 are written after, and the four bytes at
// sp+0x58 are the function's padding. main+0x14a660 (strh w24, [x20, #256]):
// w24 and w25 the size, x20 the pane; w8 is written after. main+0x30b7ec
// (cmp w26, #0, read by the ccmp after it): w26 and w27 the width and
// height, w8 the flags; w9, w10, s0 and s1 are written after. main+0x300eb0
// and main+0x17026f4 (ldp s2, s4, [pane, #80]): s0 and s1 the picture's
// width and height; x8 and s3 are written or unused after.
//! base = 0xb80
//! patch = main+0x14a338 0x52801800 b:{kept} Menu images: a layer's own image at the picture's size
//! patch = main+0x14a660 0x79020298 b:{kept_size} Menu images: its size for the menu stays the game's
//! patch = main+0x30b7ec 0x7100035f b:{drawn} Menu images: the image it is drawn into at the picture's size
//! patch = main+0x300eb0 0x2d4a1302 b:{dynamic_size} Menu images: a layer drawn each frame keeps its size too
//! patch = main+0x17026f4 0x2d4a12a2 b:{dynamic_size_2} Menu images: the same, for the game's second kind of picture
//! scene_size = cave+0xb70 0x0 0x0 handheld.hf Menu images: the picture's height
    .text
    .p2align 4
kept:
    str     wzr, [sp, #0x58]        // 0: the image has the game's size
    mov     w0, #0x44a00000         // 1280.0
    fmov    s0, w0
    fcmp    s9, s0
    b.lt    kept_back
    fcvtas  w0, s9                  // the game's size, halves away from zero
    fcvtas  w8, s8
    orr     w0, w0, w8, lsl #16
    str     w0, [sp, #0x58]
    ldr     s0, kept - 0x10         // the picture's height
    mov     w0, #0x44870000         // 1080.0
    fmov    s1, w0
    fdiv    s0, s0, s1
    fmul    s9, s9, s0
    fmul    s8, s8, s0
kept_back:
    mov     w0, #0xc0
    b       main_14a33c
kept_size:
    ldr     w8, [sp, #0x58]
    cbz     w8, kept_size_back
    and     w24, w8, #0xffff
    lsr     w25, w8, #16
kept_size_back:
    strh    w24, [x20, #256]
    b       main_14a664
drawn:
    tbnz    w8, #4, drawn_back      // the pixels on the screen already
    cmp     w26, #1280
    b.lo    drawn_back
    ldr     s0, kept - 0x10
    mov     w9, #0x44870000         // 1080.0
    fmov    s1, w9
    fdiv    s0, s0, s1
    ucvtf   s1, w26
    fmul    s1, s1, s0
    fcvtau  w26, s1
    ucvtf   s1, w27
    fmul    s1, s1, s0
    fcvtau  w27, s1
drawn_back:
    cmp     w26, #0
    b       main_30b7f0

    // The Switch 2's picture in place of a smaller one of ours.
    .macro  switch2_picture
    ldr     s2, kept - 0x10
    mov     w8, #0x44870000         // 1080.0
    fmov    s3, w8
    fcmp    s2, s3
    b.ge    1f
    fcmp    s1, s2                  // another picture: the game's own
    b.ne    1f
    mov     w8, #0x44f00000         // 1920.0
    fmov    s0, w8
    fmov    s1, s3
1:
    .endm
dynamic_size:
    switch2_picture
    ldp     s2, s4, [x24, #80]
    b       main_300eb4
dynamic_size_2:
    switch2_picture
    ldp     s2, s4, [x21, #80]
    b       main_17026f8
