#!/usr/bin/env python3
"""Write a synthetic capture recording (PICACAP/PICAIDX version 1, frame records "FRAM") for
pica-replay's tests, and print what `pica-replay replay` must print for it.

  make-capture.py DIR KIND

KIND is one of the recordings below. Every byte is made up here (command lists we wrote, memory
filled with a counter), never taken from the game (AGENTS.md section 1). The expected output is
computed here, apart from runtime/pica/replay: the memory line from our own image of VRAM and the
linear heap after applying every MEMORY record in order, then the last line.

  end        4 frames that replay to "pica: END after 4 frames"
  draw       the same, and frame 2's list flushes and invalidates the framebuffer, then sets up
             and draws one triangle of a vertex array in VRAM with 16-bit indices in the linear
             heap (DRAWELEMENTS) with a vertex program we wrote, whose combiner (stages of zeros)
             reads no texture (frame 0 enabled unit 0) and which stops at COLOR_OPERATION, zero:
             a logic op
  triangle   the same as end, and frame 2 draws two triangles into the bottom screen's buffer:
             one in the vertices' colours, one in a combiner constant, over a background we
             filled; frame 3 transfers it and loads the framebuffer info; also writes
             DIR/want-bottom.png, the bottom screen at the end of frame 3 as computed here (each
             pixel centre inside or outside, the colours interpolated), for `pica-replay replay
             DIR 3 DIR/top.png DIR/bottom.png`. The memory line is not computed: GL's
             interpolation is compared through the PNG, with a tolerance
  equation   the same as fragment with six draws whose blends use the equations Subtract,
             Reverse subtract, Minimum and Maximum, RGB and alpha apart, and a last draw that
             shows the alpha they left in its colour
  mask       the same as fragment with three draws of one triangle in one constant colour that
             differ only in the colour write mask (all written, red off, green off)
  repeats    the same as fragment with five draws that differ only in two vertex uniforms: one
             triangle of the same vertices and indices, its position moved by c20 and its colour
             c21 (the vertex program ADD o0, c20, v0; MOV o1, c21), blended over each other in
             order; the golden is fragment's, from the moved triangles
  textured   the same as end, and frames 2 and 3 draw textured quads into the bottom screen's
             buffer: RGBA4, RGB565, ETC1, ETC1A4, IA8 (its alpha shown) and I8 textures in VRAM
             and the linear heap, unit 0 and unit 2, nearest filters, clamp to edge, mirrored and
             repeat wraps, mipmap level 1 of a minified quad; frame 3 then overwrites one texture
             with a MEMORY record and one with a DisplayTransfer and draws both again; also writes
             DIR/want-bottom.png as computed here (texels decoded here, t = 0 the last row in
             memory), compared like triangle's
  border     the same as end, and frame 2 draws an 8x8 RGBA8 texture over the top screen's
             240x400 buffer with texture coordinates -0.5 to 1.5 on both axes: clamp to border
             on S, clamp to edge on T, nearest filters and a non-zero border colour (0x081);
             frame 3 transfers the top screen to the linear heap. DIR/want-top.png is computed
             by this file's own sampler (border outside [0, 1) on S, edge texel on T)
  wrap4      the same as border with S wrap 4: the draw stops at TEXUNIT0_PARAM (0x083) in
             frame 2
  fragment   the same as triangle, with seven overlapping triangles in constant colours that
             exercise the fragment operations: the depth test and write, blending with the blend
             factors and BLEND_COLOR, the alpha test keeping and discarding a triangle, the colour
             write mask; DIR/want-bottom.png as computed here
  combiner   the same as end, and frame 2 draws three 16x16 textured quads into the bottom
             screen's buffer with source 15 (Previous) in stage 0: alpha Replace of Previous
             with texture 0 on (its alpha), both halves Previous with unit 0 off (0, 0, 0, 0),
             and RGB Modulate of Previous and the constant; DIR/want-bottom.png as computed
             here by its own combiner, compared at tolerance 0
  w-buffer   the same as end, and frame 2 draws two overlapping triangles into the top screen's
             buffer in W-buffer mode (DEPTHMAP_MODE 0), their order under W different from Z;
             frame 3 transfers both screens and loads the framebuffer info; also writes
             DIR/want-top.png, the top screen as computed here with W-buffer depth, for
             `pica-replay replay DIR 3 DIR/top.png DIR/bottom.png`
  depthmap-mode
             the same as draw, with DEPTHMAP_MODE 2: the draw stops at DEPTHMAP_MODE, by name
  fog        the same as triangle, with two quads in a combiner constant through fog mode 5: the
             top half of the bottom buffer without, the bottom half with Z flip, each with its
             depth running from 0 to 1 across the buffer's first axis, and a fog table of our own
             sent in frame 2's list; DIR/want-bottom.png as computed here (the table read at each
             pixel centre's depth)
  w-buffer-fog
             the same as fog in W-buffer mode (DEPTHMAP_MODE 0), with the depth map's scale -1
             and offset 0.25 and vertex w 2 (clip x and y doubled): the W depth scale * z +
             offset * w runs 0 to 1 across the buffer where the Z depth scale * z / w + offset
             runs 0 to 0.5; DIR/want-bottom.png as computed here (the table read at each pixel
             centre's clamped W depth, with Z flip on the second half)
  overlaps   frame 2 draws into ten pairs in five disjoint regions, one each for the five kinds
             of overlap (resized, colour-same, depth-same, crossed, partial), with no writes
             marked changed: pica-replay frames counts a drop for resized, crossed and partial
             once; colour-same and depth-same name a held buffer again and drop nothing
  cull       the same as triangle with FACECULLING_CONFIG 1, "Front Face (Counter Clockwise)"
             (3dbrew), and the second triangle's indices in the other order: the first runs
             counter-clockwise in the window's axes (x right, y up the rows) and is culled, the
             second runs clockwise and is drawn; DIR/want-bottom.png as computed here
  orient     the same as end, and frame 2 draws an "L" and a textured quad into the bottom screen's
             buffer, frame 3 transfers it: every texel of the 16x16 RGB565 texture differs, the L
             has no symmetry. Also writes DIR/want-bottom.png, painted directly in the screen's
             axes (orient_golden), and prints the memory line from this file's own rasterizer
             (orient_rasterize), so that the image and the bytes of the render target each pin
             the chain from the vertices to the screen
  memfill    the same as end, and frame 1 sends two MemoryFills (GSP Shared Memory, "MemoryFill"),
             each followed by the MEMORY records of the bytes the guest filled: one into VRAM with
             buffer 1 skipped (start 0), one with both buffers, in the linear heap and in VRAM
  memfill-missing  the same with the first fill's record left out: a named FAIL
  transfer   the same, and frame 1 sends a DisplayTransfer of a kind not implemented (flipped)
  rgba4      the same as end, and frame 1 sends a 128x128 tiled RGBA4 to linear RGBA4
             DisplayTransfer (flags 0x4400) from VRAM into the linear heap; the memory line is
             computed here by moving each 16-bit pixel's two bytes from its tile to its row
  rgba8x2    the same as end, and frame 1 sends a 256x512 tiled RGBA8 to tiled RGBA8
             DisplayTransfer with the 2x2 downscale (flags 0x02000020) in VRAM, its output at
             0x1F5E0000 (the halved 128x256 image ends at VRAM's end); the memory line is
             computed here as the mean of each four input pixels, rounded down, at
             tiled_index(x, y, 128)
  screens    the same, and frame 1 sends three kinds of DisplayTransfer (2x1 downscale, crop,
             plain) from tiled buffers we filled, with framebuffer info for both screens; also
             writes DIR/want-top.png and DIR/want-bottom.png, the screens at the end of frame 1,
             for `pica-replay replay DIR 1 DIR/top.png DIR/bottom.png`
  crop-height
             the same as end, and frame 1 sends a 240x400 to 240x320 tiled RGBA8 to linear RGB8
             DisplayTransfer with crop (flags 0x1004) into the bottom screen's framebuffer: the
             output is the input's first 320 lines; also writes DIR/want-bottom.png, the bottom
             screen at the end of frame 1, for `pica-replay replay DIR 1 DIR/top.png
             DIR/bottom.png`
  fbinfo     the same as screens, with a top-screen format that is not implemented
  fbload     the same as screens, but every FBINFO has both flags clear (no screen is loaded
             there) and GSP's load at the VBlank pair, an FBLOAD with both flags set, comes
             before the frame's closing FBINFO: the same screens, the same want-*.png
  screens-ab the top screen is in AB (3D) mode with DMA size 3 (format 0x321), its left and
             right framebuffers are distinct and in VRAM, and the right one is filled with other
             pixels; the bottom screen has DMA size 3 (format 0x301) and its framebuffer is in
             VRAM. Also writes DIR/want-top.png (the left framebuffer) and DIR/want-bottom.png,
             both at the end of frame 1
  fbinfo-dma3-linear
             the same as screens-ab, with the top framebuffer in the linear heap: DMA size 3
             stops there by name
  fbinfo-ab-bottom
             the same as screens-ab, with the bottom screen in AB (format 0x121): AB on the
             bottom screen stops by name
  texcopy    the same as end, and frame 1 sends two TextureCopy commands, each followed by the
             framebuffer info GSP loads: linear heap to VRAM with gaps (input lines of 0x50 bytes,
             gap 0x10, so the last line is cut; output lines of 0x40, gap 0x20, over bytes that
             the gaps must keep), then contiguous from VRAM back to the linear heap; the memory
             line from this file's own byte-by-byte copy (texture_copy)
  texcopy-flags
             the same, the first copy without flag bit 3 (a DisplayTransfer to the engine)
  texcopy-fbinfo
             the same, the framebuffer info after the first copy with a top-screen format that
             is not implemented: it is loaded, as after a DisplayTransfer
  texcopy-overlap
             the same as end, and frame 1 sends a TextureCopy whose output shares bytes with its
             input: it stops by name
  texcopy-alpha
             the same as triangle with lighting off and the first triangle's alpha from the
             fragment primary colour, and frame 3 TextureCopies the drawn buffer: a read of a
             colour buffer whose alpha was left unknown stops by name
  texcopy-into-drawn
             the same as after-read, and frame 3 TextureCopies into the buffer drawn into after
             its FLUSH: a write over draws not flushed stops by name
  textured-texcopy
             the same as textured, with frame 3's texture overwritten by a TextureCopy with gaps
             instead of a DisplayTransfer: the texture cache drops it as well
  outside    the same, and frame 1 flushes memory outside VRAM and the linear heap
  after-invalidate, after-read
             the same as triangle with a FLUSH after the first triangle: the second is drawn
             after a FLUSH, and the list ends with an INVALIDATE instead of its FLUSH, or with
             neither, so that frame 3's DisplayTransfer reads the buffer; each stops by name, and
             nothing reaches the render target's memory
  bad-header, bad-offset, bad-type, cut, bad-list, missing
             malformed recordings, each refused with the named FAIL line printed
"""
import math
import os
import struct
import sys
import zlib

GX, LIST, MEMORY, FBINFO, FBLOAD = 1, 2, 3, 4, 5
# VRAM at 0x1F000000, 0x600000 bytes (3dbrew "Memory layout"); this title's linear heap at
# 0x30000000, 0x08000000 bytes (docs/titles/msr.md section 4).
VRAM, VRAM_SIZE = 0x1F000000, 0x600000
LINEAR, LINEAR_SIZE = 0x30000000, 0x08000000
FIN = (0x12345678, 0x000F0010)  # GPUREG_FINALIZE, mask 0xF


def words(*w):
    return struct.pack('<%dI' % len(w), *w)


def counter(n, seed):
    return bytes((i * 13 + seed) & 0xFF for i in range(n))


def gx(*w):
    return (GX, words(*(list(w) + [0] * (8 - len(w)))))


def record(kind, body):
    return struct.pack('<II', kind, 8 + len(body)) + body


def ranged(kind, addr, data):
    pad = (4 - len(data) % 4) % 4
    return (kind, struct.pack('<II', addr, len(data)) + data + bytes(pad))


TOP_IN, BOTTOM_IN = VRAM + 0x10000, VRAM + 0x100000
TOP_OUT, CROP_OUT, BOTTOM_OUT = LINEAR + 0x100000, LINEAR + 0x200000, LINEAR + 0x300000
TOP_AB_LEFT, TOP_AB_RIGHT, BOTTOM_AB = VRAM + 0x200000, VRAM + 0x300000, VRAM + 0x400000


