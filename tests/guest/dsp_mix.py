#!/usr/bin/env python3
"""Synthetic tones for the DSP mixer's programs and an independent model of the mix.

  dsp_mix.py header <out.h>          write the tones as a C header (tests/guest/dsp_mix_tones.h)
  dsp_mix.py check <program> <wav>   model what <program> (t_dsp_mix_pcm, t_dsp_mix_adpcm,
                                     t_dsp_mix_aux, t_dsp_mix_filter,
                                     t_dsp_mix_filter_edge) makes
                                     and compare it with the guest's --audio-out file

Every sample here is made by this script: a PCM16 sine, a PCM8 square and a tone encoded as DSP
ADPCM by our own small encoder. The decoding rule is the one runtime/hle/ipc_dsp.cpp assumes
(its ADPCM ASSUMPTION): 8-byte frames, a header byte (bottom 4 bits the scale exponent, top 4
bits the coefficient pair), 14 four-bit samples high nibble first,
sample = clamp((nibble * scale << 11) + 1024 + c1 * hist1 + c2 * hist2) >> 11).
The encoder only searches, frame by frame, for the header and nibbles whose decoding is closest
to the tone; it decodes with the same rule, so what it writes is exactly what a decoder makes.
The mixing rules (rate, interpolation, gains, master volume, saturation) are the ones
runtime/hle/ipc_dsp.cpp assumes; this is a second, separate implementation of them, so a
change to either shows up here.

The voice filters: t_dsp_mix_filter is checked twice. Once against the model here (the rules
ipc_dsp.cpp assumes: s1.15 and s2.14 coefficients, -a1 and -a2 added, integer sums shifted and
saturated), and once against the response of those same difference equations with the real
coefficients, independent of any fixed-point choice: the amplitude a sine keeps through them
(|H(e^jw)|) and the impulse response.
"""
import math
import struct
import sys

FRAME = 160                      # samples per audio frame (3dbrew "DSP Memory Region")
RATE = 32728                     # 3dbrew "Hardware"


def clamp16(v):
    return -32768 if v < -32768 else 32767 if v > 32767 else v


# ---- The tones ---------------------------------------------------------------------------

def sine16():                    # PCM16: one period of 64 samples, amplitude 30000
    return [int(round(30000 * math.sin(2 * math.pi * n / 64))) for n in range(64)]


def square8():                   # PCM8: 50 samples of +100, 50 of -100
    return [100] * 50 + [-100] * 50


# Our own eight coefficient pairs (s5.11), made up for these tests.
COEFS = [(0, 0), (2048, 0), (4096, -2048), (3584, -1536), (3072, -1024), (3900, -1950),
         (1024, 512), (-1024, 0)]


def sine8():                    # PCM16: one period of 8 samples, amplitude 20000
    return [int(round(20000 * math.sin(2 * math.pi * n / 8))) for n in range(8)]


def impulse16():                 # PCM16: 64 samples, an impulse of 16000 at sample 0
    return [16000] + [0] * 63


# Our own filters, made up for t_dsp_mix_filter, in the fields of 3dbrew "DSP Memory Region".
# Simple filter, s1.15: b0, -a1; a one-pole
# low-pass y[n] = 0.25 x[n] + 0.75 y[n-1]. Biquad, s2.14: -a2, -a1, b2, b1, b0; a notch at a
# period of 8 samples (zeros on the unit circle at w0 = pi/4, poles at radius 0.9 on the same
# angle), scaled to a gain of 1 at 0 Hz. |b1| and |a1| are above 1: they need the s2.14 format.
SIMPLE = (8192, 24576)


def biquad_real():
    w0, r = math.pi / 4, 0.9
    c = math.cos(w0)
    g = (1 - 2 * r * c + r * r) / (2 - 2 * c)
    return (g, -2 * c * g, g), (-2 * r * c, r * r)   # (b0, b1, b2), (a1, a2)


def biquad_fixed():
    (b0, b1, b2), (a1, a2) = biquad_real()
    return tuple(int(round(v * 16384)) for v in (-a2, -a1, b2, b1, b0))