def tiled_index(x, y, w):
    """8x8 tiles along the first axis, x and y bits interleaved inside a tile, x first (gbatek
    "3DS Video Texture Swizzling"); written here apart from runtime/pica."""
    m = 0
    for bit in range(3):
        m |= ((x >> bit) & 1) << (2 * bit) | ((y >> bit) & 1) << (2 * bit + 1)
    return ((y // 8) * (w // 8) + x // 8) * 64 + m


def tiled(w, h, pixel):
    """A tiled RGBA8 buffer: pixel(x, y) gives R, G, B, stored as the bytes A, B, G, R."""
    out = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            r, g, b = pixel(x, y)
            i = 4 * tiled_index(x, y, w)
            out[i:i + 4] = bytes((0x77, b, g, r))
    return bytes(out)


def tiled_rgba4(w, h):
    """A tiled RGBA4 buffer: pixel (x, y) is the 16-bit value x << 8 | y, little-endian."""
    out = bytearray(w * h * 2)
    for y in range(h):
        for x in range(w):
            i = 2 * tiled_index(x, y, w)
            out[i:i + 2] = struct.pack('<H', x << 8 | y)
    return bytes(out)


def tiled_rgba8(w, h, pixel):
    """A tiled RGBA8 buffer: pixel (x, y) gives R, G, B, A, stored as the bytes A, B, G, R."""
    out = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            r, g, b, a = pixel(x, y)
            i = 4 * tiled_index(x, y, w)
            out[i:i + 4] = bytes((a, b, g, r))
    return bytes(out)


def screens_frame(kind):
    """Frame 1 of 'screens' and 'fbinfo'. In each pair of top pixels along the first axis every
    channel has two values of the same parity, so that the downscale's mean needs no rounding."""
    top = tiled(480, 400, lambda x, y: ((x - (x & 1) + 2 * (x & 1)) & 0xFF, (3 * y) & 0xFF,
                                        (4 * x + y) & 0xFF))
    bottom = tiled(240, 320, lambda x, y: (x & 0xFF, y & 0xFF, (x ^ y) & 0xFF))
    top_format = 0x122 if kind == 'fbinfo' else 0x121
    info = words(0x100, 0, TOP_OUT, TOP_OUT, 0x2D0, top_format, 0, 0, *[0] * 8,
                 0x100, 0, BOTTOM_OUT, 0, 0x2D0, 0x101, 0, 0, *[0] * 8)
    # 'fbload': the headers' flag bytes (byte 1) clear in every FBINFO; the FBLOAD has them set.
    shown = info if kind != 'fbload' else info[:1] + b'\0' + info[2:0x41] + b'\0' + info[0x42:]
    load = [(FBLOAD, info)] if kind == 'fbload' else []
    return [ranged(MEMORY, TOP_IN, top), ranged(MEMORY, BOTTOM_IN, bottom),
            gx(0x01000103, TOP_IN, TOP_OUT, 400 << 16 | 480, 400 << 16 | 480, 0x01001000),
            (FBINFO, shown),
            gx(0x01000103, TOP_IN, CROP_OUT, 400 << 16 | 480, 400 << 16 | 240, 0x1004),
            (FBINFO, shown),
            gx(0x01000103, BOTTOM_IN, BOTTOM_OUT, 320 << 16 | 240, 320 << 16 | 240, 0x1000),
            (FBINFO, shown)] + load + [(FBINFO, shown)]


def crop_height_frame():
    """Frame 1 of 'crop-height': a 240x400 tiled RGBA8 buffer transferred plain to the top
    screen's 240x400 RGB8 framebuffer and with crop bit 2 to the bottom screen's 240x320
    framebuffer (flags 0x1004), whose height is below the input's."""
    src = tiled(240, 400, lambda x, y: (x & 0xFF, y & 0xFF, (x ^ y) & 0xFF))
    info = words(0x100, 0, TOP_OUT, TOP_OUT, 0x2D0, 0x121, 0, 0, *[0] * 8,
                 0x100, 0, BOTTOM_OUT, 0, 0x2D0, 0x101, 0, 0, *[0] * 8)
    return [ranged(MEMORY, TOP_IN, src),
            gx(0x01000103, TOP_IN, TOP_OUT, 400 << 16 | 240, 400 << 16 | 240, 0x1000),
            (FBINFO, info),
            gx(0x01000103, TOP_IN, BOTTOM_OUT, 400 << 16 | 240, 320 << 16 | 240, 0x1004),
            (FBINFO, info)]


def screens_ab_frame(kind):
    """Frame 1 of 'screens-ab' and its two stop kinds. For 'screens-ab' the top screen is in AB
    with distinct left and right framebuffers and DMA size 3 in VRAM, and the bottom screen has
    DMA size 3 in VRAM. 'fbinfo-dma3-linear' puts the top framebuffer in the linear heap;
    'fbinfo-ab-bottom' puts the bottom screen in AB."""
    top = tiled(480, 400, lambda x, y: ((x - (x & 1) + 2 * (x & 1)) & 0xFF, (3 * y) & 0xFF,
                                        (4 * x + y) & 0xFF))
    bottom = tiled(240, 320, lambda x, y: (x & 0xFF, y & 0xFF, (x ^ y) & 0xFF))
    linear = kind == 'fbinfo-dma3-linear'
    top_left = TOP_OUT if linear else TOP_AB_LEFT
    top_right = top_left if linear else TOP_AB_RIGHT
    bottom_format = 0x121 if kind == 'fbinfo-ab-bottom' else 0x301
    info = words(0x100, 0, top_left, top_right, 0x2D0, 0x321, 0, 0, *[0] * 8,
                 0x100, 0, BOTTOM_AB, 0, 0x2D0, bottom_format, 0, 0, *[0] * 8)
    right = [] if linear else [ranged(MEMORY, TOP_AB_RIGHT, counter(0x46500, 23))]
    return [ranged(MEMORY, TOP_IN, top), ranged(MEMORY, BOTTOM_IN, bottom)] + right + [
            gx(0x01000103, TOP_IN, top_left, 400 << 16 | 480, 400 << 16 | 480, 0x01001000),
            (FBINFO, info),
            gx(0x01000103, BOTTOM_IN, BOTTOM_AB, 320 << 16 | 240, 320 << 16 | 240, 0x1000),
            (FBINFO, info), (FBINFO, info)]


TC_SRC, TC_DST, TC_BACK = LINEAR + 0x400000, VRAM + 0x200000, LINEAR + 0x500000


def texcopy_frame(kind):
    """Frame 1 of 'texcopy' and 'texcopy-flags' (GSP Shared Memory, "TextureCopy": word 3 the
    size, 4 and 5 "Line width | (gap << 16)" in 16-byte units, 6 the flags)."""
    info = words(0x100, 0, TOP_OUT, TOP_OUT, 0x2D0, 0x121, 0, 0, *[0] * 8,
                 0x100, 0, BOTTOM_OUT, 0, 0x2D0, 0x101, 0, 0, *[0] * 8)
    flags = 0x4 if kind == 'texcopy-flags' else 0xC
    # 'texcopy-fbinfo': the info loaded after the first copy has a top format not implemented.
    first = info if kind != 'texcopy-fbinfo' else info[:20] + words(0x122) + info[24:]
    return [ranged(MEMORY, TC_SRC, counter(0x500, 9)),
            ranged(MEMORY, TC_DST, counter(0x500, 10)),
            gx(0x01000104, TC_SRC, TC_DST, 0x300, 1 << 16 | 5, 2 << 16 | 4, flags), (FBINFO, first),
            gx(0x01000104, TC_DST + 0x10, TC_BACK, 0x40, 0, 0, 0x8), (FBINFO, info),
            (FBINFO, info)]


def copy_span(size, dim):
    """The bytes one side of a TextureCopy with gaps spans: lines of the width, the gap after each
    but the last ("Gaps do not count towards the total size")."""
    width, gap = (dim & 0xFFFF) * 16, (dim >> 16) * 16
    lines, rest = divmod(size, width)
    return lines * (width + gap) + rest if rest else lines * (width + gap) - gap


def texture_copy(mem, w):
    """A TextureCopy one byte at a time: byte k is read at the source plus (k // iw) * (iw + ig)
    + k % iw and written likewise with the output's width and gap (gaps only with flag bit 2)."""
    size, flags = w[3], w[6]
    gaps = flags & 4
    iw, ig = (w[4] & 0xFFFF) * 16, (w[4] >> 16) * 16
    ow, og = (w[5] & 0xFFFF) * 16, (w[5] >> 16) * 16
    (src, s), (dst, d) = mem(w[1]), mem(w[2])
    for k in range(size):
        i = s + ((k // iw) * (iw + ig) + k % iw if gaps else k)
        o = d + ((k // ow) * (ow + og) + k % ow if gaps else k)
        dst[o] = src[i]


# The draw of 'draw', as (register, value) writes with mask 0xF: a 16x16 RGBA8 and
# D24S8 framebuffer at physical 0x18001000 and 0x18002000; a triangle list (PRIMITIVE_CONFIG
# 0x306, GEOSTAGE bit 8) of 3 16-bit indices at physical 0x20000400 (the linear heap's 0x400:
# base 0x18000000 plus 0x08000400); attribute 0 float x3 and 1 unsigned byte x4 in buffer 0 at
# 0x18003000 (stride 16), attribute 2 fixed (1.0, -2.0, 0.5, 0.0 in float24, three DATA words);
# v0-v2 in order; no culling; a 16x16 viewport; the depth map scale -1; DEPTH_COLOR_MASK 0x1F41;
# the vertex program MOV o0, v0; MOV o1, v1; END (operand descriptor 0: mask xyzw, selector
# .xyzw), entry 0, o0 the position and o1 the colour;
# FLUSH and INVALIDATE, RESTART_PRIMITIVE, then DRAWELEMENTS, VTX_FUNC and FLUSH.
DRAW = [(0x117, 0x2), (0x116, 0x3), (0x11B, 0), (0x11E, 0x0100F010), (0x06E, 0x0100F010),
        (0x11D, 0x18001000 >> 3), (0x11C, 0x18002000 >> 3), (0x112, 0xF), (0x113, 0xF),
        (0x114, 0x2), (0x115, 0x2), (0x25E, 0x306), (0x229, 0x100), (0x253, 0x100),
        (0x227, 0x88000400), (0x228, 3), (0x200, 0x18000000 >> 3), (0x201, 0xDB),
        (0x202, 0x20040000), (0x242, 2), (0x2B9, 0xA0000002), (0x203, 0x3000), (0x204, 0x10),
        (0x205, 0x20100000), (0x2BB, 0x210), (0x232, 2), (0x233, 0x3E), (0x234, 0xC000),
        (0x235, 0x3F0000), (0x041, 0x420000), (0x043, 0x420000), (0x04C, 1), (0x04D, 0xBF0000),
        (0x06D, 1), (0x107, 0x1F41), (0x2CB, 0), (0x2CC, 0x4C000000), (0x2CC, 0x4C201000),
        (0x2CC, 0x88000000), (0x2D5, 0), (0x2D6, 0x36F), (0x2BA, 0x7FFF0000), (0x2B0, 0x7FFF0000),
        (0x04F, 2), (0x050, 0x03020100), (0x051, 0x0B0A0908), (0x2BD, 3), (0x111, 1), (0x110, 1),
        (0x25F, 1), (0x22F, 1), (0x231, 1), (0x111, 1)]


def f24(v):
    """A float as float1.7.16 (pica.h f24: sign 23, exponent 16-22 biased by 63, mantissa 0-15)."""
    if v == 0:
        return 0
    s, v = (1 << 23 if v < 0 else 0), abs(v)
    e = 0
    while v >= 2 ** (e + 1):
        e += 1
    while v < 2 ** e:
        e -= 1
    m = round((v / 2 ** e - 1) * 65536)
    assert m < 65536 and (1 + m / 65536) * 2 ** e == v, v
    return s | (e + 63) << 16 | m


# The draws of 'triangle', into the bottom screen's 240x320 buffer at BOTTOM_IN (physical
# 0x18100000; depth at 0x18200000, neither tested nor written): two triangle lists of 3 16-bit
# indices each in the linear heap's 0x500 and 0x506; vertices in VRAM's 0x4000, float x4 position
# (v0) and float x4 colour (v1), stride 32; the vertex program MOV o0, v0; MOV o1, v1; END with
# o0 the position and o1 the colour; a 240x320 viewport; the colour operation a blend of One and
# Zero (the source unchanged), no alpha test, no fog; stages 1-5 passing the previous on. The
# first draw's stage 0 replaces with the primary colour, the second's with its constant.
# The vertices in window coordinates, on the 1/8 grid, and the colours of the first triangle's.
TRI_VERTICES = [(24.125, 16.125, 1, 0, 0), (204.125, 64.125, 0, 1, 0), (84.125, 296.125, 0, 0, 1),
                (132.125, 128.125, 1, 1, 1), (228.125, 208.125, 1, 1, 1), (144.125, 312.125, 1, 1, 1)]
TRI_CONSTANT = 0xFF2080E0  # R 0xE0, G 0x80, B 0x20, A 0xFF
TRI_SETUP = [(0x117, 0x2), (0x116, 0x3), (0x11B, 0), (0x11E, 0x0113F0F0), (0x06E, 0x0113F0F0),
             (0x11D, 0x18100000 >> 3), (0x11C, 0x18200000 >> 3), (0x112, 0xF), (0x113, 0xF),
             (0x114, 0), (0x115, 0), (0x25E, 0x306), (0x229, 0x100), (0x253, 0x100),
             (0x228, 3), (0x200, 0x18000000 >> 3), (0x201, 0xFF), (0x202, 0x10000000),
             (0x242, 1), (0x2B9, 0xA0000001), (0x203, 0x4000), (0x204, 0x10), (0x205, 0x20200000),
             (0x2BB, 0x10), (0x041, f24(120)), (0x043, f24(160)), (0x04C, 0), (0x06D, 1),
             (0x107, 0x0F00), (0x100, 0x00E40100), (0x101, 0x01010000), (0x2CB, 0),
             (0x2CC, 0x4C000000), (0x2CC, 0x4C201000), (0x2CC, 0x88000000), (0x2D5, 0),
             (0x2D6, 0x36F), (0x2BA, 0x7FFF0000), (0x2B0, 0x7FFF0000), (0x04F, 2),
             (0x050, 0x03020100), (0x051, 0x0B0A0908), (0x2BD, 3)] + \
            [(0x0C0 + 8 * i if i < 4 else 0x0F0 + 8 * (i - 4), 0x0FFF0FFF) for i in range(1, 6)] + \
            [(0x0C0, 0x0EE00EE0), (0x227, 0x88000500), (0x25F, 1), (0x22F, 1), (0x231, 1),
             (0x0C0, 0x0EEE0EEE), (0x0C3, TRI_CONSTANT), (0x227, 0x88000506), (0x25F, 1),
             (0x22F, 1), (0x231, 1), (0x111, 1)]


# 'cull': the indices of 'triangle' with the second triangle's order reversed (3, 5, 4).
CULL_ORDER = [0, 1, 2, 3, 5, 4]

# The pairs of 'overlaps', each (width, height, colour address, depth address) in VRAM, two per
# region: the second meets the first in one kind of overlap (resized, colour-same, depth-same,
# crossed, partial); in colour-same and depth-same it names a held buffer again, which stays.
OVERLAP_PAIRS = [
    (16, 16, 0x18010000, 0x18011000),
    (16, 8, 0x18010000, 0x18011000),    # resized
    (16, 16, 0x18020000, 0x18022000),
    (16, 16, 0x18020000, 0x18023000),   # colour-same
    (16, 16, 0x18030000, 0x18032000),
    (16, 16, 0x18033000, 0x18032000),   # depth-same
    (16, 16, 0x18040000, 0x18041000),
    (16, 8, 0x18042000, 0x18040200),    # crossed
    (16, 16, 0x18050000, 0x18051000),
    (16, 16, 0x18050200, 0x18052000),   # partial
]


def rasterize(vram, order=range(6), cull_ccw=False):
    """The two triangles of 'triangle' into the bottom buffer in vram, apart from runtime/pica:
    pixel (x, y) is covered when its centre (x + 0.5, y + 0.5) is inside. The vertices lie on the
    1/8 grid, which a rasterizer's subpixel grid (1/256 on llvmpipe) holds exactly, and no centre
    lies on an edge (checked here in eighths, as integers), so no rule for edges is needed.
    The colour is the vertices' interpolated linearly (w is 1), or the constant; stored A, B, G, R,
    window row y in the buffer's memory row 319 - y. The vertices are taken in `order`;
    with cull_ccw a triangle whose area is positive (counter-clockwise with x right and y up the
    window's rows) is not drawn: FACECULLING_CONFIG 1, the front face culled (3dbrew)."""
    const = [(TRI_CONSTANT >> s & 0xFF) / 255 for s in (0, 8, 16, 24)]
    for t in range(2):
        v = [(int(8 * x), int(8 * y), (r, g, b, 1.0))
             for x, y, r, g, b in (TRI_VERTICES[i] for i in order[3 * t:3 * t + 3])]
        area = (v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) - (v[2][0] - v[0][0]) * (v[1][1] - v[0][1])
        if cull_ccw and area > 0:
            continue
        for y in range(320):
            for x in range(240):
                px, py = 8 * x + 4, 8 * y + 4
                w = []
                for i in range(3):
                    a, b = v[(i + 1) % 3], v[(i + 2) % 3]
                    e = (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0])
                    assert e != 0, (t, x, y)
                    w.append(e / area)
                if min(w) < 0:
                    continue
                c = const if t == 1 else [sum(w[i] * v[i][2][k] for i in range(3)) for k in range(4)]
                o = BOTTOM_IN - VRAM + 4 * tiled_index(x, 319 - y, 240)
                vram[o:o + 4] = bytes(min(255, int(c[k] * 255 + 0.5)) for k in (3, 2, 1, 0))


# 'w-buffer': the two triangles of 'triangle' in the top screen's 240x400 buffer at TOP_IN
# (physical 0x18010000; depth D24S8 at 0x18200000, initially zero), with DEPTHMAP_TRANSFORM_ENABLE
# 1, SCALE -1, OFFSET 0.25 and DEPTHMAP_MODE 0 (W-buffer). Triangle 0 has clip-space w 1, triangle
# 1 w 2 with its clip x and y doubled, so both cover the same window positions. Both have z -0.25:
# under Z depth = scale * z / w + offset is 0.5 for triangle 0 and 0.375 for triangle 1; under W
# depth = (scale * z / w + offset) * w = scale * z + offset * w is 0.5 and 0.75. Under depth test
# Greater with write, triangle 1 (drawn second) fails only under Z. Triangle 0 shows the vertex
# colours, triangle 1 TRI_CONSTANT.
WBUF_Z, WBUF_OFFSET, WBUF_SCALE = -0.25, 0.25, -1.0


def wbuffer_setup():
    """TRI_SETUP changed to the top screen's 240x400 buffer, W-buffer mode, transform enabled with
    scale -1 and offset 0.25, and depth test Greater with write."""
    out = []
    for reg, value in TRI_SETUP:
        if reg == 0x11D:
            value = physical(TOP_IN) >> 3
        elif reg in (0x11E, 0x06E):
            value = 1 << 24 | 399 << 12 | 240
        elif reg == 0x043:
            value = f24(200)
        elif reg == 0x04C:
            value = 1
        elif reg == 0x06D:
            value = 0
        elif reg == 0x107:
            value = 0x1F61
        elif reg == 0x114 or reg == 0x115:
            value = 2
        out.append((reg, value))
        if reg == 0x04C:
            out += [(0x04D, f24(WBUF_SCALE)), (0x04E, f24(WBUF_OFFSET))]
    return out


def wbuffer_rasterize(vram):
    """The two triangles of 'w-buffer' into TOP_IN in `vram`, apart from runtime/pica: per pixel
    centre inside a triangle (as rasterize()), depth under W = scale * z + offset * w (constant
    per triangle: z and w are the same at all three vertices), depth test Greater against 0 and
    write, and the colour (triangle 0's vertices interpolated linearly, w 1; triangle 1 the
    constant). Window row y is memory row 399 - y."""
    const = [(TRI_CONSTANT >> s & 0xFF) / 255 for s in (0, 8, 16, 24)]
    depth = [[0.0] * 240 for _ in range(400)]
    for t in range(2):
        w = 1.0 if t == 0 else 2.0
        d = WBUF_SCALE * WBUF_Z + WBUF_OFFSET * w
        v = [(int(8 * x), int(8 * y), (r, g, b, 1.0))
             for x, y, r, g, b in TRI_VERTICES[3 * t:3 * t + 3]]
        area = (v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) - (v[2][0] - v[0][0]) * (v[1][1] - v[0][1])
        for y in range(400):
            for x in range(240):
                px, py = 8 * x + 4, 8 * y + 4
                bary = []
                for i in range(3):
                    a, b = v[(i + 1) % 3], v[(i + 2) % 3]
                    e = (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0])
                    assert e != 0, (t, x, y)
                    bary.append(e / area)
                if min(bary) < 0:
                    continue
                if not d > depth[y][x]:
                    continue
                depth[y][x] = d
                c = const if t == 1 else [sum(bary[i] * v[i][2][k] for i in range(3))
                                          for k in range(4)]
                o = TOP_IN - VRAM + 4 * tiled_index(x, 399 - y, 240)
                vram[o:o + 4] = bytes(min(255, int(c[k] * 255 + 0.5)) for k in (3, 2, 1, 0))


# The textures of 'textured', every texel made up here: (name, format, width,
# height, levels, address). Formats as GPUREG_TEXUNITi_TYPE numbers them (gbatek): 3 RGB565,
# 4 RGBA4, 5 IA8, 7 I8, 12 ETC1, 13 ETC1A4. Addresses as the recording names them (VRAM or the
# linear heap); the texture units get the physical ones.
TEXTURES = {
    'rgba4': (4, 32, 32, 1, VRAM + 0x20000),
    'rgb565': (3, 32, 32, 1, LINEAR + 0x10000),
    'etc1': (12, 32, 32, 1, VRAM + 0x21000),
    'etc1a4': (13, 16, 16, 1, LINEAR + 0x11000),
    'ia8': (5, 16, 16, 1, LINEAR + 0x12000),
    'i8': (7, 16, 16, 1, VRAM + 0x22000),
    'mip': (3, 16, 16, 2, VRAM + 0x23000),
    'target': (3, 32, 32, 1, LINEAR + 0x13000),  # a DisplayTransfer overwrites it in frame 3
}
ETC1_MOD = ((2, 8), (5, 17), (9, 29), (13, 42), (18, 60), (24, 80), (33, 106), (47, 183))


def ext(v, bits):
    """A channel of `bits` bits widened to 8 by replicating its top bits."""
    return (v << (8 - bits) | v >> (2 * bits - 8)) & 0xFF if bits < 8 else v


def texel_bytes(fmt, w, h, seed):
    """Made-up texture bytes: a word per texel from the texel's own position (tiled order does
    not matter for made-up data), ETC1 blocks in individual mode (always defined)."""
    if fmt in (12, 13):
        out = bytearray()
        for b in range(w * h // 16):
            k = b * 7 + seed
            word = ((k & 15) << 60 | (k * 3 & 15) << 56 | (k * 5 & 15) << 52 | (k * 9 & 15) << 48 |
                    (k * 11 & 15) << 44 | (k * 13 & 15) << 40 | (k & 7) << 37 | (k >> 1 & 7) << 34 |
                    (k & 1) << 32 | (k * 0x9E3779B1 + seed) & 0xFFFFFFFF)
            if fmt == 13:
                out += struct.pack('<Q', (k * 0x0123456789ABCDEF + seed) & 0xFFFFFFFFFFFFFFFF)
            out += struct.pack('<Q', word)
        return bytes(out)
    size = {3: 2, 4: 2, 5: 2, 7: 1}[fmt]
    return bytes((i * 37 + seed * 11 + (i >> 5) * 3) & 0xFF for i in range(w * h * size))


def texel(data, fmt, w, x, y):
    """Texel (x, y) of `data` (y the row in memory) as R, G, B, A, decoded here apart from
    runtime/pica: gbatek's formats and tiles, the Khronos ETC1 block."""
    if fmt in (12, 13):
        bsize = 8 if fmt == 12 else 16
        tile = (y // 8) * (w // 8) + x // 8
        blk = tile * 4 + ((y % 8) // 4) * 2 + (x % 8) // 4
        p = blk * bsize
        alpha = struct.unpack_from('<Q', data, p)[0] if fmt == 13 else None
        word = struct.unpack_from('<Q', data, p + (8 if fmt == 13 else 0))[0]
        px, py = x % 4, y % 4
        i = px * 4 + py
        sub = (py if word >> 32 & 1 else px) >= 2
        base = [ext(word >> (60 - 8 * c - 4 * sub) & 15, 4) for c in range(3)]
        cw = word >> (34 if sub else 37) & 7
        m = ETC1_MOD[cw][word >> i & 1] * (-1 if word >> (16 + i) & 1 else 1)
        a = ext(alpha >> (4 * i) & 15, 4) if alpha is not None else 255
        return tuple(min(255, max(0, c + m)) for c in base) + (a,)
    i = tiled_index(x, y, w)
    if fmt == 7:
        return (data[i], data[i], data[i], 255)
    v = struct.unpack_from('<H', data, 2 * i)[0]
    if fmt == 3:
        return (ext(v >> 11, 5), ext(v >> 5 & 63, 6), ext(v & 31, 5), 255)
    if fmt == 4:
        return (ext(v >> 12, 4), ext(v >> 8 & 15, 4), ext(v >> 4 & 15, 4), ext(v & 15, 4))
    return (v >> 8, v >> 8, v >> 8, v & 0xFF)  # IA8: intensity in bits 8-15, alpha 0-7


def wrap(f, mode):
    """GL's wrap of a coordinate in texels' units of [0, 1): 0 clamp to edge, 2 repeat,
    3 mirrored repeat."""
    if mode == 2:
        return f - math.floor(f)
    if mode == 3:
        n = math.floor(f)
        return f - n if n % 2 == 0 else 1 - (f - n)
    return min(max(f, 0.0), 0.999999)


# The quads: (frame, texture, unit, x, y, width, height, (u0, v0, u1, v1), wrap S, wrap T,
# show alpha). Window coordinates of the bottom buffer; texcoords at the quad's corners, v0 at
# row y. Every pixel centre samples a texel centre (nearest filters), so the image is exact.
QUADS = [
    (2, 'rgba4', 0, 8, 8, 32, 32, (0, 0, 1, 1), 0, 0, False),
    (2, 'rgb565', 0, 48, 8, 32, 32, (0, 0, 1, 1), 0, 0, False),
    (2, 'etc1', 0, 88, 8, 32, 32, (0, 0, 1, 1), 0, 0, False),
    (2, 'target', 0, 128, 8, 32, 32, (0, 0, 1, 1), 0, 0, False),
    (2, 'etc1a4', 0, 168, 8, 16, 16, (0, 0, 1, 1), 0, 0, False),
    (2, 'ia8', 0, 192, 8, 16, 16, (0, 0, 1, 1), 0, 0, True),
    (2, 'i8', 2, 216, 8, 16, 16, (0, 0, 1, 1), 0, 0, False),
    (2, 'rgb565', 0, 8, 48, 64, 32, (-1, 0, 1, 1), 3, 0, False),      # mirrored S
    (2, 'etc1', 0, 80, 48, 48, 32, (-0.5, 0, 1, 1), 0, 0, False),     # clamp to edge S
    (2, 'rgba4', 0, 136, 48, 32, 64, (0, -1, 1, 1), 0, 2, False),     # repeat T
    (2, 'mip', 0, 176, 48, 8, 8, (0, 0, 1, 1), 0, 0, False),          # level 1, minified
    (3, 'rgb565', 0, 8, 128, 32, 32, (0, 0, 1, 1), 0, 0, False),      # after a MEMORY record
    (3, 'target', 0, 48, 128, 32, 32, (0, 0, 1, 1), 0, 0, False),     # after a DisplayTransfer
]
TEX_BASE = [(0x117, 0x2), (0x116, 0x3), (0x11B, 0), (0x11E, 0x0113F0F0), (0x06E, 0x0113F0F0),
            (0x11D, 0x18100000 >> 3), (0x11C, 0x18200000 >> 3), (0x112, 0xF), (0x113, 0xF),
            (0x114, 0), (0x115, 0), (0x25E, 0x306), (0x229, 0x100), (0x253, 0x100),
            (0x228, 6), (0x200, 0x18000000 >> 3), (0x201, 0xFF), (0x202, 0x10000000),
            (0x242, 1), (0x2B9, 0xA0000001), (0x203, 0x4000), (0x204, 0x10), (0x205, 0x20200000),
            (0x2BB, 0x10), (0x041, f24(120)), (0x043, f24(160)), (0x04C, 0), (0x06D, 1),
            (0x107, 0x0F00), (0x100, 0x00E40100), (0x101, 0x01010000), (0x2CB, 0),
            (0x2CC, 0x4C000000), (0x2CC, 0x4C201000), (0x2CC, 0x88000000), (0x2D5, 0),
            (0x2D6, 0x36F), (0x2BA, 0x7FFF0000), (0x2B0, 0x7FFF0000), (0x04F, 2),
            (0x050, 0x03020100), (0x051, 0x17160D0C), (0x2BD, 3), (0x064, 1)] + \
           [(0x0C0 + 8 * i if i < 4 else 0x0F0 + 8 * (i - 4), 0x0FFF0FFF) for i in range(1, 6)]


def physical(addr):
    if VRAM <= addr < VRAM + VRAM_SIZE:
        return addr - VRAM + 0x18000000
    return addr - LINEAR + 0x20000000


def tex_list(frame):
    """The command list of `frame`: the base setup (frame 2), then per quad its texture unit,
    combiner stage 0 and draw; FLUSH at the end."""
    regs = TEX_BASE[:] if frame == 2 else []
    for q, (f, name, unit, x, y, w, h, uv, ws, wt, alpha) in enumerate(QUADS):
        if f != frame:
            continue
        fmt, tw, th, levels, addr = TEXTURES[name]
        base = (0x082, 0x083, 0x084, 0x085, 0x08E) if unit == 0 else (0x09A, 0x09B, 0x09C, 0x09D, 0x09E)
        regs += [(0x080, 0x00011000 | 1 << unit), (base[0], tw << 16 | th),
                 (base[1], ws << 12 | wt << 8 | (0x20 if fmt == 12 else 0)),
                 (base[2], (levels - 1) << 16), (base[3], physical(addr) >> 3), (base[4], fmt),
                 (0x0C0, 0x00030003 if unit == 0 else 0x00050005), (0x0C1, 2 if alpha else 0),
                 (0x0C2, 0), (0x227, 0x80000000 | (0x08000500 + 12 * q)), (0x25F, 1), (0x22F, 1),
                 (0x231, 1)]
    regs += [(0x111, 1)]
    return words(*[w for reg, value in regs for w in (value, 0x000F0000 | reg)], *FIN)


def tex_vertices():
    """Four vertices per quad, float x4 position and float x4 (u, v, u, v), and six indices."""
    verts, idx = b'', b''
    for q, (f, name, unit, x, y, w, h, uv, ws, wt, alpha) in enumerate(QUADS):
        u0, v0, u1, v1 = uv
        for cx, cy, u, v in ((x, y, u0, v0), (x + w, y, u1, v0), (x, y + h, u0, v1),
                             (x + w, y + h, u1, v1)):
            verts += struct.pack('<8f', cx / 120 - 1, cy / 160 - 1, -0.5, 1, u, v, u, v)
        idx += struct.pack('<6H', 4 * q, 4 * q + 1, 4 * q + 2, 4 * q + 1, 4 * q + 3, 4 * q + 2)
    return verts, idx


def tex_rasterize(vram, mem, frame):
    """The quads of `frame` into the bottom buffer, apart from runtime/pica: pixel (i, j) of a
    quad samples at its centre, nearest, the texel row counted from t = 0 at the last row in
    memory; level 1 of 'mip' (its 8x8 quad is minified 2:1); window row y in the buffer's memory
    row 319 - y."""
    for f, name, unit, x, y, w, h, uv, ws, wt, alpha in QUADS:
        if f != frame:
            continue
        fmt, tw, th, levels, addr = TEXTURES[name]
        buf, at = mem(addr)
        if levels == 2:  # level 1 follows level 0
            at += tw * th * 2
            tw, th = tw // 2, th // 2
        data = bytes(buf[at:at + tw * th * 4])
        u0, v0, u1, v1 = uv
        for j in range(h):
            for i in range(w):
                s = wrap(u0 + (i + 0.5) / w * (u1 - u0), ws)
                t = wrap(v0 + (j + 0.5) / h * (v1 - v0), wt)
                c = texel(data, fmt, tw, int(s * tw), th - 1 - int(t * th))
                if alpha:
                    c = (c[3], c[3], c[3], c[3])
                o = BOTTOM_IN - VRAM + 4 * tiled_index(x + i, 319 - (y + j), 240)
                vram[o:o + 4] = bytes((c[3], c[2], c[1], c[0]))


# The combiner recording: three 16x16 quads into the bottom screen's buffer exercising source
# 15 (Previous) in stage 0 (runtime/pica/combiner.cpp): alpha Replace of Previous with texture 0
# on (texture 0's alpha), both halves Previous with unit 0 off ((0, 0, 0, 0)), and RGB Modulate
# of Previous and the constant. The golden is this file's own combiner, combiner_run() below,
# with the stage registers each draw writes; compared with GL at tolerance 0.
COMB_TEX = VRAM + 0x24000


def comb_pixel(x, y):
    """Texel (x memory column, y memory row) of 'combiner': R x 16, G y 16,
    B 0x20 + 8x + 4y, A x * 17."""
    return (x * 16, y * 16, (0x20 + 8 * x + 4 * y) & 0xFF, x * 17)


def combiner_texture():
    return tiled_rgba8(16, 16, comb_pixel)


# (x, y, stage 0 (SOURCE, OPERAND, COMBINER, COLOR, SCALE), unit 0 on, FRAGOP_ALPHA_TEST)
COMBINER_QUADS = [
    (16, 16, (0x0EEF0EEE, 0, 0, 0xFF8040E0, 0), True, 0x8061),
    (16, 64, (0x0FFF0FFF, 0, 0, 0, 0), False, 0x0021),
    (16, 112, (0x0EEE0EEF, 0, 1, 0xFF404040, 0), True, 0),
]
COMB_PASS = (0x0FFF0FFF, 0, 0, 0, 0)


def combiner_operand(op, alpha):
    """(components, one minus) of a combiner operand: RGB 0 source colour, 1 one minus, 2/3
    source alpha, 4/5 red, 8/9 green, 12/13 blue; alpha 0/1 source alpha, 2/3 red, 4/5 green,
    6/7 blue (3dbrew GPU/Internal Registers, "RGB/Alpha operand values")."""
    if alpha:
        c = 3 if op < 2 else op // 2 - 1
        return [c, c, c], (op & 1) != 0
    if op < 2:
        return [0, 1, 2], op == 1
    c = 3 if op < 4 else op // 4 - 1
    return [c, c, c], (op & 1) != 0


def combiner_run(stages, primary, texel, off=0):
    """Six decoded stages (SOURCE, OPERAND, COMBINER, COLOR, SCALE each) on one fragment,
    apart from runtime/pica: source 15 in stage 0 is source 3 (texture 0), texture 0 off when
    its bit is in `off` reads (0, 0, 0, 0), combine modes Replace and Modulate, the operands,
    scales and the clamp; returns R, G, B, A in 0..1. Other modes/sources stop by name."""
    prev = [0.0, 0.0, 0.0, 0.0]
    for i, (src, op, comb, colour, scale) in enumerate(stages):
        const = [(colour >> (8 * k) & 0xFF) / 255.0 for k in range(4)]
        nxt = [0.0, 0.0, 0.0, 0.0]
        for h in range(2):
            mode = comb >> (16 * h) & 0xF
            if mode == 0:
                nargs = 1
            elif mode == 1:
                nargs = 2
            else:
                raise ValueError('combiner recording: combine mode %u not modelled' % mode)
            args = []
            for k in range(nargs):
                v = src >> (16 * h + 4 * k) & 0xF
                if i == 0 and v == 15:
                    v = 3
                if off >> v & 1:
                    raw = [0.0, 0.0, 0.0, 0.0]
                elif v == 0:
                    raw = primary
                elif 3 <= v <= 5:
                    raw = texel[v - 3]
                elif v == 14:
                    raw = const
                elif v == 15:
                    raw = prev
                else:
                    raise ValueError('combiner recording: source %u not modelled' % v)
                o = op >> (4 * k) & 0xF if h == 0 else op >> (12 + 4 * k) & 0x7
                comps, minus = combiner_operand(o, h == 1)
                args.append([1.0 - raw[comps[n]] if minus else raw[comps[n]] for n in range(3)])
            sc = 1 << (scale >> (16 * h) & 3)
            for n in range(3 if h == 0 else 1):
                r = args[0][n]
                if mode == 1:
                    r *= args[1][n]
                r = min(1.0, max(0.0, r * sc))
                nxt[n if h == 0 else 3] = r
        prev = nxt
    return prev


def combiner_self_check():
    """The three stage-0 Previous cases on combiner_run() against hand-worked values; raises if
    the file's own combiner differs."""
    tex = [[0.5, 0.25, 0.75, 0.4], [0.0] * 4, [0.0] * 4]
    # Alpha Replace of Previous with texture 0 on: texture 0's alpha, RGB constant.
    out = combiner_run([(0x0EEF0EEE, 0, 0, 0xFF8040E0, 0)] + [COMB_PASS] * 5,
                       [0.0] * 4, tex)
    assert out == [0xE0 / 255.0, 0x40 / 255.0, 0x80 / 255.0, 0.4]
    # One minus that alpha, operand applied as source 3.
    out = combiner_run([(0x0EEF0EEE, 0x1000, 0, 0xFF8040E0, 0)] + [COMB_PASS] * 5,
                       [0.0] * 4, tex)
    assert out == [0xE0 / 255.0, 0x40 / 255.0, 0x80 / 255.0, 1.0 - 0.4]
    # Both halves Previous with unit 0 off: (0, 0, 0, 0).
    out = combiner_run([(0x0FFF0FFF, 0, 0, 0, 0)] + [COMB_PASS] * 5,
                       [0.0] * 4, tex, 1 << 3)
    assert out == [0.0, 0.0, 0.0, 0.0]
    # RGB Modulate of Previous and the constant (0x80 each channel): texture 0 colour x constant.
    out = combiner_run([(0x0EEE0EEF, 0, 1, 0xFF808080, 0)] + [COMB_PASS] * 5,
                       [0.0] * 4, tex)
    want = [int(v * 255 + 0.5) for v in (0.5 * (0x80 / 255.0), 0.25 * (0x80 / 255.0),
                                         0.75 * (0x80 / 255.0), 1.0)]
    assert want == [64, 32, 96, 255], want
    assert [int(v * 255 + 0.5) for v in out] == want


def combiner_alpha_keeps(reg, alpha):
    if not (reg & 1):
        return True
    return compare(reg >> 4 & 7, int(alpha * 255.0 + 0.5), reg >> 8 & 0xFF)


def combiner_rasterize(vram):
    """The three quads of 'combiner' into the bottom buffer, apart from runtime/pica: each pixel
    centre inside the 16x16 quad samples texel (i, 15 - j) (nearest, t = 0 the last row in
    memory), runs combiner_run() on the draw's stages and the texture, applies its alpha test,
    and writes the result (RGBA8) to window row y in memory row 319 - y."""
    for x, y, stage0, unit0, alpha_test in COMBINER_QUADS:
        stages = [stage0] + [COMB_PASS] * 5
        off = 0 if unit0 else 1 << 3
        for j in range(16):
            for i in range(16):
                r, g, b, a = comb_pixel(i, 15 - j)
                tex = [[r / 255.0, g / 255.0, b / 255.0, a / 255.0], [0.0] * 4, [0.0] * 4]
                out = combiner_run(stages, [0.0] * 4, tex, off)
                if not combiner_alpha_keeps(alpha_test, out[3]):
                    continue
                o = BOTTOM_IN - VRAM + 4 * tiled_index(x + i, 319 - (y + j), 240)
                vram[o:o + 4] = bytes(min(255, max(0, int(v * 255.0 + 0.5))) for v in
                                      (out[3], out[2], out[1], out[0]))


def combiner_list():
    """The frame-2 list of 'combiner': TEX_BASE, then per quad its texture unit (unit 0 on or
    off), stage 0 registers, alpha test, index range and draw; FLUSH at the end."""
    regs = TEX_BASE[:]
    for q, (_, _, (src, op, comb, colour, scale), unit0, alpha_test) in enumerate(COMBINER_QUADS):
        regs += [(0x080, 0x00011001 if unit0 else 0), (0x082, 16 << 16 | 16), (0x083, 0),
                 (0x084, 0), (0x085, physical(COMB_TEX) >> 3), (0x08E, 0),
                 (0x0C0, src), (0x0C1, op), (0x0C2, comb), (0x0C3, colour), (0x0C4, scale),
                 (0x104, alpha_test),
                 (0x227, 0x80000000 | (0x08000500 + 12 * q)), (0x25F, 1), (0x22F, 1),
                 (0x231, 1)]
    regs += [(0x111, 1)]
    return words(*[w for reg, value in regs for w in (value, 0x000F0000 | reg)], *FIN)


def combiner_vertices():
    verts, idx = b'', b''
    for q, (x, y, _, _, _) in enumerate(COMBINER_QUADS):
        for cx, cy, u, v in ((x, y, 0, 0), (x + 16, y, 1, 0), (x, y + 16, 0, 1),
                             (x + 16, y + 16, 1, 1)):
            verts += struct.pack('<8f', cx / 120 - 1, cy / 160 - 1, -0.5, 1, u, v, u, v)
        idx += struct.pack('<6H', 4 * q, 4 * q + 1, 4 * q + 2, 4 * q + 1, 4 * q + 3, 4 * q + 2)
    return verts, idx


def combiner_frames():
    """Frames 2 and 3 of 'combiner'."""
    L, V = LINEAR, VRAM
    verts, idx = combiner_vertices()
    a = combiner_list()
    info = words(0x100, 0, TOP_OUT, TOP_OUT, 0x2D0, 0x121, 0, 0, *[0] * 8,
                 0x100, 0, BOTTOM_OUT, 0, 0x2D0, 0x101, 0, 0, *[0] * 8)
    f2 = [ranged(MEMORY, BOTTOM_IN, tiled(240, 320, lambda x, y: (0x10, 0x20, 0x30))),
          ranged(MEMORY, COMB_TEX, combiner_texture()),
          ranged(MEMORY, V + 0x4000, verts), ranged(MEMORY, L + 0x500, idx),
          gx(0x01000105, L + 0x600, len(a)), ranged(MEMORY, L + 0x600, a),
          gx(0x01000101, L + 0x600, len(a)), ranged(LIST, L + 0x600, a), (FBINFO, info)]
    f3 = [gx(0x01000103, BOTTOM_IN, BOTTOM_OUT, 320 << 16 | 240, 320 << 16 | 240, 0x1000),
          (FBINFO, info), (FBINFO, info)]
    return f2, f3


# The quads of 'orient', each given as the rectangle a viewer of the bottom screen sees
# (x, y from the top-left of its 320x240 image, width, height) and the texel it shows: None for the
# whole texture, upright (memory row 0 at the top) and unmirrored, else one texel (column, memory
# row) filling the rectangle. Together a thick "L" (a bar and a foot to its right) and the texture
# to the right of it: under any mirror, turn or transposition of the chain the image differs.
ORIENT_QUADS = [((40, 40, 16, 120), (15, 0)), ((40, 160, 80, 16), (0, 15)), ((200, 40, 64, 64), None)]
ORIENT_TEX = VRAM + 0x24000  # 16x16 RGB565


def orient_texel(c, r):
    """Texel (column c, memory row r) of the 'orient' texture as RGB565 fields."""
    return 2 * c, 4 * r, (c * 7 + r * 3) & 31


def orient_rgb(c, r):
    f = orient_texel(c, r)
    return ext(f[0], 5), ext(f[1], 6), ext(f[2], 5)


def orient_texture():
    out = bytearray(16 * 16 * 2)
    for r in range(16):
        for c in range(16):
            f = orient_texel(c, r)
            struct.pack_into('<H', out, 2 * tiled_index(c, r, 16), f[0] << 11 | f[1] << 5 | f[2])
    return bytes(out)


def orient_window(q):
    """A quad's vertices in the bottom buffer's window coordinates (x along FRAMEBUFFER_DIM's first
    axis, y its rows), with texcoords: the screen shows window x = 240 - its y and window y = 320 -
    its x, so the texture's u runs against window y and its t (up on the screen)
    along window x. A single texel is sampled at its centre (t = 0 the last memory row)."""
    (vx, vy, vw, vh), tex = q
    out = []
    for cx in (240 - vy - vh, 240 - vy):
        for cy in (320 - vx - vw, 320 - vx):
            if tex is None:
                u, t = (320 - cy - vx) / vw, 1 - (240 - cx - vy) / vh
            else:
                u, t = (tex[0] + 0.5) / 16, (15 - tex[1] + 0.5) / 16
            out.append((cx, cy, u, t))
    return out


def orient_list():
    regs = TEX_BASE[:]
    for q in range(len(ORIENT_QUADS)):
        regs += [(0x080, 0x00011001), (0x082, 16 << 16 | 16), (0x083, 0), (0x084, 0),
                 (0x085, physical(ORIENT_TEX) >> 3), (0x08E, 3), (0x0C0, 0x00030003), (0x0C1, 0),
                 (0x0C2, 0), (0x227, 0x80000000 | (0x08000500 + 12 * q)), (0x25F, 1), (0x22F, 1),
                 (0x231, 1)]
    regs += [(0x111, 1)]
    return words(*[w for reg, value in regs for w in (value, 0x000F0000 | reg)], *FIN)


def orient_frames():
    """Frames 2 and 3 of 'orient'."""
    L, V = LINEAR, VRAM
    verts, idx = b'', b''
    for q, quad in enumerate(ORIENT_QUADS):
        for cx, cy, u, t in orient_window(quad):
            verts += struct.pack('<8f', cx / 120 - 1, cy / 160 - 1, -0.5, 1, u, t, u, t)
        idx += struct.pack('<6H', 4 * q, 4 * q + 1, 4 * q + 2, 4 * q + 1, 4 * q + 3, 4 * q + 2)
    a = orient_list()
    info = words(0x100, 0, TOP_OUT, TOP_OUT, 0x2D0, 0x121, 0, 0, *[0] * 8,
                 0x100, 0, BOTTOM_OUT, 0, 0x2D0, 0x101, 0, 0, *[0] * 8)
    f2 = [ranged(MEMORY, BOTTOM_IN, tiled(240, 320, lambda x, y: (0x10, 0x20, 0x30))),
          ranged(MEMORY, ORIENT_TEX, orient_texture()),
          ranged(MEMORY, V + 0x4000, verts), ranged(MEMORY, L + 0x500, idx),
          gx(0x01000105, L + 0x600, len(a)), ranged(MEMORY, L + 0x600, a),
          gx(0x01000101, L + 0x600, len(a)), ranged(LIST, L + 0x600, a), (FBINFO, info)]
    f3 = [gx(0x01000103, BOTTOM_IN, BOTTOM_OUT, 320 << 16 | 240, 320 << 16 | 240, 0x1000),
          (FBINFO, info), (FBINFO, info)]
    return f2, f3


def orient_rasterize(vram):
    """The quads of 'orient' into the bottom buffer as GL draws them, apart from runtime/pica:
    each window pixel inside a quad samples, nearest, its texcoords interpolated at its centre,
    the texel row counted from t = 0 at the last row in memory; window row y stored in the
    buffer's memory row 319 - y."""
    for quad in ORIENT_QUADS:
        v = orient_window(quad)
        x0, x1, y0, y1 = v[0][0], v[3][0], v[0][1], v[3][1]
        for wx in range(x0, x1):
            for wy in range(y0, y1):
                fx, fy = (wx + 0.5 - x0) / (x1 - x0), (wy + 0.5 - y0) / (y1 - y0)
                u = v[0][2] + fx * (v[2][2] - v[0][2]) + fy * (v[1][2] - v[0][2])
                t = v[0][3] + fx * (v[2][3] - v[0][3]) + fy * (v[1][3] - v[0][3])
                r, g, b = orient_rgb(int(u * 16), 15 - int(t * 16))
                o = BOTTOM_IN - VRAM + 4 * tiled_index(wx, 319 - wy, 240)
                vram[o:o + 4] = bytes((255, b, g, r))


def orient_golden(path):
    """The bottom screen of 'orient' as a viewer sees it, painted in its own axes from
    ORIENT_QUADS alone: the background, the L in its texels' colours, the texture upright."""
    img = [[(0x10, 0x20, 0x30)] * 320 for _ in range(240)]
    for (vx, vy, vw, vh), tex in ORIENT_QUADS:
        for y in range(vy, vy + vh):
            for x in range(vx, vx + vw):
                c, r = tex if tex is not None else ((x - vx) * 16 // vw, (y - vy) * 16 // vh)
                img[y][x] = orient_rgb(c, r)
    write_png(path, 320, 240, b''.join(b'\0' + b''.join(bytes(p) + b'\xff' for p in row) for row in img))


def tex_frames(kind):
    """Frames 2 and 3 of 'textured' and 'textured-texcopy'."""
    L, V = LINEAR, VRAM
    verts, idx = tex_vertices()
    mem = []
    for n, (name, (fmt, w, h, levels, addr)) in enumerate(TEXTURES.items()):
        data = b''.join(texel_bytes(fmt, w >> l, h >> l, 16 * n + l) for l in range(levels))
        mem.append(ranged(MEMORY, addr, data))
    a, b = tex_list(2), tex_list(3)
    info = words(0x100, 0, TOP_OUT, TOP_OUT, 0x2D0, 0x121, 0, 0, *[0] * 8,
                 0x100, 0, BOTTOM_OUT, 0, 0x2D0, 0x101, 0, 0, *[0] * 8)
    f2 = [ranged(MEMORY, BOTTOM_IN, tiled(240, 320, lambda x, y: (0x10, 0x20, 0x30))), *mem,
          ranged(MEMORY, V + 0x4000, verts), ranged(MEMORY, L + 0x500, idx),
          gx(0x01000105, L + 0x600, len(a)), ranged(MEMORY, L + 0x600, a),
          gx(0x01000101, L + 0x600, len(a)), ranged(LIST, L + 0x600, a), (FBINFO, info)]
    target = TEXTURES['target'][4]
    f3 = [ranged(MEMORY, TEXTURES['rgb565'][4], texel_bytes(3, 32, 32, 99)),
          ranged(MEMORY, V + 0x30000, counter(64 * 16 * 4, 9)),
          (gx(0x01000103, V + 0x30000, target, 16 << 16 | 64, 16 << 16 | 64, 0x1000)
           if kind == 'textured' else  # input lines of 0x30, gap 0x10; output 0x40, gap 0x40
           gx(0x01000104, V + 0x30000, target, 0x3C0, 1 << 16 | 3, 4 << 16 | 4, 0xC)), (FBINFO, info),
          gx(0x01000105, L + 0x2000, len(b)), ranged(MEMORY, L + 0x2000, b),
          gx(0x01000101, L + 0x2000, len(b)), ranged(LIST, L + 0x2000, b),
          gx(0x01000103, BOTTOM_IN, BOTTOM_OUT, 320 << 16 | 240, 320 << 16 | 240, 0x1000),
          (FBINFO, info), (FBINFO, info)]
    return f2, f3


# The 'border' recording: one 8x8 RGBA8 texture at BORDER_TEX drawn over the top screen's
# 240x400 buffer with texture coordinates -0.5..1.5 on both axes, S clamp to border (wrap 1),
# T clamp to edge (wrap 0), nearest filters and the non-zero border colour BORDER_COLOR in
# GPUREG_TEXUNIT0_BORDER_COLOR (0x081, bytes R, G, B, A). 'wrap4' is the same with S wrap 4,
# which stops at TEXUNIT0_PARAM.
BORDER_TEX = VRAM + 0x300000
BORDER_W = 8
BORDER_COLOR = (0xE0, 0x40, 0x20, 0xFF)


def border_pixel(x, y):
    """Texel (x, y) of 'border': each channel made up here and distinct from BORDER_COLOR."""
    return (16 * x + 8, 16 * y + 4, 16 * (x ^ y) + 2, 0xFF)


def border_texture():
    return tiled_rgba8(BORDER_W, BORDER_W, border_pixel)


def border_vertices():
    """Four vertices of the top screen's full 240x400 quad: position x4 (v0) and texture
    coordinate x4 (u, v, u, v) in v1, texture coordinates -0.5 at 0 to 1.5 at 240 or 400."""
    verts = b''
    for cx, cy, u, v in ((0, 0, -0.5, -0.5), (240, 0, 1.5, -0.5),
                         (0, 400, -0.5, 1.5), (240, 400, 1.5, 1.5)):
        verts += struct.pack('<8f', cx / 120 - 1, cy / 200 - 1, -0.5, 1, u, v, u, v)
    return verts


def border_frames(kind):
    """Frames 2 and 3 of 'border' and 'wrap4'."""
    L, V = LINEAR, VRAM
    fb = words(*[0xFB000000 | i for i in range(32)])
    setup = []
    for reg, value in TEX_BASE:
        if reg in (0x11E, 0x06E):  # top screen: 240x400
            value = 1 << 24 | 399 << 12 | 240
        elif reg == 0x11D:
            value = physical(TOP_IN) >> 3
        elif reg == 0x041:
            value = f24(120)
        elif reg == 0x043:
            value = f24(200)
        setup.append((reg, value))
    wrap_s = 4 if kind == 'wrap4' else 1
    border_value = (BORDER_COLOR[0] | BORDER_COLOR[1] << 8 | BORDER_COLOR[2] << 16 |
                    BORDER_COLOR[3] << 24)
    setup += [(0x080, 0x00011001), (0x081, border_value),
              (0x082, BORDER_W << 16 | BORDER_W), (0x083, wrap_s << 12),
              (0x084, 0), (0x085, physical(BORDER_TEX) >> 3), (0x08E, 0),
              (0x0C0, 0x00030003), (0x0C1, 0), (0x0C2, 0),
              (0x227, 0x88000500), (0x25F, 1), (0x22F, 1), (0x231, 1), (0x111, 1)]
    lst = words(*[w for reg, value in setup for w in (value, 0x000F0000 | reg)], *FIN)
    idx = struct.pack('<6H', 0, 1, 2, 1, 3, 2)
    info = words(0x100, 0, TOP_OUT, TOP_OUT, 0x2D0, 0x121, 0, 0, *[0] * 8,
                 0x100, 0, BOTTOM_OUT, 0, 0x2D0, 0x101, 0, 0, *[0] * 8)
    f2 = [ranged(MEMORY, TOP_IN, tiled(240, 400, lambda x, y: (0x10, 0x20, 0x30))),
          ranged(MEMORY, BOTTOM_IN, tiled(240, 320, lambda x, y: (0x10, 0x20, 0x30))),
          ranged(MEMORY, BORDER_TEX, border_texture()),
          ranged(MEMORY, V + 0x4000, border_vertices()),
          ranged(MEMORY, L + 0x500, idx),
          gx(0x01000105, L + 0x600, len(lst)), ranged(MEMORY, L + 0x600, lst),
          gx(0x01000101, L + 0x600, len(lst)), ranged(LIST, L + 0x600, lst),
          (FBINFO, fb)]
    f3 = [gx(0x01000103, TOP_IN, TOP_OUT, 400 << 16 | 240, 400 << 16 | 240, 0x1000),
          (FBINFO, info),
          gx(0x01000103, BOTTOM_IN, BOTTOM_OUT, 320 << 16 | 240, 320 << 16 | 240, 0x1000),
          (FBINFO, info), (FBINFO, info)]
    return f2, f3


def border_rasterize(vram):
    """The quad of 'border' into the top buffer, apart from runtime/pica: nearest sampling at
    each pixel centre, S wrap 1 (border outside [0, 1)), T wrap 0 (clamp to edge), memory row
    399 - y; the texture's GL t = 0 is memory row 15."""
    top = TOP_IN - VRAM
    for y in range(400):
        for x in range(240):
            u = -0.5 + (x + 0.5) * 2.0 / 240
            v = -0.5 + (y + 0.5) * 2.0 / 400
            if u < 0.0 or u >= 1.0:
                c = BORDER_COLOR
            else:
                vc = min(max(v, 0.0), 0.999999)
                c = border_pixel(int(u * BORDER_W), BORDER_W - 1 - int(vc * BORDER_W))
            o = top + 4 * tiled_index(x, 399 - y, 240)
            vram[o:o + 4] = bytes((c[3], c[2], c[1], c[0]))


# The draws of 'fragment', into the same buffers as 'triangle' with the depth buffer read and
# written (D24S8 at 0x18200000, all zero: depth 0) and the depth map off (depth = -z / w).
# Stage 0 replaces with its constant, stages 1-5 pass it on. Each draw: its three
# vertices (window coordinates on the 1/8 grid), z, the constant (R, G, B, A bytes),
# DEPTH_COLOR_MASK, BLEND_FUNC, BLEND_COLOR and FRAGOP_ALPHA_TEST:
#   1 red, depth test Greater with write (0.5 over 0)
#   2 green behind it, at depth 0.25: hidden where 1 lies
#   3 blue, alpha 0x40, blended source alpha, one minus source alpha (One, Zero on alpha), no
#     depth test or write
#   4 grey, alpha 0x66, the alpha test Greater than 0x65 (kept), blended destination colour,
#     Zero (a multiply), only red and alpha written
#   5 yellow, alpha 0x66, the alpha test Greater than 0x66 (discarded), depth written at 0.9
#   6 white at depth 0.1, Greater with write, over 5: drawn where 5 would have left 0.9 only
#     because 5 was discarded; hidden where 1 or 2 lie
#   7 source colour, constant alpha (BLEND_COLOR alpha 0x40) on RGB, source alpha, One on alpha
FRAG_DRAWS = [
    (((16.125, 24.125), (200.125, 40.125), (60.125, 280.125)), -0.5, (0xE0, 0x20, 0x20, 0xFF),
     0x1F61, 0x01010000, 0, 0),
    (((100.125, 8.125), (232.125, 150.125), (120.125, 300.125)), -0.25, (0x20, 0xE0, 0x20, 0xFF),
     0x1F61, 0x01010000, 0, 0),
    (((8.125, 160.125), (180.125, 120.125), (140.125, 316.125)), -0.5, (0x20, 0x20, 0xE0, 0x40),
     0x0F00, 0x01760000, 0, 0),
    (((30.125, 100.125), (220.125, 90.125), (110.125, 210.125)), -0.5, (0xC0, 0xC0, 0xC0, 0x66),
     0x0900, 0x01040000, 0, 0x6561),
    (((150.125, 200.125), (236.125, 230.125), (170.125, 318.125)), -0.9, (0xE0, 0xE0, 0x20, 0x66),
     0x1F00, 0x01010000, 0, 0x6661),
    (((130.125, 180.125), (238.125, 190.125), (200.125, 319.125)), -0.1, (0xF0, 0xF0, 0xF0, 0xFF),
     0x1F61, 0x01010000, 0, 0),
    (((4.125, 4.125), (90.125, 12.125), (20.125, 90.125)), -0.5, (0x80, 0x40, 0xC0, 0xFF),
     0x0F00, 0x16C20000, 0x40FFFFFF, 0),
]
def frag_setup(draws):
    return [(r, 2 if r in (0x114, 0x115) else v) for r, v in TRI_SETUP[:TRI_SETUP.index((0x2BD, 3)) + 6]] + \
           [(0x0C0, 0x0EEE0EEE)] + \
           [w for t, (_, _, c, mask, blend, colour, alpha) in enumerate(draws)
            for w in ((0x0C3, c[3] << 24 | c[2] << 16 | c[1] << 8 | c[0]), (0x107, mask),
                      (0x101, blend), (0x103, colour), (0x104, alpha),
                      (0x227, 0x88000500 + 6 * t), (0x25F, 1), (0x22F, 1), (0x231, 1))] + \
           [(0x111, 1)]


FRAG_SETUP = frag_setup(FRAG_DRAWS)

# The draws of 'mask': the same triangle shape three times in one constant colour, no depth test,
# no blend, the colour write mask 0xF00, 0xE00 (red off), 0xD00 (green off) in DEPTH_COLOR_MASK.
# Alpha stays written, so only glColorMask changes between the draws (the alpha buffer's own mask
# is a separate item of the renderer's state).
MASK_DRAWS = [
    (((16.125, 24.125), (200.125, 40.125), (60.125, 280.125)), -0.5, (0x80, 0x40, 0xC0, 0xFF),
     mask, 0x01010000, 0, 0) for mask in (0x0F00, 0x0E00, 0x0D00)
]


# The draws of 'repeats' (the renderer's repeats, pipeline.h): one triangle moved by whole pixels
# and coloured per draw, alpha 0x80, blended source alpha, one minus source alpha (One, Zero on
# alpha), no depth test or write. FRAG_DRAWS holds them as moved, for fragment's golden; the
# recording sends the first triangle's vertices once and each draw's move (c20, in clip space)
# and colour (c21) as float32 uniforms between the draws, which keep every register but those.
REP_BASE = ((16.125, 24.125), (200.125, 40.125), (60.125, 280.125))
REP_MOVES = [(0, 0, (0xE0, 0x20, 0x20)), (12, 6, (0x20, 0xE0, 0x20)), (24, 12, (0x20, 0x20, 0xE0)),
             (36, 18, (0xE0, 0xE0, 0x20)), (48, 24, (0x20, 0xE0, 0xE0))]
REP_DRAWS = [(tuple((x + dx, y + dy) for x, y in REP_BASE), -0.5, (*c, 0x80), 0x0F00, 0x01760000, 0,
              0) for dx, dy, c in REP_MOVES]


def f32(v):
    return struct.unpack('<I', struct.pack('<f', v))[0]


def rep_setup():
    """TRI_SETUP's state with the vertex program ADD o0, c20, v0; MOV o1, c21; END (3dbrew
    "Shader Instruction Set": format 1, src1 0x20-0x7F the float uniforms; operand descriptor 0
    with src2's swizzle xyzw too) and stage 0 replacing with the primary colour."""
    base = [(r, v) for r, v in TRI_SETUP[:TRI_SETUP.index((0x2BD, 3)) + 6]]
    code = {0x4C000000: 0x00034000, 0x4C201000: 0x4C235000}
    base = [(r, code.get(v, v) if r == 0x2CC else (0x36F | 0x1B << 14) if r == 0x2D6 else v)
            for r, v in base]
    out = base + [(0x0C0, 0x0EE00EE0), (0x101, 0x01760000)]
    for dx, dy, c in REP_MOVES:
        out += [(0x2C0, 0x80000000 | 20)]
        out += [(0x2C1, f32(v)) for v in (0, 0, dy / 160, dx / 120)]
        out += [(0x2C1, f32(v)) for v in (0x80 / 255, c[2] / 255, c[1] / 255, c[0] / 255)]
        out += [(0x227, 0x88000500), (0x25F, 1), (0x22F, 1), (0x231, 1)]
    return out + [(0x111, 1)]


# The draws of 'equation': the blend equations of BLEND_FUNC bits 0-2 (RGB) and 8-10 (alpha), each
# half its own, over the background (alpha 0x77) and over draw 1, all colour channels written, no
# depth test or write:
#   1 a plain base, alpha 0xA0
#   2 RGB Subtract (One, One minus source alpha), alpha Reverse subtract (One, One)
#   3 RGB and alpha Reverse subtract (source alpha, One)
#   4 RGB Minimum, alpha Maximum (One, One)
#   5 RGB Maximum, alpha Minimum (One, One)
#   6 RGB and alpha Maximum (One, One): only the alpha equation differs from draw 5
#   7 the same blend as draw 6 in another place and colour: no blend state to send again
#   8 white x destination alpha on RGB, Add: shows the alpha the draws before left
EQ_DRAWS = [
    (((8.125, 8.125), (232.125, 16.125), (120.125, 250.125)), -0.5, (0x90, 0x80, 0x70, 0xA0),
     0x0F00, 0x01010000, 0, 0),
    (((16.125, 30.125), (130.125, 20.125), (40.125, 300.125)), -0.5, (0xC0, 0x40, 0x90, 0x30),
     0x0F00, 0x11710201, 0, 0),
    (((110.125, 24.125), (236.125, 60.125), (200.125, 310.125)), -0.5, (0x40, 0x80, 0x20, 0x80),
     0x0F00, 0x16160202, 0, 0),
    (((20.125, 140.125), (220.125, 120.125), (100.125, 200.125)), -0.5, (0x60, 0x60, 0x60, 0x20),
     0x0F00, 0x11110403, 0, 0),
    (((60.125, 180.125), (230.125, 171.125), (151.125, 318.125)), -0.5, (0x50, 0xA0, 0x30, 0xF0),
     0x0F00, 0x11110304, 0, 0),
    (((40.125, 150.125), (210.125, 140.125), (130.125, 290.125)), -0.5, (0x30, 0x30, 0x30, 0xD0),
     0x0F00, 0x11110404, 0, 0),
    (((11.125, 225.125), (156.125, 209.125), (96.125, 301.125)), -0.5, (0x20, 0x50, 0x70, 0x60),
     0x0F00, 0x11110404, 0, 0),
    (((2.125, 60.125), (238.125, 50.125), (236.125, 260.125)), -0.5, (0xFF, 0xFF, 0xFF, 0xFF),
     0x0F00, 0x01080000, 0, 0),
]


def blend_equation(eq, s, d):
    """BLEND_FUNC's equation values 0-4 by their names (3dbrew), on the weighted source s and
    destination d of a channel; Minimum and Maximum are only drawn with factors One, One here."""
    return [s + d, s - d, d - s, min(s, d), max(s, d)][eq]


def blend_factor(fn, src, dst, const):
    """BLEND_FUNC's function values 0-13 by their names (3dbrew), per channel of R, G, B, A."""
    return [[0] * 4, [1] * 4, src, [1 - x for x in src], dst, [1 - x for x in dst], [src[3]] * 4,
            [1 - src[3]] * 4, [dst[3]] * 4, [1 - dst[3]] * 4, const, [1 - x for x in const],
            [const[3]] * 4, [1 - const[3]] * 4][fn]


def compare(fn, a, b):
    """The functions of DEPTH_COLOR_MASK and FRAGOP_ALPHA_TEST: 0 never ... 7 greater or equal."""
    return [False, True, a == b, a != b, a < b, a <= b, a > b, a >= b][fn]


def fragment_raster(vram):
    """The draws of 'fragment' into the bottom buffer in vram, apart from runtime/pica: per pixel
    centre inside a triangle (as rasterize()), the alpha test on the constant's alpha byte, the
    depth test against the depth the earlier draws wrote (exact here: every depth is a multiple of
    1/20 and no two compare equal), the depth write, the blend in 0..1 with the destination as
    its byte / 255 and the equation of each half, clamped to 0..1 and rounded to a byte, and the
    colour write mask."""
    depth = [[0.0] * 240 for _ in range(320)]
    for t, (verts, z, c, mask, blend, colour, alpha) in enumerate(FRAG_DRAWS):
        v = [(int(8 * x), int(8 * y)) for x, y in verts]
        area = (v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) - (v[2][0] - v[0][0]) * (v[1][1] - v[0][1])
        src = [x / 255 for x in c]
        const = [(colour >> s & 0xFF) / 255 for s in (0, 8, 16, 24)]
        if alpha & 1 and not compare(alpha >> 4 & 7, c[3], alpha >> 8 & 0xFF):
            continue  # the alpha test fails at every pixel of a constant colour
        for y in range(320):
            for x in range(240):
                px, py = 8 * x + 4, 8 * y + 4
                inside = True
                for i in range(3):
                    a, b = v[(i + 1) % 3], v[(i + 2) % 3]
                    e = (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0])
                    assert e != 0, (t, x, y)
                    inside = inside and e / area > 0
                if not inside:
                    continue
                d = -z
                if mask & 1 and not compare(mask >> 4 & 7, d, depth[y][x]):
                    continue
                if mask >> 12 & 1:
                    depth[y][x] = d
                o = BOTTOM_IN - VRAM + 4 * tiled_index(x, 319 - y, 240)
                dst = [vram[o + 3] / 255, vram[o + 2] / 255, vram[o + 1] / 255, vram[o] / 255]
                out = list(src)
                if blend != 0x01010000:
                    fs = [blend_factor(blend >> 16 & 0xF, src, dst, const),
                          blend_factor(blend >> 24 & 0xF, src, dst, const)]
                    fd = [blend_factor(blend >> 20 & 0xF, src, dst, const),
                          blend_factor(blend >> 28 & 0xF, src, dst, const)]
                    eq = [blend & 7, blend >> 8 & 7]
                    out = [min(1, max(0, blend_equation(eq[k // 3], src[k] * fs[k // 3][k],
                                                        dst[k] * fd[k // 3][k])))
                           for k in range(4)]
                for k in range(4):
                    if mask >> (8 + k) & 1:
                        vram[o + 3 - k] = min(255, int(out[k] * 255 + 0.5))


# The fog of 'fog': a table of our own, entry i of value round(2047 * (1 - (i / 128)^2))
# in 2048ths, each difference the next value minus this one (the last to 0 at depth 1), sent as
# INDEX 0, 64 DATA0 writes, INDEX 64 and 64 DATA5 writes (the DATA ids are one queue); the colour
# of the fragments TRI_CONSTANT, the fog colours of the two draws, and their TEXENV_UPDATE_BUFFER
# (mode 5; the second with Z flip, and buffer inputs that change nothing).
FOG_VALUES = [round(2047 * (1 - (i / 128) ** 2)) for i in range(129)]
FOG_COLOURS = (0x00306090, 0x00C0A020)
FOG_MODES = (0x00000005, 0x00011105)


def fog_entry(i):
    return FOG_VALUES[i] << 13 | ((FOG_VALUES[i + 1] - FOG_VALUES[i]) & 0x1FFF)


FOG_SETUP = [r for r in TRI_SETUP if r[0] not in (0x227, 0x25F, 0x22F, 0x231, 0x111, 0x0C3)
             and not (r[0] == 0x0C0 and r[1] == 0x0EE00EE0)] + \
            [(0x0C0, 0x0EEE0EEE), (0x0C3, TRI_CONSTANT), (0x228, 6), (0x0E6, 0)] + \
            [(0x0E8, fog_entry(i)) for i in range(64)] + [(0x0E6, 64)] + \
            [(0x0ED, fog_entry(i)) for i in range(64, 128)] + \
            [(0x0E1, FOG_COLOURS[0]), (0x0E0, FOG_MODES[0]), (0x227, 0x88000500), (0x25F, 1),
             (0x22F, 1), (0x231, 1), (0x0E1, FOG_COLOURS[1]), (0x0E0, FOG_MODES[1]),
             (0x227, 0x8800050C), (0x25F, 1), (0x22F, 1), (0x231, 1), (0x111, 1)]

# 'w-buffer-fog': FOG_SETUP in W-buffer mode with the depth map of 'w-buffer' (scale -1, offset
# 0.25) and vertex w 2; clip x and y are doubled so the quads cover the same pixels, and
# z = -x_ndc / 2 gives W depth = scale * z + offset * w = (x_ndc + 1) / 2, where the Z depth
# scale * z / w + offset would be half that.
WBUF_FOG_W = 2.0


def wbuffer_fog_setup():
    out = []
    for reg, value in FOG_SETUP:
        if reg == 0x06D:
            value = 0
        elif reg == 0x04C:
            value = 1
        out.append((reg, value))
        if reg == 0x04C:
            out += [(0x04D, f24(WBUF_SCALE)), (0x04E, f24(WBUF_OFFSET))]
    return out


def fog_factor(depth, flip):
    """The table read at a depth, apart from runtime/pica: 128 entries over 0..1,
    entry floor(depth * 128), its value plus its difference times the fraction past it."""
    d = min(1.0, max(0.0, 1 - depth if flip else depth))
    x = d * 128
    i = min(int(x), 127)
    v, diff = FOG_VALUES[i], FOG_VALUES[i + 1] - FOG_VALUES[i]
    return min(1.0, max(0.0, (v + diff * (x - i)) / 2048))


def fog_pixels(vram):
    """The two quads of 'fog' into the bottom buffer: rows 0-159 the first draw, 160-319 the
    second; pixel (x, y) at depth (x + 0.5) / 240; RGB = colour * f + fog * (1 - f), alpha 1."""
    const = [(TRI_CONSTANT >> s & 0xFF) / 255 for s in (0, 8, 16)]
    for y in range(320):
        t = 0 if y < 160 else 1
        fog = [(FOG_COLOURS[t] >> s & 0xFF) / 255 for s in (0, 8, 16)]
        for x in range(240):
            f = fog_factor((x + 0.5) / 240, t == 1)
            c = [const[k] * f + fog[k] * (1 - f) for k in range(3)] + [1.0]
            o = BOTTOM_IN - VRAM + 4 * tiled_index(x, 319 - y, 240)
            vram[o:o + 4] = bytes(min(255, int(c[k] * 255 + 0.5)) for k in (3, 2, 1, 0))


def wbuffer_fog_pixels(vram):
    """The two quads of 'w-buffer-fog' into the bottom buffer: rows 0-159 without Z flip,
    160-319 with it; pixel (x, y) has window x_ndc = 2 * (x + 0.5) / 240 - 1, vertex
    z = -x_ndc / 2 and w = 2, so its clamped W-buffer depth WBUF_SCALE * z + WBUF_OFFSET * w
    = (x_ndc + 1) / 2 = (x + 0.5) / 240, where the fog table is read; RGB = colour * f + fog *
    (1 - f), alpha 1."""
    const = [(TRI_CONSTANT >> s & 0xFF) / 255 for s in (0, 8, 16)]
    for y in range(320):
        t = 0 if y < 160 else 1
        fog = [(FOG_COLOURS[t] >> s & 0xFF) / 255 for s in (0, 8, 16)]
        for x in range(240):
            x_ndc = 2 * (x + 0.5) / 240 - 1
            z = -x_ndc / 2
            d = min(1.0, max(0.0, WBUF_SCALE * z + WBUF_OFFSET * WBUF_FOG_W))
            f = fog_factor(d, t == 1)
            c = [const[k] * f + fog[k] * (1 - f) for k in range(3)] + [1.0]
            o = BOTTOM_IN - VRAM + 4 * tiled_index(x, 319 - y, 240)
            vram[o:o + 4] = bytes(min(255, int(c[k] * 255 + 0.5)) for k in (3, 2, 1, 0))


def frames(kind):
    """The frames, each a list of (type, payload) records, before any breakage."""
    L, V = LINEAR, VRAM
    list_a = words(0x00000001, 0x000F0080, *FIN)  # TEXUNIT_CONFIG = 1, then FINALIZE
    # VIEWPORT_WIDTH .. VIEWPORT_INVH (0x041-0x044) consecutively, then FINALIZE.
    list_b = words(0x11, 0x803F0041, 0x22, 0x33, 0x44, 0, *FIN)
    if kind == 'draw':
        list_b = words(*[w for reg, value in DRAW for w in (value, 0x000F0000 | reg)], *FIN)
    if kind == 'depthmap-mode':  # DRAW with DEPTHMAP_MODE 2: its draw stops at 0x06D
        list_b = words(*[w for reg, value in DRAW
                         for w in (2 if reg == 0x06D else value, 0x000F0000 | reg)], *FIN)
    fb = words(*[0xFB000000 | i for i in range(32)])
    f0 = [ranged(MEMORY, L + 0x80, counter(0x21, 1)),               # FlushDataCache, odd size
          gx(0x01000100, L, V + 0x100, 0x40, 0, 0, 0, 1),            # RequestDMA
          ranged(MEMORY, V + 0x100, counter(0x40, 2)),              #   what landed in VRAM
          gx(0x01000105, L + 0x100, 0x10, L + 0x40, 6),              # FlushCacheRegions
          ranged(MEMORY, L + 0x100, list_a),
          ranged(MEMORY, L + 0x40, counter(6, 3)),
          gx(0x01000101, L + 0x100, 0x10),                           # ProcessCommandList
          ranged(MEMORY, V + 0x5FFFF0, counter(0x10, 4)),            #   a record between, in order
          ranged(LIST, L + 0x100, list_a),
          (FBINFO, fb)]
    f1 = [(FBINFO, fb)]
    if kind == 'transfer':
        f1 = [gx(0x01000103, V, L + 0x1000, 16 << 16 | 64, 16 << 16 | 64, 0x1001), (FBINFO, fb), (FBINFO, fb)]
    if kind == 'rgba4':
        f1 = [ranged(MEMORY, V + 0x30000, tiled_rgba4(128, 128)),
              gx(0x01000103, V + 0x30000, L + 0x10000, 128 << 16 | 128, 128 << 16 | 128, 0x4400),
              (FBINFO, fb), (FBINFO, fb)]
    if kind == 'rgba8x2':
        f1 = [ranged(MEMORY, V + 0x100000,
                     tiled_rgba8(256, 512, lambda x, y: ((x * 7 + y * 3 + x * y) & 0xFF,
                                                         (x * 5 + y * 11 + x * y * 3) & 0xFF,
                                                         (x * 13 + y * 2 + (x * y >> 1)) & 0xFF,
                                                         (x * 3 + y * 17 + (x * y >> 2)) & 0xFF))),
              gx(0x01000103, V + 0x100000, V + 0x5E0000, 512 << 16 | 256, 512 << 16 | 256,
                 0x02000020), (FBINFO, fb), (FBINFO, fb)]
    if kind in ('screens', 'fbinfo', 'fbload'):
        f1 = screens_frame(kind)
    if kind == 'crop-height':
        f1 = crop_height_frame()
    if kind in ('screens-ab', 'fbinfo-dma3-linear', 'fbinfo-ab-bottom'):
        f1 = screens_ab_frame(kind)
    if kind in ('texcopy', 'texcopy-flags', 'texcopy-fbinfo', 'texcopy-fbinfo'):
        f1 = texcopy_frame(kind)
    if kind == 'texcopy-overlap':  # output lines of 0x40, gap 0x20 from 0x380: 0x10 bytes shared
        f1 = [ranged(MEMORY, TC_DST, counter(0x500, 10)),
              gx(0x01000104, TC_DST, TC_DST + 0x380, 0x300, 1 << 16 | 5, 2 << 16 | 4, 0xC),
              (FBINFO, fb), (FBINFO, fb)]
    if kind == 'outside':
        f1 = [ranged(MEMORY, 0x08000000, counter(8, 5)), (FBINFO, fb)]
    if kind in ('memfill', 'memfill-missing'):
        fill = lambda value, n: words(*[value] * (n // 4))   # a 32-bit fill, control 0x201
        f1 = [gx(0x01000102, V + 0x2000, 0x11223344, V + 0x2100, 0, 0, 0, 0x201),
              ranged(MEMORY, V + 0x2000, fill(0x11223344, 0x100)),
              gx(0x01000102, L + 0x3000, 0xAABBCCDD, L + 0x3040, V + 0x4000, 0x55667788, V + 0x4080,
                 0x201 | 0x201 << 16),
              ranged(MEMORY, L + 0x3000, fill(0xAABBCCDD, 0x40)),
              ranged(MEMORY, V + 0x4000, fill(0x55667788, 0x80)),
              (FBINFO, fb)]
    f2 = [ranged(MEMORY, L + 0x80, counter(0x10, 6)),               # overwrites part of frame 0's
          *([ranged(MEMORY, V + 0x3000, counter(0x80, 8)),          # 'draw': 8 vertices,
             ranged(MEMORY, L + 0x400, words(0x00060005, 0x0007))]  #   indices 5, 6, 7
            if kind == 'draw' else []),
          gx(0x01000105, L + 0x200, len(list_b)),
          ranged(MEMORY, L + 0x200, list_b),
          gx(0x01000101, L + 0x200, len(list_b)),
          ranged(LIST, L + 0x200, list_b),
          ranged(MEMORY, L + LINEAR_SIZE - 4, counter(4, 7)),       # the heap's last word
          (FBINFO, fb)]
    f3 = [(FBINFO, fb)]
    if kind in ('triangle', 'cull', 'fragment', 'fog', 'w-buffer-fog', 'after-invalidate',
                'after-read', 'texcopy-alpha', 'texcopy-into-drawn'):
        setup = {'triangle': TRI_SETUP, 'fragment': FRAG_SETUP, 'fog': FOG_SETUP,
                 'w-buffer-fog': wbuffer_fog_setup()}.get(kind, TRI_SETUP)
        if kind == 'cull':
            setup = [(0x040, 1)] + setup
        if kind == 'texcopy-alpha':
            # Lighting off (LIGHTING_ENABLE0 0, LIGHTING_ENABLE1 1) and stage 0's alpha from source
            # 1, the fragment primary colour: (0, 0, 0, 0).
            setup = [(0x1C6, 1)] + [(0x0C0, 0x0EE10EE0) if r == (0x0C0, 0x0EE00EE0) else r
                                    for r in setup]
        if kind.startswith('after-') or kind == 'texcopy-into-drawn':
            # A FLUSH after the first triangle, so that the second is drawn after a FLUSH; the
            # list's last FLUSH becomes an INVALIDATE, or goes, leaving frame 3's
            # DisplayTransfer to read the buffer.
            first = setup.index((0x231, 1)) + 1
            setup = setup[:first] + [(0x111, 1)] + setup[first:-1]
            if kind == 'after-invalidate':
                setup = setup + [(0x110, 1)]
        tri = words(*[w for reg, value in setup for w in (value, 0x000F0000 | reg)], *FIN)
        verts = b''.join(struct.pack('<8f', x / 120 - 1, y / 160 - 1, -0.5, 1, r, g, b, 1)
                         for x, y, r, g, b in TRI_VERTICES)
        indices = words(0x00010000, 0x00030002, 0x00050004, 0)
        if kind == 'cull':
            indices = struct.pack('<7H', *CULL_ORDER, 0)
        if kind == 'fragment':
            verts = b''.join(struct.pack('<8f', x / 120 - 1, y / 160 - 1, z, 1, 0, 0, 0, 1)
                             for vs, z, *_ in FRAG_DRAWS for x, y in vs)
            n = 3 * len(FRAG_DRAWS)
            indices = struct.pack('<%dH' % (n + 1), *range(n), 0)
        if FRAG_DRAWS is REP_DRAWS:  # one triangle, drawn five times
            verts = b''.join(struct.pack('<8f', x / 120 - 1, y / 160 - 1, -0.5, 1, 0, 0, 0, 1)
                             for x, y in REP_BASE)
            indices = words(0x00010000, 0x00000002)
        if kind == 'fog':
            # Two quads, x from -1 to 1 at depth 0 to 1 (z = -depth, w = 1, the depth map off):
            # the first over y -1..0 (rows 0-159), the second over 0..1.
            verts = b''.join(struct.pack('<8f', x, y, -(x + 1) / 2, 1, 1, 1, 1, 1)
                             for y0, y1 in ((-1, 0), (0, 1))
                             for x, y in ((-1, y0), (1, y0), (1, y1), (-1, y1)))
            indices = words(0x00010000, 0x00000002, 0x00030002, 0x00050004, 0x00040006,
                            0x00070006)
        if kind == 'w-buffer-fog':
            # The same two quads with w = 2, clip x and y doubled and z = -x_ndc / 2.
            verts = b''.join(struct.pack('<8f', WBUF_FOG_W * x, WBUF_FOG_W * y, -x / 2,
                                         WBUF_FOG_W, 1, 1, 1, 1)
                             for y0, y1 in ((-1, 0), (0, 1))
                             for x, y in ((-1, y0), (1, y0), (1, y1), (-1, y1)))
            indices = words(0x00010000, 0x00000002, 0x00030002, 0x00050004, 0x00040006,
                            0x00070006)
        f2 = [ranged(MEMORY, BOTTOM_IN, tiled(240, 320, lambda x, y: (0x10, 0x20, 0x30))),
              ranged(MEMORY, V + 0x4000, verts),
              ranged(MEMORY, L + 0x500, indices),
              gx(0x01000105, L + 0x600, len(tri)),
              ranged(MEMORY, L + 0x600, tri),
              gx(0x01000101, L + 0x600, len(tri)),
              ranged(LIST, L + 0x600, tri),
              (FBINFO, fb)]
        info = words(0x100, 0, TOP_OUT, TOP_OUT, 0x2D0, 0x121, 0, 0, *[0] * 8,
                     0x100, 0, BOTTOM_OUT, 0, 0x2D0, 0x101, 0, 0, *[0] * 8)
        f3 = [gx(0x01000103, BOTTOM_IN, BOTTOM_OUT, 320 << 16 | 240, 320 << 16 | 240, 0x1000),
              (FBINFO, info), (FBINFO, info)]
        if kind == 'texcopy-alpha':  # the drawn buffer's first 0x1000 bytes, contiguous
            f3 = [gx(0x01000104, BOTTOM_IN, L + 0x3000, 0x1000, 0, 0, 0x8), (FBINFO, info),
                  (FBINFO, info)]
        if kind == 'texcopy-into-drawn':  # 0x1000 bytes of ours over the drawn buffer
            f3 = [ranged(MEMORY, L + 0x3000, counter(0x1000, 11)),
                  gx(0x01000104, L + 0x3000, BOTTOM_IN, 0x1000, 0, 0, 0x8), (FBINFO, info),
                  (FBINFO, info)]
    if kind == 'overlaps':
        setup = []
        for reg, value in TRI_SETUP:
            if (reg, value) == (0x227, 0x88000500):
                break  # before the first draw: keep the state, add one draw per pair
            if reg in (0x112, 0x113, 0x114, 0x115):
                value = 0  # nothing changed by a draw, so a bind may move without a FLUSH
            setup.append((reg, value))
        for w, h, colour, depth in OVERLAP_PAIRS:
            dim = 1 << 24 | (h - 1) << 12 | w
            setup += [(0x11E, dim), (0x06E, dim), (0x11D, colour >> 3), (0x11C, depth >> 3),
                      (0x227, 0x88000500), (0x25F, 1), (0x22F, 1), (0x231, 1)]
        tri = words(*[w for reg, value in setup for w in (value, 0x000F0000 | reg)], *FIN)
        verts = b''.join(struct.pack('<8f', x / 120 - 1, y / 160 - 1, -0.5, 1, r, g, b, 1)
                         for x, y, r, g, b in TRI_VERTICES)
        indices = words(0x00010000, 0x00030002, 0x00050004, 0)
        f2 = [ranged(MEMORY, V + 0x4000, verts),
              ranged(MEMORY, L + 0x500, indices),
              gx(0x01000105, L + 0x600, len(tri)),
              ranged(MEMORY, L + 0x600, tri),
              gx(0x01000101, L + 0x600, len(tri)),
              ranged(LIST, L + 0x600, tri),
              (FBINFO, fb)]
        f3 = [(FBINFO, fb)]
    if kind == 'w-buffer':
        setup = wbuffer_setup()
        tri = words(*[w for reg, value in setup for w in (value, 0x000F0000 | reg)], *FIN)
        verts = b''.join(struct.pack('<8f', (x / 120 - 1) * (1 if i < 3 else 2),
                                     (y / 200 - 1) * (1 if i < 3 else 2), WBUF_Z,
                                     1 if i < 3 else 2, r, g, b, 1)
                         for i, (x, y, r, g, b) in enumerate(TRI_VERTICES))
        indices = words(0x00010000, 0x00030002, 0x00050004, 0)
        f2 = [ranged(MEMORY, TOP_IN, tiled(240, 400, lambda x, y: (0x10, 0x20, 0x30))),
              ranged(MEMORY, V + 0x4000, verts),
              ranged(MEMORY, L + 0x500, indices),
              gx(0x01000105, L + 0x600, len(tri)),
              ranged(MEMORY, L + 0x600, tri),
              gx(0x01000101, L + 0x600, len(tri)),
              ranged(LIST, L + 0x600, tri),
              (FBINFO, fb)]
        info = words(0x100, 0, TOP_OUT, TOP_OUT, 0x2D0, 0x121, 0, 0, *[0] * 8,
                     0x100, 0, BOTTOM_OUT, 0, 0x2D0, 0x101, 0, 0, *[0] * 8)
        f3 = [gx(0x01000103, TOP_IN, TOP_OUT, 400 << 16 | 240, 400 << 16 | 240, 0x1000),
              (FBINFO, info),
              gx(0x01000103, BOTTOM_IN, BOTTOM_OUT, 320 << 16 | 240, 320 << 16 | 240, 0x1000),
              (FBINFO, info), (FBINFO, info)]
    if kind in ('textured', 'textured-texcopy'):
        f2, f3 = tex_frames(kind)
    if kind == 'orient':
        f2, f3 = orient_frames()
    if kind == 'combiner':
        f2, f3 = combiner_frames()
    if kind in ('border', 'wrap4'):
        f2, f3 = border_frames(kind)
    return [f0, f1, f2, f3]


def write(directory, fr, kind):
    data, index = bytearray(b'PICACAP\0' + words(1, 16)), bytearray(b'PICAIDX\0' + words(1, 16))
    for k, records in enumerate(fr):
        body = b''.join(record(t, p) for t, p in records)
        if kind == 'bad-type' and k == 2:
            body = record(9, b'') + body
        if kind == 'cut' and k == 1:  # the FBINFO's size runs 4 bytes past the frame
            body = struct.pack('<II', FBINFO, 8 + 0x84) + body[8:]
        count = len(records) + (1 if kind == 'bad-type' and k == 2 else 0)
        frame = words(0x4D415246, k, 16 + len(body), count) + body
        offset = len(data) + (4 if kind == 'bad-offset' and k == 3 else 0)
        index += words(k, len(frame), offset & 0xFFFFFFFF, offset >> 32)
        data += frame
    if kind == 'bad-header':
        data[8:12] = words(2)
    os.makedirs(directory, exist_ok=True)
    open(os.path.join(directory, 'capture.bin'), 'wb').write(data)
    open(os.path.join(directory, 'index.bin'), 'wb').write(index)


def transfer(mem, w):
    """A DisplayTransfer of the kinds the recordings send: tiled RGBA8 to linear RGB8 (bytes
    B, G, R), with crop (the first out_w pixels of each row) or 2x1 downscale (the mean); tiled
    RGBA4 to linear RGBA4, each 16-bit pixel's two bytes moved unchanged; or tiled RGBA8 to
    tiled RGBA8 with the 2x2 downscale, each output pixel the mean of four input pixels'
    A, B, G, R bytes rounded down, at tiled_index(x, y, w/2)."""
    in_w, in_h, out_w, out_h = w[3] & 0xFFFF, w[3] >> 16, w[4] & 0xFFFF, w[4] >> 16
    src, dst = mem(w[1]), mem(w[2])
    if w[5] == 0x4400:
        for y in range(out_h):
            for x in range(out_w):
                i = src[1] + 2 * tiled_index(x, y, in_w)
                o = dst[1] + 2 * (y * out_w + x)
                dst[0][o:o + 2] = src[0][i:i + 2]
        return
    if w[5] == 0x02000020:
        ow, oh = in_w // 2, in_h // 2
        for y in range(oh):
            for x in range(ow):
                total = [0, 0, 0, 0]
                for dy in range(2):
                    for dx in range(2):
                        i = src[1] + 4 * tiled_index(2 * x + dx, 2 * y + dy, in_w)
                        for c in range(4):
                            total[c] += src[0][i + c]
                o = dst[1] + 4 * tiled_index(x, y, ow)
                dst[0][o:o + 4] = bytes(v // 4 for v in total)
        return
    half = (w[5] >> 24 & 3) == 1
    ow = out_w // 2 if half else out_w
    # Three bytes by their offsets: slicing from the pixel to the end of the memory first copied
    # megabytes per pixel (45 s for the `screens` recording, 9 s for each drawn one).
    def bgr(x, y):
        o = src[1] + 4 * tiled_index(x, y, in_w)
        return src[0][o + 1:o + 4]

    for y in range(out_h):
        for x in range(ow):
            a = bgr(2 * x if half else x, y)
            b = bgr(2 * x + 1, y) if half else a
            o = dst[1] + 3 * (y * ow + x)
            dst[0][o:o + 3] = bytes((p + q) // 2 for p, q in zip(a, b))


def png(path, rows, rgb, at):
    """An 8-bit RGBA PNG (zlib level 0, as tests/pica/make-png.py) of a screen's framebuffer, `rows`
    rows of 240 RGB8 pixels (bytes B, G, R), as the 3DS held normally shows it: rows x 240,
    image pixel (x, y) the framebuffer's row x, pixel 239 - y."""
    def px(x, y):
        o = at + 3 * (x * 240 + 239 - y)
        return bytes((rgb[o + 2], rgb[o + 1], rgb[o], 255))
    write_png(path, rows, 240, b''.join(b'\0' + b''.join(px(x, y) for x in range(rows)) for y in range(240)))


def write_png(path, width, height, raw):
    """An 8-bit RGBA PNG of `raw`, its rows each led by filter byte 0."""

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw, 0)) + chunk(b'IEND', b''))


def fbinfo_stop(p, k):
    """The STOP line load_screens' rules give for an FBINFO payload, or None."""
    for i, screen in enumerate(('top', 'bottom')):
        off = 0x40 * i
        if not (p[off + 1] & 1):
            continue
        if p[off] > 1:
            return 'pica: STOP FBINFO %s header 0x%08X frame %d' % (
                screen, struct.unpack_from('<I', p, off)[0], k)
        e = off + 4 + 0x1C * p[off]
        left, right, stride, fmt = struct.unpack_from('<IIII', p, e + 4)
        mode = (fmt >> 4) & 3
        if ((fmt & ~0x337) != 0 or (fmt & 7) != 1 or not (mode == 0 or (i == 0 and mode == 2))):
            return 'pica: STOP FBINFO %s format 0x%08X frame %d' % (screen, fmt, k)
        if stride != 0x2D0:
            return 'pica: STOP FBINFO %s stride 0x%X frame %d' % (screen, stride, k)
        rows = 400 if i == 0 else 320
        def in_vram(addr):
            return VRAM <= addr and addr + stride * rows <= VRAM + VRAM_SIZE
        if (fmt >> 8 & 3) == 3 and (
                not in_vram(left) or (i == 0 and mode == 2 and not in_vram(right))):
            return 'pica: STOP FBINFO %s format 0x%08X frame %d' % (screen, fmt, k)
    return None


def expected(fr, kind, directory):
    fails = {
        'bad-header': 'capture.bin: the header is not "PICACAP", version 1, first frame at 16',
        'bad-offset': 'frame 3: index offset 0x%X, the frame before ends at 0x%X',
        'bad-type': 'frame 2 record 0: unknown type 9',
        'cut': 'frame 1 record 0: size 140',
        'bad-list': 'frame 2 record 4: LIST 0x30000208+0x20, but GX ProcessCommandList names LIST 0x30000200+0x20',
        'missing': 'frame 2 record 2: GX FlushCacheRegions is not followed by the records it causes',
        'memfill-missing': 'frame 1 record 1: GX MemoryFill is not followed by the records it causes',
    }
    if kind in fails:
        line = fails[kind]
        if kind == 'bad-offset':
            end = 16 + sum(16 + sum(8 + len(p) for _, p in f) for f in fr[:3])
            line = line % (end + 4, end)
        return 'pica-replay: FAIL %s\n' % line
    vram, linear = bytearray(VRAM_SIZE), bytearray(LINEAR_SIZE)
    mem = lambda a: (vram, a - VRAM) if VRAM <= a < VRAM + VRAM_SIZE else (linear, a - LINEAR)
    last, shots, pending = 'pica: END after %d frames' % len(fr), '', False
    for k, records in enumerate(fr):
        for t, p in records:
            if t == MEMORY:
                addr, n = struct.unpack_from('<II', p)
                if VRAM <= addr and addr + n <= VRAM + VRAM_SIZE:
                    vram[addr - VRAM:addr - VRAM + n] = p[8:8 + n]
                elif LINEAR <= addr and addr + n <= LINEAR + LINEAR_SIZE:
                    linear[addr - LINEAR:addr - LINEAR + n] = p[8:8 + n]
                else:
                    last = 'pica: STOP MEMORY 0x%08X+0x%X outside VRAM and the linear heap frame %d' % (addr, n, k)
            elif t == GX and struct.unpack_from('<I', p)[0] & 0xFF == 3:
                w = struct.unpack_from('<8I', p)
                if kind == 'after-read':  # its source drawn into after a FLUSH
                    last = ('pica: STOP GX DisplayTransfer read of 0x%08X+0x%X in render targets '
                            'drawn into after a FLUSH frame %d' % (physical(w[1]), 4 * (w[3] & 0xFFFF) * (w[3] >> 16), k))
                elif w[5] in (0x1000, 0x1004, 0x01001000, 0x4400, 0x02000020):
                    transfer(mem, w)
                    pending = True  # the FBINFO that follows loads the screens
                else:
                    last = 'pica: STOP GX DisplayTransfer %dx%d to %dx%d flags 0x%08X frame %d' % (
                        w[3] & 0xFFFF, w[3] >> 16, w[4] & 0xFFFF, w[4] >> 16, w[5], k)
            elif t == GX and struct.unpack_from('<I', p)[0] & 0xFF == 4:
                w = struct.unpack_from('<8I', p)
                if kind == 'texcopy-overlap':
                    last = 'pica: STOP GX TextureCopy 0x%08X+0x%X to 0x%08X+0x%X frame %d' % (
                        w[1], copy_span(w[3], w[4]), w[2], copy_span(w[3], w[5]), k)
                elif kind == 'texcopy-alpha':
                    last = ('pica: STOP GX TextureCopy read of 0x%08X+0x%X in a colour buffer of '
                            'unknown alpha frame %d' % (physical(w[1]), w[3], k))
                elif kind == 'texcopy-into-drawn':
                    last = 'pica: STOP GX TextureCopy into render targets not flushed frame %d' % k
                elif w[6] in (0x8, 0xC):
                    texture_copy(mem, w)
                    pending = True  # GSP loads the framebuffer info after GX 3 or 4
                else:
                    last = 'pica: STOP GX TextureCopy size 0x%X in 0x%08X out 0x%08X flags 0x%08X frame %d' % (
                        w[3], w[4], w[5], w[6], k)
            elif t == FBINFO and pending:
                pending = False
                line = fbinfo_stop(p, k)
                if line is not None:
                    last = line
            elif t == LIST and kind == 'draw' and k == 2:
                last = 'pica: STOP COLOR_OPERATION (0x100) frame 2'
            elif t == LIST and kind == 'depthmap-mode' and k == 2:
                last = 'pica: STOP DEPTHMAP_MODE (0x06D) frame 2'
            elif t == LIST and kind == 'after-invalidate' and k == 2:
                last = 'pica: STOP FRAMEBUFFER_INVALIDATE (0x110) after draws that follow a FLUSH frame 2'
            elif t == LIST and kind == 'triangle' and k == 2:
                rasterize(vram)
            elif t == LIST and kind == 'cull' and k == 2:
                rasterize(vram, CULL_ORDER, cull_ccw=True)
            elif t == LIST and kind == 'fragment' and k == 2:
                fragment_raster(vram)
            elif t == LIST and kind == 'w-buffer' and k == 2:
                wbuffer_rasterize(vram)
            elif t == LIST and kind == 'fog' and k == 2:
                fog_pixels(vram)
            elif t == LIST and kind == 'w-buffer-fog' and k == 2:
                wbuffer_fog_pixels(vram)
            elif t == LIST and kind in ('textured', 'textured-texcopy'):
                tex_rasterize(vram, mem, k)
            elif t == LIST and kind == 'orient':
                orient_rasterize(vram)
            elif t == LIST and kind == 'combiner' and k == 2:
                combiner_rasterize(vram)
            elif t == LIST and kind == 'border' and k == 2:
                border_rasterize(vram)
            elif t == LIST and kind == 'wrap4' and k == 2:
                last = 'pica: STOP TEXUNIT0_PARAM (0x083) frame 2'
            if last.startswith('pica: STOP'):
                break
        if last.startswith('pica: STOP'):
            break
        if (kind, k) in (('screens', 1), ('crop-height', 1), ('fbload', 1), ('screens-ab', 1), ('triangle', 3), ('cull', 3), ('textured', 3), ('textured-texcopy', 3), ('border', 3), ('fragment', 3), ('combiner', 3), ('w-buffer', 3), ('fog', 3), ('w-buffer-fog', 3), ('orient', 3)):
            if kind == 'screens-ab':
                screen_mem = vram
                at_list = (('top', TOP_AB_LEFT, 400), ('bottom', BOTTOM_AB, 320))
                offset = VRAM
            else:
                screen_mem = linear
                at_list = (('top', TOP_OUT, 400), ('bottom', BOTTOM_OUT, 320))
                offset = LINEAR
            for name, at, rows in at_list:
                png(os.path.join(directory, 'want-%s.png' % name), rows, screen_mem, at - offset)
                if kind == 'orient' and name == 'bottom':
                    orient_golden(os.path.join(directory, 'want-bottom.png'))
                shots += 'pica-replay: wrote %s %dx240\n' % (os.path.join(directory, name + '.png'), rows)
    # texcopy-alpha: its draws reach memory at the end, in GL's pixels (and without the first
    # triangle's alpha): the memory line is not computed.
    if kind in ('triangle', 'cull', 'textured', 'textured-texcopy', 'border', 'fragment', 'combiner',
                'w-buffer', 'fog', 'w-buffer-fog', 'texcopy-alpha'):
        return shots + last + '\n'
    return shots + 'pica-replay: memory VRAM crc32 %08X linear heap crc32 %08X\n%s\n' % (
        zlib.crc32(vram), zlib.crc32(linear), last)


def main(argv):
    kinds = ('end', 'draw', 'triangle', 'cull', 'textured', 'border', 'wrap4', 'fragment', 'combiner', 'w-buffer', 'depthmap-mode',
             'mask', 'equation', 'repeats', 'fog', 'w-buffer-fog', 'overlaps', 'orient', 'transfer', 'rgba4',
             'rgba8x2', 'screens',
             'crop-height', 'fbinfo', 'fbload', 'screens-ab', 'fbinfo-dma3-linear', 'fbinfo-ab-bottom',
             'texcopy', 'texcopy-flags', 'texcopy-fbinfo', 'texcopy-overlap', 'texcopy-alpha',
             'texcopy-into-drawn', 'textured-texcopy', 'outside', 'after-invalidate', 'after-read', 'bad-header',
             'bad-offset', 'bad-type', 'cut', 'bad-list', 'missing', 'memfill', 'memfill-missing')
    if len(argv) != 3 or argv[2] not in kinds:
        print('usage: make-capture.py DIR {%s}' % ','.join(kinds), file=sys.stderr)
        return 2
    kind = argv[2]
    if kind == 'combiner':
        combiner_self_check()
    global FRAG_DRAWS, FRAG_SETUP
    if kind == 'mask':  # the fragment recording with other draws
        FRAG_DRAWS, FRAG_SETUP, kind = MASK_DRAWS, frag_setup(MASK_DRAWS), 'fragment'
    if kind == 'repeats':  # the fragment recording with draws that differ only in c20, c21
        FRAG_DRAWS, FRAG_SETUP, kind = REP_DRAWS, rep_setup(), 'fragment'
    if kind == 'equation':  # the fragment recording with the blend equations' draws
        FRAG_DRAWS, FRAG_SETUP, kind = EQ_DRAWS, frag_setup(EQ_DRAWS), 'fragment'
    fr = frames(kind)
    if kind == 'bad-list':  # the LIST of frame 2 at another address than its GX names
        t, p = fr[2][4]
        fr[2][4] = (t, struct.pack('<I', LINEAR + 0x208) + p[4:])
    if kind == 'missing':  # frame 2's FlushCacheRegions without its MEMORY record
        del fr[2][2]
    if kind == 'memfill-missing':  # frame 1's first MemoryFill without its MEMORY record
        del fr[1][1]
    write(argv[1], fr, kind)
    sys.stdout.write(expected(fr, kind, argv[1]))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