# For t_dsp_mix_filter_edge: a biquad whose b0, b1, b2 all differ, so the page's field order
# (-a2, -a1, b2, b1, b0) is pinned: b0 1.5, b1 0.75, b2 -0.5, a1 -0.5, a2 0.25 (poles
# at radius 0.5); and a simple filter of gain 2 at 0 Hz (b0 32767, -a1 0.5) that saturates.
BIQUAD_ORDER_REAL = ((1.5, 0.75, -0.5), (-0.5, 0.25))
SIMPLE_HOT = (32767, 16384)


def biquad_order_fixed():
    (b0, b1, b2), (a1, a2) = BIQUAD_ORDER_REAL
    return tuple(int(round(v * 16384)) for v in (-a2, -a1, b2, b1, b0))


def tone():                      # the tone to encode: two sines, 1000 + 210 samples
    return [int(round(11000 * math.sin(2 * math.pi * n / 37.5) +
                      5000 * math.sin(2 * math.pi * n / 91.0 + 0.3))) for n in range(1000 + 210)]


def adpcm_decode_frame(frame, n, h1, h2, coefs):
    """Decode n samples (n <= 14) of one 8-byte frame; returns (samples, h1, h2)."""
    header = frame[0]
    scale = 1 << (header & 0xF)
    c1, c2 = coefs[header >> 4]
    out = []
    for k in range(n):
        b = frame[1 + k // 2]
        nib = (b >> 4) if k % 2 == 0 else (b & 0xF)
        if nib >= 8:
            nib -= 16
        s = clamp16((nib * scale * 2048 + 1024 + c1 * h1 + c2 * h2) >> 11)
        h2, h1 = h1, s
        out.append(s)
    return out, h1, h2


def adpcm_encode(pcm, h1=0, h2=0):
    """Our encoder: per frame of 14 samples, every pair and scale, the closest decoding."""
    data = bytearray()
    for f in range(0, len(pcm), 14):
        want = pcm[f:f + 14]
        best = None
        for idx, (c1, c2) in enumerate(COEFS):
            for sh in range(13):
                a, b = h1, h2
                nibs, err = [], 0
                for w in want:
                    pred = c1 * a + c2 * b
                    # the nibble whose decoding is closest, searched over all 16
                    cand = min(range(-8, 8), key=lambda q: abs(
                        clamp16((q * (1 << sh) * 2048 + 1024 + pred) >> 11) - w))
                    s = clamp16((cand * (1 << sh) * 2048 + 1024 + pred) >> 11)
                    err += (s - w) ** 2
                    nibs.append(cand & 0xF)
                    b, a = a, s
                if best is None or err < best[0]:
                    best = (err, idx, sh, nibs, a, b)
        _, idx, sh, nibs, h1, h2 = best
        nibs += [0] * (14 - len(nibs))
        data.append(idx << 4 | sh)
        for k in range(0, 14, 2):
            data.append(nibs[k] << 4 | nibs[k + 1])
    return bytes(data), h1, h2


def adpcm_parts():
    """The ADPCM tone as two buffers: 1000 samples, then 210 looping ones with their context."""
    t = tone()
    first, h1, h2 = adpcm_encode(t[:1000])
    # The second buffer starts where the first's decoding ended: its context is that history.
    # 1000 = 71 * 14 + 6, so the first's last frame is partly used.
    second, _, _ = adpcm_encode(t[1000:], h1, h2)
    return first, second, (h1, h2)


# ---- The header --------------------------------------------------------------------------

def c_array(name, ctype, values, per_line=12):
    lines = []
    for i in range(0, len(values), per_line):
        lines.append("    " + ", ".join(str(v) for v in values[i:i + per_line]) + ",")
    return "static const %s %s[%d] = {\n%s\n};\n" % (ctype, name, len(values), "\n".join(lines))


def header_text():
    first, second, (h1, h2) = adpcm_parts()
    out = ["// Generated by tests/guest/dsp_mix.py header - do not edit. Synthetic tones:",
           "// a PCM16 sine, a PCM8 square and a tone encoded as DSP ADPCM by our own encoder.",
           "#ifndef TESTS_GUEST_DSP_MIX_TONES_H", "#define TESTS_GUEST_DSP_MIX_TONES_H", ""]
    out.append(c_array("kSine16", "int16_t", sine16()))
    out.append(c_array("kSquare8", "int8_t", square8()))
    out.append(c_array("kCoefs", "int16_t", [c for p in COEFS for c in p], 16))
    out.append(c_array("kSine8", "int16_t", sine8()))
    out.append(c_array("kImpulse16", "int16_t", impulse16(), 16))
    out.append(c_array("kSimpleFilter", "int16_t", list(SIMPLE)))
    out.append(c_array("kBiquadFilter", "int16_t", list(biquad_fixed())))
    out.append(c_array("kBiquadOrder", "int16_t", list(biquad_order_fixed())))
    out.append(c_array("kSimpleHot", "int16_t", list(SIMPLE_HOT)))
    out.append(c_array("kAdpcm1", "uint8_t", list(first), 16))
    out.append(c_array("kAdpcm2", "uint8_t", list(second), 16))
    out.append("#define ADPCM1_SAMPLES 1000u\n#define ADPCM2_SAMPLES 210u")
    out.append("#define ADPCM2_HIST1 %d\n#define ADPCM2_HIST2 %d" % (h1, h2))
    out.append("#define ADPCM1_HEADER 0x%02xu\n#define ADPCM2_HEADER 0x%02xu" % (first[0], second[0]))
    out.append("\n#endif  // TESTS_GUEST_DSP_MIX_TONES_H")
    return "\n".join(out) + "\n"


# ---- The model of the mix ----------------------------------------------------------------

def f32(x):                      # a value as the guest's float holds it
    return struct.unpack("<f", struct.pack("<f", x))[0]


class Buffer:
    def __init__(self, codec, data, samples, looping, given=None, bid=0):
        self.codec, self.data, self.samples, self.looping = codec, data, samples, looping
        self.given, self.id = given, bid   # given: (hist1, hist2) or None


class Voice:
    def __init__(self, buf, rate, gains, coefs=None, queue=()):
        self.buf, self.rate, self.gains, self.coefs = buf, f32(rate), [f32(g) for g in gains], coefs
        self.queue = list(queue)
        self.filters = 0                 # +58, and the two filters' fields
        self.simple, self.biquad = (0, 0), (0, 0, 0, 0, 0)
        self.sy1 = self.bx1 = self.bx2 = self.by1 = self.by2 = 0
        self.pos = 0
        self.alive = True
        self.cur = self.prev = self.h1 = self.h2 = 0
        self.begin()

    def begin(self):
        self.decoded = -1
        if self.buf.codec == 2 and self.buf.given is not None:
            self.h1, self.h2 = self.buf.given

    def sample(self, n):
        b = self.buf
        if b.codec == 0:
            v = b.data[n]
            return (v - 256 if v >= 128 else v) * 256
        if b.codec == 1:
            return struct.unpack_from("<h", b.data, 2 * n)[0]
        frame = b.data[(n // 14) * 8:(n // 14) * 8 + 8]
        k = n % 14
        header = frame[0]
        c1, c2 = self.coefs[header >> 4]
        nib = (frame[1 + k // 2] >> 4) if k % 2 == 0 else (frame[1 + k // 2] & 0xF)
        if nib >= 8:
            nib -= 16
        s = clamp16((nib * (1 << (header & 0xF)) * 2048 + 1024 + c1 * self.h1 + c2 * self.h2) >> 11)
        self.h2, self.h1 = self.h1, s
        return s

    def decode_to(self, n):
        while self.decoded < n:
            self.prev, self.cur = self.cur, self.sample(self.decoded + 1)
            self.decoded += 1

    def next(self):
        while (self.pos >> 16) >= self.buf.samples:
            self.decode_to(self.buf.samples - 1)
            self.pos -= self.buf.samples << 16
            if self.buf.looping:
                self.begin()
                continue
            if not self.queue:
                self.alive, self.pos = False, 0
                return False
            self.buf = self.queue.pop(0)
            self.begin()
        return True

    def filt(self, x):
        if self.filters & 1:
            b0, a1n = self.simple
            x = clamp16((b0 * x + a1n * self.sy1) >> 15)
            self.sy1 = x
        if self.filters & 2:
            a2n, a1n, b2, b1, b0 = self.biquad
            y = clamp16((b0 * x + b1 * self.bx1 + b2 * self.bx2 + a1n * self.by1 +
                         a2n * self.by2) >> 14)
            self.bx2, self.bx1, self.by2, self.by1 = self.bx1, x, self.by1, y
            x = y
        return x

    def restart(self, buf):              # a new embedded buffer: a new list, no history
        self.buf, self.queue, self.pos, self.alive = buf, [], 0, True
        self.cur = self.prev = self.h1 = self.h2 = 0
        self.sy1 = self.bx1 = self.bx2 = self.by1 = self.by2 = 0
        self.begin()

    def frame(self, mix):
        if not self.alive:
            return
        d = int(self.rate * FRAME * 65536.0)
        left = self.gains[0] + self.gains[2]
        right = self.gains[1] + self.gains[3]
        moved = 0
        for k in range(FRAME + 1):
            to = d * k // FRAME
            self.pos += to - moved
            moved = to
            if not self.next() or k == FRAME:
                return
            self.decode_to(self.pos >> 16)
            f = self.pos & 0xFFFF
            s = self.filt(self.prev + (((self.cur - self.prev) * f) >> 16))
            mix[2 * k] += s * left
            mix[2 * k + 1] += s * right


def out_frame(mix, master):
    out = []
    for v in mix:
        v *= f32(master)
        out.append(32767 if v >= 32767.0 else -32768 if v <= -32768.0 else int(v))
    return out


def model_pcm():
    """t_dsp_mix_pcm: 8 audio frames; the master volume 1.0, from frame 6 on 4.0."""
    sine = struct.pack("<64h", *sine16())
    square = bytes(v & 0xFF for v in square8())
    voices = [Voice(Buffer(1, sine, 64, True), 1.0, [0.5, 0.25, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0]),
              Voice(Buffer(0, square, 100, True), 0.75, [0.25, 0, 0, 0.5, 1, 1, 0, 0, 0, 0, 0, 0])]
    frames = []
    for fr in range(1, 9):
        mix = [0.0] * (2 * FRAME)
        for v in voices:
            v.frame(mix)
        frames.append(out_frame(mix, 4.0 if fr >= 6 else 1.0))
    return frames


def model_adpcm():
    """t_dsp_mix_adpcm: 10 audio frames of the ADPCM tone, rate 1.25, then its loop buffer."""
    first, second, given = adpcm_parts()
    b2 = Buffer(2, second, 210, True, given, 2)
    v = Voice(Buffer(2, first, 1000, False, (0, 0), 1), 1.25, [0.75, 0.5, 0, 0], COEFS, [b2])
    frames = []
    for _ in range(10):
        mix = [0.0] * (2 * FRAME)
        v.frame(mix)
        frames.append(out_frame(mix, 1.0))
    return frames


def trunc32(v):
    """A double made an s32 as ipc_dsp.cpp's dsp_aux_frame does: saturated, else toward zero."""
    return 2147483647 if v >= 2147483647.0 else -2147483648 if v <= -2147483648.0 else int(v)


def model_aux():
    """t_dsp_mix_aux: the sine at rate 1.0 with mix 0, 1 and 2 gains; both aux buses
    enabled, volumes 0.5 and 1.0. Structure 8 of each area is modelled: each frame the samples
    in the current area come back by the bus's volume (left channels 0 + 2, right 1 + 3) and
    the frame's bus goes into the other area, planar; the program writes its effect output into
    it after frame 1, and disables bus 0 before frame 4."""
    sine = struct.pack("<64h", *sine16())
    v = Voice(Buffer(1, sine, 64, True), 1.0, [1, 0, 0, 0])   # its samples: mix[2k] = s
    g0 = [f32(g) for g in (0.5, 0.25, 0, 0)]
    send = [[f32(g) for g in (1.0, 0.5, 0, 0.25)], [f32(g) for g in (0.25, 0, 0, 0)]]
    vol = [0.5, 1.0]
    on = [True, True]
    area = {1: [[[0] * FRAME for _ in range(4)] for _ in range(2)],
            0: [[[0] * FRAME for _ in range(4)] for _ in range(2)]}
    cur = 1                       # the first frame's count is 5: area 1
    frames = []
    for fr in range(1, 5):
        if fr == 4:
            on[0] = False
        dry = [0.0] * (2 * FRAME)
        v.frame(dry)
        s = [int(dry[2 * k]) for k in range(FRAME)]
        mix = [0.0] * (2 * FRAME)
        for k in range(FRAME):
            mix[2 * k] += s[k] * (g0[0] + g0[2])
            mix[2 * k + 1] += s[k] * (g0[1] + g0[3])
        nxt = 1 - cur
        for b in range(2):
            if not on[b]:
                continue
            for c in range(4):
                for j in range(FRAME):
                    mix[2 * j + (c & 1)] += area[cur][b][c][j] * vol[b]
                    area[nxt][b][c][j] = trunc32(float(s[j]) * send[b][c])
        frames.append(out_frame(mix, 1.0))
        if fr == 1:               # the program's effect output, into the area frame 2 reads
            ret = [[1000, -4000, 2000, 0], [0, 600, 0, None]]
            for b in range(2):
                for c in range(4):
                    for j in range(FRAME):
                        area[nxt][b][c][j] = -j if ret[b][c] is None else ret[b][c]
        cur = nxt
    return frames


def model_aux_master():
    """t_dsp_mix_aux_master: no input plays; bus 0 at volume 0.75, master
    0.5. Frame 1 returns nothing (structure 8 starts zero); frame 2 returns the program's effect
    output, channels 20000, -30000, 20000, 0, folded left = 0 + 2, right = 1 + 3, by the bus's
    volume, and only then by the master volume."""
    silent = [0.0] * (2 * FRAME)
    ret = [0.0] * (2 * FRAME)
    for j in range(FRAME):
        ret[2 * j] = (20000 + 20000) * 0.75
        ret[2 * j + 1] = (-30000 + 0) * 0.75
    return [out_frame(silent, 0.5), out_frame(ret, 0.5)]


def pcm16(values):
    return struct.pack("<%dh" % len(values), *values)


def model_filter():
    """t_dsp_mix_filter: input 0 on the left only, input 1 on the right only, both
    at rate 1.0. Frames 1-6: input 0 the 64-sample sine through the simple filter, input 1 the
    8-sample sine through the biquad. Frames 7-10: both restart on the impulse buffer (their
    filters kept). Frames 11-14: both restart on their sines again, input 0 with both filters
    (enable 3), input 1 with none (enable 0)."""
    a = Voice(Buffer(1, pcm16(sine16()), 64, True), 1.0, [1, 0, 0, 0])
    b = Voice(Buffer(1, pcm16(sine8()), 8, True), 1.0, [0, 1, 0, 0])
    a.filters, a.simple = 1, SIMPLE
    b.filters, b.biquad = 2, biquad_fixed()
    frames = []
    for fr in range(1, 15):
        if fr == 7:
            a.restart(Buffer(1, pcm16(impulse16()), 64, True))
            b.restart(Buffer(1, pcm16(impulse16()), 64, True))
        if fr == 11:
            a.restart(Buffer(1, pcm16(sine16()), 64, True))
            b.restart(Buffer(1, pcm16(sine8()), 8, True))
            a.filters, a.biquad = 3, biquad_fixed()
            b.filters = 0
        mix = [0.0] * (2 * FRAME)
        a.frame(mix)
        b.frame(mix)
        frames.append(out_frame(mix, 1.0))
    return frames


def filter_response(got):
    """The response of t_dsp_mix_filter's filters, from the real coefficients
    (not the model above): returns a list of failures, empty if every check holds."""
    left = [got[2 * j] for j in range(len(got) // 2)]
    right = [got[2 * j + 1] for j in range(len(got) // 2)]
    (b0, b1, b2), (a1, a2) = biquad_real()

    def h_simple(w):             # H(z) = 0.25 / (1 - 0.75 z^-1)
        z = complex(math.cos(w), -math.sin(w))
        return 0.25 / (1 - 0.75 * z)

    def h_biquad(w):             # H(z) = (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2)
        z = complex(math.cos(w), -math.sin(w))
        return (b0 + b1 * z + b2 * z * z) / (1 + a1 * z + a2 * z * z)

    def amplitude(x, period):    # least squares fit of a sine and cosine of that period
        w = 2 * math.pi / period
        s = sum(v * math.sin(w * n) for n, v in enumerate(x)) * 2 / len(x)
        c = sum(v * math.cos(w * n) for n, v in enumerate(x)) * 2 / len(x)
        return math.hypot(s, c)

    def frames_of(ch, first, last):
        return ch[(first - 1) * FRAME:last * FRAME]

    fails = []

    def want(name, value, expect, tolerance):
        if abs(value - expect) > tolerance:
            fails.append("%s: %.1f, want %.1f +- %.1f" % (name, value, expect, tolerance))

    # Steady state (frames 4-6, 13-14: the transients have decayed below one sample).
    w64, w8 = 2 * math.pi / 64, 2 * math.pi / 8
    want("simple filter, sine of period 64, amplitude",
         amplitude(frames_of(left, 4, 6), 64), 30000 * abs(h_simple(w64)), 30000 * 0.005)
    want("biquad notch, sine of period 8, amplitude",
         amplitude(frames_of(right, 4, 6), 8), 20000 * abs(h_biquad(w8)), 20000 * 0.005)
    want("simple then biquad, sine of period 64, amplitude",
         amplitude(frames_of(left, 13, 14), 64),
         30000 * abs(h_simple(w64)) * abs(h_biquad(w64)), 30000 * 0.005)
    want("both filters disabled, sine of period 8, amplitude",
         amplitude(frames_of(right, 13, 14), 8), 20000, 20000 * 0.005)
    # Impulse responses (frames 7-10): the impulse comes out one sample late (the interpolation
    # at fraction 0 takes the sample before), then follows the difference equation.
    hs, hb = [], []
    y1 = bx1 = bx2 = by1 = by2 = 0.0
    for n in range(4 * FRAME):
        x = 16000.0 if n % 64 == 1 else 0.0
        y1 = 0.25 * x + 0.75 * y1
        hs.append(y1)
        y = b0 * x + b1 * bx1 + b2 * bx2 - a1 * by1 - a2 * by2
        bx2, bx1, by2, by1 = bx1, x, by1, y
        hb.append(y)
    es = max(abs(g - w) for g, w in zip(frames_of(left, 7, 10), hs))
    eb = max(abs(g - w) for g, w in zip(frames_of(right, 7, 10), hb))
    want("simple filter impulse response, largest difference", es, 0, 4)
    want("biquad impulse response, largest difference", eb, 0, 16)
    return fails


def model_filter_edge():
    """t_dsp_mix_filter_edge: input 0 on the left at gain 1, the 64-sample
    sine at rate 0.5 through the simple filter; frame 9 disabled, frame 10 enabled again (the
    history kept). Input 1 on the right at gain 0.25: frames 1-4 the impulse through
    biquad_order_fixed(), frames 5-10 a new embedded buffer, the sine through SIMPLE_HOT."""
    a = Voice(Buffer(1, pcm16(sine16()), 64, True), 0.5, [1, 0, 0, 0])
    b = Voice(Buffer(1, pcm16(impulse16()), 64, True), 1.0, [0, 0.25, 0, 0])
    a.filters, a.simple = 1, SIMPLE
    b.filters, b.biquad = 2, biquad_order_fixed()
    frames = []
    for fr in range(1, 11):
        if fr == 5:
            b.restart(Buffer(1, pcm16(sine16()), 64, True))
            b.filters, b.simple = 1, SIMPLE_HOT
        if fr == 9:
            a.filters = 0
        if fr == 10:
            a.filters = 1
        mix = [0.0] * (2 * FRAME)
        a.frame(mix)
        b.frame(mix)
        frames.append(out_frame(mix, 1.0))
    return frames


def filter_edge_response(got):
    """The response of t_dsp_mix_filter_edge's filters in floating point, from the
    real coefficients and not the model above: returns a list of failures."""
    left = [got[2 * j] for j in range(len(got) // 2)]
    right = [got[2 * j + 1] for j in range(len(got) // 2)]
    fails = []

    def want(name, value, lo, hi):
        if not lo <= value <= hi:
            fails.append("%s: %.1f, want %.1f to %.1f" % (name, value, lo, hi))

    def amplitude(x, period):
        w = 2 * math.pi / period
        s = sum(v * math.sin(w * n) for n, v in enumerate(x)) * 2 / len(x)
        c = sum(v * math.cos(w * n) for n, v in enumerate(x)) * 2 / len(x)
        return math.hypot(s, c)

    # Input 0: the filter runs at the output's rate, on the interpolated samples. The sine at
    # rate 0.5 has a period of 128 output samples; the low-pass passes |H(2 pi / 128)| of it
    # (0.986), where filtered at the buffer's rate it would pass |H(2 pi / 64)| (0.947).
    # Steady state: frames 3-6, 640 samples = 5 periods. Expected: the same interpolation and
    # filter in floating point.
    src = sine16()
    ys, y1 = [], 0.0
    for n in range(8 * FRAME):
        pos = n * 0.5                 # output sample n at buffer position n / 2
        i, f = int(pos), pos - int(pos)
        x = src[(i - 1) % 64] + (src[i % 64] - src[(i - 1) % 64]) * f
        y1 = 0.25 * x + 0.75 * y1
        ys.append(y1)
    a_got = amplitude(left[2 * FRAME:6 * FRAME], 128)
    a_want = amplitude(ys[2 * FRAME:6 * FRAME], 128)
    want("simple filter at rate 0.5, amplitude", a_got, a_want * 0.995, a_want * 1.005)
    # Input 1, frames 1-4: the impulse (one sample late, as in t_dsp_mix_filter) through the
    # biquad, then times 0.25.
    (b0, b1, b2), (a1, a2) = BIQUAD_ORDER_REAL
    hb, bx1, bx2, by1, by2 = [], 0.0, 0.0, 0.0, 0.0
    for n in range(4 * FRAME):
        x = 16000.0 if n % 64 == 1 else 0.0
        y = b0 * x + b1 * bx1 + b2 * bx2 - a1 * by1 - a2 * by2
        bx2, bx1, by2, by1 = bx1, x, by1, y
        hb.append(0.25 * y)
    eb = max(abs(g - w) for g, w in zip(right[:4 * FRAME], hb))
    want("biquad with b0, b1, b2 apart, impulse response, largest difference", eb, 0, 3)
    # Input 1, frames 6-8: the sine of 30000 through a gain near 2 would reach 0.25 x 59430;
    # saturated to s16 before the gain it stops at 0.25 x 32767.
    want("saturated simple filter, largest sample", max(abs(v) for v in right[5 * FRAME:8 * FRAME]),
         8185, 8192)
    return fails


def check(program, wav):
    frames = {"t_dsp_mix_pcm": model_pcm, "t_dsp_mix_adpcm": model_adpcm,
              "t_dsp_mix_aux": model_aux, "t_dsp_mix_aux_master": model_aux_master,
              "t_dsp_mix_filter": model_filter,
              "t_dsp_mix_filter_edge": model_filter_edge}[program]()
    d = open(wav, "rb").read()
    want_head = (b"RIFF" + struct.pack("<I", 36 + len(frames) * 640) + b"WAVEfmt " +
                 struct.pack("<IHHIIHH", 16, 1, 2, RATE, RATE * 4, 4, 16) + b"data" +
                 struct.pack("<I", len(frames) * 640))
    if d[:44] != want_head:
        print("FAIL: %s: WAV header %s, want %s" % (program, d[:44].hex(), want_head.hex()))
        return 1
    got = struct.unpack("<%dh" % ((len(d) - 44) // 2), d[44:])
    want = [s for f in frames for s in f]
    if len(got) != len(want):
        print("FAIL: %s: %d samples, want %d" % (program, len(got), len(want)))
        return 1
    if program == "t_dsp_mix_filter":   # first the difference equations' response, then the model
        fails = filter_response(got)
    elif program == "t_dsp_mix_filter_edge":
        fails = filter_edge_response(got)
    else:
        fails = []
    if fails:
        print("FAIL: %s: %s" % (program, "; ".join(fails)))
        return 1
    for j, (g, w) in enumerate(zip(got, want)):
        if g != w:
            print("FAIL: %s: audio frame %d sample %d %s: %d, want %d" %
                  (program, j // 320 + 1, (j % 320) // 2, "LR"[j % 2], g, w))
            return 1
    clipped = sum(1 for s in want if s in (32767, -32768))
    print("PASS: %s: %d audio frames as modelled (%d samples saturated)" %
          (program, len(frames), clipped))
    return 0


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "header":
        text = header_text()
        if sys.argv[2] == "-":
            sys.stdout.write(text)
        else:
            open(sys.argv[2], "w").write(text)
        return 0
    if len(sys.argv) == 4 and sys.argv[1] == "check":
        return check(sys.argv[2], sys.argv[3])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
