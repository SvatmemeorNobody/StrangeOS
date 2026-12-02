#!/usr/bin/env python3
"""Analyser for the StrangeOS .self check harness.

Two independent sources of ground truth about a `.self` run, both headless:

  1. The COM1 serial log. The kernel mirrors its console to COM1
     (kernel/lib/console/fbcon.c) and kernel/exec/self.c additionally logs one
     line per SYS->puts() call:

         puts 0x0000000040000890 [68 65 6c 6c 6f 0a ]

     Reassembling those payloads gives the exact byte stream the program handed
     to the kernel -- the only way to see what a .self *said* when the
     framebuffer cannot be read.

  2. The framebuffer, via QEMU's HMP `screendump`. That writes a binary P6 PPM of
     the real guest display, so a program which fills the screen with a known
     colour and draws a known string can be checked *pixel for pixel* against a
     replay of kernel/lib/gfx/gfx.c and kernel/lib/font/font8x8.c. That is what
     turned "the screen shows garbage" into a measured answer.

Nothing here talks to QEMU; check.zsh does that. This is pure text and pixel
processing, so it re-runs against artefacts a previous run left behind:

    selfassert.py facts /tmp/stos-check-XXXX/exec-hello.log hello \\
                        userland/hello.self --screen=glyphs \\
                        --screen_file=... --bg=20,40,20 --fg=255,255,255 \\
                        --text='self is running' --x=60 --y=60 --scale=3

`facts` prints one `key=value` line per measurement, which is what check.zsh
turns into PASS/FAIL rows. `stream` prints the reassembled byte stream and
nothing else. `trace` prints a human-readable dump.
"""

import os
import re
import struct
import sys

# ---------------------------------------------------------------------------
# Serial log parsing
# ---------------------------------------------------------------------------

# kernel/exec/self.c: SELF_USER_BASE / SELF_STACK_OFF / SELF_STACK_SPAN.
LOAD_BASE = 0x40000000
STACK_SPAN = 0x100000
STACK_OFF = 0x1000000

# `self: loaded, running` opens a run, `self: returned` closes it.
MARK_LOADED = "self: loaded, running"
MARK_RETURN = "self: returned"

# The syscall trace and the console glyphs go to the same COM1 port through the
# same fbcon_dbg(), but only the *console* path appends the carriage return that
# keeps the log from staircasing (fbcon.c:98-99). So a trace record is normally
# terminated by a bare "\n", and the next thing written is the echoed console
# character, which lands on the same line:
#
#     puts 0x0000000040ffff40 [65 ]
#     eputs 0x0000000040ffff40 [6e ]
#
# Only records whose predecessor was a newline come out clean, and libstrange's
# putc() makes one syscall per character, so anchoring the pattern at the start
# of the line throws away the overwhelming majority of the calls. Match anywhere.
TRACE_RE = re.compile(r"puts 0x([0-9a-fA-F]{16}) \[((?:[0-9a-fA-F]{2} )*)\]")
REJECT_RE = re.compile(r"puts REJECT")
EXC_RE = re.compile(r"=== EXCEPTION ===")

# The font the kernel draws with, resolved from this file so the expectation can
# never drift from the real table.
EXPECT_FONT_PATH = os.path.join(
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
    "kernel", "lib", "font", "font8x8.c")


class PutsCall(object):
    """One SYS->puts() the kernel accepted: where it came from, what it said."""

    __slots__ = ("addr", "data", "idx")

    def __init__(self, addr, data, idx):
        self.addr = addr
        self.data = data
        self.idx = idx

    def __repr__(self):
        return "PutsCall(%#x, %r)" % (self.addr, self.data)

    def hex(self):
        return " ".join("%02x" % b for b in self.data)


class Trace(object):
    """Everything the kernel logged about one `exec NAME.self` invocation."""

    def __init__(self, image=None):
        self.image = image            # Image, or None to skip pointer vetting
        self.calls = []               # every accepted puts record, in order
        self.rejected = 0             # "puts REJECT" lines
        self.loaded = False
        self.returned = False
        self.faulted = False

    # -- convenience ------------------------------------------------------
    @property
    def raw_bytes(self):
        """The reassembled accepted byte stream, losslessly."""
        return b"".join(c.data for c in self.calls)

    @property
    def text(self):
        """The stream as text, decoded leniently.

        putc() sends one byte per syscall and a broken .self can push anything
        at all, so never decode strictly.
        """
        return self.raw_bytes.decode("utf-8", "replace")

    def pointers(self):
        return [c.addr for c in self.calls]

    def find(self, needle):
        """First call whose payload is exactly `needle`, or None."""
        if isinstance(needle, str):
            needle = needle.encode()
        for c in self.calls:
            if c.data == needle:
                return c
        return None

    def bad_pointers(self):
        """Accepted calls whose pointer fell outside image+stack."""
        if self.image is None:
            return []
        return [c for c in self.calls if not self.image.valid(c.addr)]

    def dump(self, n=8):
        out = []
        for c in self.calls[:n]:
            out.append("  puts 0x%016x [%s]\n      region : %s\n      text   : %s"
                       % (c.addr, c.hex(),
                          (self.image.classify(c.addr) if self.image else "?")
                          or "INVALID (outside image+stack)",
                          "".join(chr(b) if 32 <= b < 127 else "." for b in c.data)))
        return "\n".join(out)


class Image(object):
    """The exact address windows kernel/exec/self.c accepts for one .self.

    Read straight out of the 96-byte header (kernel/exec/self.h), so the bounds
    used to judge a pointer are the file's real ones rather than a conservative
    guess. The bss handling mirrors self_run(), including the rule that the image
    must stay clear of the stack window.
    """

    HDR_SIZE = 96

    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            raw = f.read(self.HDR_SIZE)
        if len(raw) < self.HDR_SIZE or raw[:4] != b"SELF":
            raise ValueError("%s: not a .self file" % path)
        # <4s magic, I version, then load_base entry_off text_size
        #                    text_off bss_off bss_size
        (_, self.version, self.load_base, self.entry_off,
         self.text_size, self.text_off, self.bss_off,
         self.bss_size) = struct.unpack_from("<4sI6Q", raw, 0)

        self.img_base = self.load_base
        self.img_limit = self.load_base + self.text_size
        if self.bss_size:
            bss_v = self.load_base + self.bss_off
            self.img_limit = max(self.img_limit, bss_v + self.bss_size)

        self.stk_limit = self.load_base + STACK_OFF
        self.stk_base = self.stk_limit - STACK_SPAN

    def classify(self, addr):
        """Name the window `addr` falls in, or None if the kernel would reject."""
        if self.img_base <= addr < self.img_limit:
            return "image .text/.rodata 0x%x-0x%x" % (self.img_base, self.img_limit)
        if self.stk_base <= addr < self.stk_limit:
            return "stack 0x%x-0x%x" % (self.stk_base, self.stk_limit)
        return None

    def valid(self, addr):
        return self.classify(addr) is not None

    def __repr__(self):
        return ("%s: image 0x%x-0x%x, stack 0x%x-0x%x, entry 0x%x"
                % (os.path.basename(self.path), self.img_base, self.img_limit,
                   self.stk_base, self.stk_limit,
                   self.load_base + self.entry_off))


def load_image(path):
    """Image for `path`, or None if it cannot be read. Never fatal."""
    if not path:
        return None
    try:
        return Image(path)
    except Exception as exc:                        # noqa: BLE001 - reported
        sys.stderr.write("selfassert: %s\n" % exc)
        return None


def parse(text, image=None):
    """Split a serial log into one Trace per `exec`/return pair.

    A trace still open at end-of-log is returned too, so a wedged .self stays
    visible instead of being silently dropped.
    """
    traces = []
    cur = None
    for raw_line in text.splitlines():
        line = raw_line.replace("\r", "")
        if MARK_LOADED in line:
            cur = Trace(image)
            cur.loaded = True
            traces.append(cur)
            continue
        if MARK_RETURN in line:
            if cur is not None:
                cur.returned = True
            cur = None
            continue
        if EXC_RE.search(line):
            if cur is not None:
                cur.faulted = True
            continue
        if cur is None:
            continue

        m = TRACE_RE.search(line)
        if m:
            addr = int(m.group(1), 16)
            data = bytes(int(h, 16) for h in m.group(2).split())
            cur.calls.append(PutsCall(addr, data, len(cur.calls)))
        elif REJECT_RE.search(line):
            cur.rejected += 1

    return traces


def read_slice(path):
    with open(path, "r", errors="replace") as f:
        return f.read()


# ---------------------------------------------------------------------------
# Framebuffer analysis (QEMU HMP `screendump` output)
# ---------------------------------------------------------------------------

def read_ppm(path):
    """Parse a binary P6 PPM into (width, height, data)."""
    with open(path, "rb") as f:
        blob = f.read()
    if not blob.startswith(b"P6"):
        raise ValueError("%s: not a binary PPM (magic %r)" % (path, blob[:2]))

    fields = []
    i = 2
    while len(fields) < 3 and i < len(blob):
        while i < len(blob) and blob[i:i + 1].isspace():
            i += 1
        j = i
        while j < len(blob) and not blob[j:j + 1].isspace():
            j += 1
        fields.append(int(blob[i:j]))
        i = j
    i += 1                                              # the single separator
    if len(fields) != 3:
        raise ValueError("%s: short PPM header" % path)
    width, height, maxval = fields
    if maxval != 255:
        raise ValueError("%s: maxval %d, only 255 is supported" % (path, maxval))
    data = blob[i:]
    if len(data) < width * height * 3:
        raise ValueError("%s: truncated (%d of %d bytes)"
                         % (path, len(data), width * height * 3))
    return width, height, data


def read_font(path=EXPECT_FONT_PATH):
    """Parse the 95-glyph table out of kernel/lib/font/font8x8.c.

    Read from the kernel source rather than copied here so the expectation
    tracks the font the kernel really uses.
    """
    with open(path, "r") as f:
        src = f.read()
    start = src.index("g_font[95][8] = {") + len("g_font[95][8] = {")
    body = src[start:src.index("\n};", start)]
    font = []
    for row in re.findall(r"\{([^{}]*)\}", body):
        cells = [c for c in row.replace(" ", "").split(",") if c]
        font.append([int(c, 16) for c in cells])
    if len(font) != 95:
        raise ValueError("%s: parsed %d glyphs, expected 95" % (path, len(font)))
    return font


def glyph_mask(text, x, y, scale, font):
    """Replay gfx_draw_char_scaled() and return the set of pixels it lights.

    kernel/lib/gfx/gfx.c:265 reads each row with `bits & (1 << col)`, i.e. bit 0
    is the *leftmost* pixel. font8x8.c is the classic font8x8_basic table, which
    is LSB-first too, so the two agree and this replay is the real thing. Any
    pixel not in the returned set must still hold whatever was there before.
    """
    lit = set()
    for i, ch in enumerate(text):
        o = ord(ch)
        glyph = font[o - 32] if 32 <= o <= 126 else font[ord("?") - 32]
        cx = x + i * 8 * scale
        for row in range(8):
            bits = glyph[row]
            for col in range(8):
                if bits & (1 << col):
                    for sy in range(scale):
                        for sx in range(scale):
                            lit.add((cx + col * scale + sx, y + row * scale + sy))
    return lit


def screen_report(width, height, data, bg, expect=()):
    """Measure the framebuffer against an expected glyph mask.

    `expect` is a sequence of (text, x, y, scale, (r, g, b)). Every pixel is
    then accounted for exactly once: background, one of the expected glyph
    colours at an expected position, or a mismatch. That is a total function
    over the whole screen, so nothing can hide in it.
    """
    bg3 = bytes(bg)
    fg_allowed = set(tuple(c) for _, _, _, _, c in expect)
    stride = width * 3
    solid = bg3 * width

    lit = set()
    colours = {}
    bg_px = 0
    for y in range(height):
        row = data[y * stride:(y + 1) * stride]
        if row == solid:                                  # fast path
            bg_px += width
            continue
        for x in range(width):
            o = x * 3
            if row[o:o + 3] == bg3:
                bg_px += 1
                continue
            px = (row[o], row[o + 1], row[o + 2])
            lit.add((x, y))
            colours[px] = colours.get(px, 0) + 1

    rep = {
        "w": width,
        "h": height,
        "pixels": width * height,
        "bg_px": bg_px,
        "bg_frac": bg_px / float(width * height),
        "lit_px": len(lit),
        "lit_colours": ",".join("%d.%d.%d=%d" % (c[0], c[1], c[2], n)
                                for c, n in sorted(colours.items(),
                                                   key=lambda kv: -kv[1])[:8]),
        "unexpected_colours": len([c for c in colours if c not in fg_allowed]),
    }
    if lit:
        xs = [p[0] for p in lit]
        ys = [p[1] for p in lit]
        rep["lit_bbox"] = "%d,%d-%d,%d" % (min(xs), min(ys), max(xs), max(ys))
    else:
        rep["lit_bbox"] = "none"

    want = set()
    if expect:
        font = read_font()
        for text, x, y, scale, colour in expect:
            want |= glyph_mask(text, x, y, scale, font)
    rep["expected_px"] = len(want)
    rep["missing_px"] = len(want - lit)
    rep["extra_px"] = len(lit - want)
    return rep


# ---------------------------------------------------------------------------
# What each program is expected to print
# ---------------------------------------------------------------------------

class Expect(object):
    """Ground truth for one probe program.

    whole_calls -- literals the program must hand to SYS->puts() in a *single*
                   call. Each must appear at least once; anything longer than
                   TRACE_CAP can only ever be compared head-first, which the
                   detail line says out loud. `exact_calls` turns a literal into
                   "exactly this many times".
    stream      -- a regex the reassembled stream must match end to end, or a
                   plain string it must equal exactly.
    note        -- what the stream should have looked like, for the failure text.
    """

    def __init__(self, whole_calls=(), stream=None, note="", exact_calls=None):
        self.whole_calls = [c.encode() if isinstance(c, str) else c
                            for c in whole_calls]
        self.stream = stream
        self.note = note
        self.exact_calls = dict(exact_calls or {})

    def check_calls(self, trace):
        """(ok, detail) -- every literal present, from a valid pointer."""
        problems = []
        notes = []
        for lit in self.whole_calls:
            probe = lit[:TRACE_CAP] if len(lit) > TRACE_CAP else lit
            hits = [c for c in trace.calls if c.data == probe]
            if not hits:
                problems.append("no single call carried %r" % probe)
                continue
            if trace.image is not None:
                bad = [c for c in hits if not trace.image.valid(c.addr)]
                if bad:
                    problems.append("%r came from 0x%016x, %s"
                                    % (probe, bad[0].addr,
                                       trace.image.classify(bad[0].addr)))
            want = self.exact_calls.get(lit)
            if want is not None and len(hits) != want:
                problems.append("%d call(s) carried %r, expected exactly %d"
                                % (len(hits), probe, want))
            if len(lit) > TRACE_CAP:
                notes.append("only the first %d of %d bytes of a long literal "
                             "can be seen: kernel/exec/self.c trace_str() caps "
                             "the hex dump" % (TRACE_CAP, len(lit)))
        return (not problems), "; ".join(problems + notes)

    def check_stream(self, trace):
        """(ok, detail) -- the reassembled stream matches, end to end."""
        got = trace.text
        if self.stream is None:
            return True, ""
        if isinstance(self.stream, str):
            ok = got == self.stream
        else:
            ok = self.stream.match(got) is not None
        if ok:
            return True, ""
        return False, "stream was %r, wanted %s" % (got, self.note)


# kernel/exec/self.c trace_str() hex-dumps at most this many bytes of any one
# SYS->puts() call, so no assertion on a single call can see more than this.
TRACE_CAP = 24

# t_puts.c's kPayload, byte for byte, and the chunked copy it follows with.
T_PAYLOAD = ("t_puts:ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
             "t_puts:!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"
             "t_puts:END\n")
T_HEAD = T_PAYLOAD[:TRACE_CAP]
T_CHUNKS = ["t_puts:ABCDEFGHIJKLMNOPQ",
            "RSTUVWXYZ0123456789t_put",
            "s:!\"#$%&'()*+,-./:;<=>?@",
            "[\\]^_`{|}~t_puts:END\n"]

EXPECT = {
    # printf() makes one syscall per character, so only the two string literals
    # arrive as whole calls; the entry/msg lines are checked on the reassembled
    # stream, where the hex values legitimately vary per build.
    "hello": Expect(
        whole_calls=["hello from .self\n", "second line\n"],
        stream=re.compile(r"\Aentry: 0x[0-9A-F]{1,16}\n"
                          r"msg:   0x[0-9A-F]{1,16}\n"
                          r"hello from \.self\n"
                          r"second line\n\Z"),
        note="'entry: 0x..\\nmsg:   0x..\\nhello from .self\\nsecond line\\n'"),

    # Six calls in all: the one long call (only its first TRACE_CAP bytes can be
    # logged), the four chunks that put all 93 bytes on the wire, and the epilogue.
    "t_puts": Expect(
        whole_calls=[T_HEAD] + T_CHUNKS + ["t_puts:done\n"],
        exact_calls={T_HEAD: 1, "t_puts:done\n": 1},
        stream=T_HEAD + T_PAYLOAD + "t_puts:done\n",
        note="the head of kPayload, then all of kPayload again in 24-byte "
             "chunks, then 't_puts:done\\n'"),

    # ver= is a control: a uint32 field read, not a call, so it must read 1 even
    # while everything else is broken. The two dimension prints have to agree with
    # each other, and with the real screendump geometry; the resolution itself is
    # not pinned, so this survives a change of mode.
    "t_dims": Expect(
        whole_calls=["t_dims:ver=", "\n"],
        stream=re.compile(r"\At_dims:ver=1\n"
                          r"t_dims:(\d+)x(\d+)\n"
                          r"t_dims:W=(\d+) H=(\d+)\n\Z"),
        note="'t_dims:ver=1' then both dimension lines in decimal, 1..16384"),

    # The harness sends the Right arrow, so the .self must report exactly that:
    # an extended scancode becomes ScanCode 3 with UnicodeChar 0 (kbd.c:44-49).
    "t_key": Expect(
        whole_calls=["t_key:ready\n", "t_key:done\n"],
        stream=re.compile(r"\At_key:ready\n"
                          r"t_key:scan=0x3 uni=0x0\n"
                          r"t_key:done\n\Z"),
        note="'t_key:ready\\n' then 't_key:scan=0x3 uni=0x0\\n' then 't_key:done\\n'"),

    # The harness sends 'a'. A printable ASCII key comes back with ScanCode 0 and
    # UnicodeChar 0x61 (kbd.c:127-136), which also exercises the kernel writing
    # an EFI_INPUT_KEY into .self-owned memory.
    "t_scan": Expect(
        whole_calls=["t_scan:ready\n", "t_scan:done\n"],
        stream=re.compile(r"\At_scan:ready\n"
                          r"t_scan:scan=0x0 uni=0x61\n"
                          r"t_scan:done\n\Z"),
        note="'t_scan:ready\\n' then 't_scan:scan=0x0 uni=0x61\\n' then 't_scan:done\\n'"),

    # t_gfx draws and then parks in wait_key() without printing anything else, so
    # the screendump taken at that moment must be exactly its background plus its
    # glyphs -- see the framebuffer assertions in check.zsh.
    "t_gfx": Expect(
        whole_calls=["t_gfx:begin\n"],
        stream=re.compile(r"\At_gfx:begin\nt_gfx:W=\d+ H=\d+\n\Z"),
        note="'t_gfx:begin\\n' then 't_gfx:W=<n> H=<n>\\n', nothing else"),
}


# Any probe that prints "NAME:W=<w> H=<h>" on a line of its own.
DIMS_RE = re.compile(r"^t_\w+:W=(\d+) H=(\d+)$", re.MULTILINE)


def check_dims(trace):
    """(w, h) the program reported for gfx_width/gfx_height, or (None, None)."""
    m = DIMS_RE.search(trace.text)
    if not m:
        return None, None
    return int(m.group(1)), int(m.group(2))


def check_dims_sane(trace):
    """(w, h, ok, detail) -- plausible decimals, and the two prints agree.

    The resolution itself is deliberately not pinned, so this survives someone
    switching the host to a different mode; only nonsense values and two prints
    of the same syscall disagreeing are failures.
    """
    w, h = check_dims(trace)
    if w is None or h is None:
        return w, h, False, "no 'W=<n> H=<n>' line in the output"
    problems = []
    if not (1 <= w <= 16384) or not (1 <= h <= 16384):
        problems.append("%dx%d is outside 1..16384" % (w, h))
    m = re.search(r"^t_\w+:(\d+)x(\d+)$", trace.text, re.MULTILINE)
    if m and (int(m.group(1)) != w or int(m.group(2)) != h):
        problems.append("the two dimension prints disagree: %dx%d vs %dx%d"
                        % (int(m.group(1)), int(m.group(2)), w, h))
    return w, h, (not problems), "; ".join(problems)


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def esc(s):
    """One-line, shell-safe rendering of an arbitrary string."""
    out = []
    for ch in str(s):
        if ch == "\\":
            out.append("\\\\")
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif ord(ch) < 32:
            out.append("\\x%02x" % ord(ch))
        else:
            out.append(ch)
    return "".join(out)


def _fmt(v):
    if isinstance(v, bool):
        return "1" if v else "0"
    return str(v)


SCREEN_BLANK = ("screen_w", "screen_h", "screen_pixels", "screen_bg_px",
                "screen_bg_frac", "screen_bg_ok", "screen_lit_px",
                "screen_lit_bbox", "screen_lit_colours", "screen_expected_px",
                "screen_missing_px", "screen_extra_px",
                "screen_unexpected_colours", "screen_dims_match", "screen_ok",
                "screen_detail")


def _opts(argv):
    """Split `--key value` / `--key=value` into a dict, keeping positionals."""
    opts, pos, i = {}, [], 0
    while i < len(argv):
        a = argv[i]
        if a.startswith("--"):
            if "=" in a:
                k, v = a[2:].split("=", 1)
            else:
                k = a[2:]
                i += 1
                v = argv[i] if i < len(argv) else ""
            opts[k] = v
        else:
            pos.append(a)
        i += 1
    return opts, pos


def cmd_facts(opts, pos):
    """facts <slice> <name> <file.self> [options] -> key=value lines."""
    slice_path, name, self_path = pos[0], pos[1], pos[2]

    image = load_image(self_path)
    traces = parse(read_slice(slice_path), image) if os.path.exists(slice_path) else []
    trace = traces[0] if traces else Trace(image)
    expect = EXPECT.get(name)

    out = []

    def add(k, v):
        out.append("%s=%s" % (k, _fmt(v)))

    add("name", name)
    add("self", self_path)
    add("slice", slice_path)
    add("slice_bytes", os.path.getsize(slice_path) if os.path.exists(slice_path) else 0)
    add("loaded", trace.loaded)
    add("returned", trace.returned)
    add("faulted", trace.faulted)
    add("calls", len(trace.calls))
    add("rejected", trace.rejected)
    add("stream_len", len(trace.raw_bytes))
    add("stream", esc(trace.text))

    if image is not None:
        add("img_base", "0x%x" % image.img_base)
        add("img_limit", "0x%x" % image.img_limit)
        add("stk_base", "0x%x" % image.stk_base)
        add("stk_limit", "0x%x" % image.stk_limit)
        add("entry", "0x%x" % (image.load_base + image.entry_off))
    else:
        for k in ("img_base", "img_limit", "stk_base", "stk_limit", "entry"):
            add(k, "")

    bad = trace.bad_pointers()
    add("bad_pointers", len(bad))
    add("bad_detail", esc("; ".join("0x%016x" % c.addr for c in bad[:8])))

    if expect is not None:
        ok, detail = expect.check_calls(trace)
        add("calls_ok", ok)
        add("calls_detail", esc(detail))
        ok, detail = expect.check_stream(trace)
        add("stream_ok", ok)
        add("stream_detail", esc(detail))
    else:
        add("calls_ok", "")
        add("calls_detail", "no expectation is registered for this program")
        add("stream_ok", "")
        add("stream_detail", "")

    if name == "t_dims":
        dw, dh, ok, detail = check_dims_sane(trace)
        add("dims_w", dw if dw is not None else "")
        add("dims_h", dh if dh is not None else "")
        add("dims_ok", ok)
        add("dims_detail", esc(detail))
    else:
        dw, dh = check_dims(trace)
        add("dims_w", dw if dw is not None else "")
        add("dims_h", dh if dh is not None else "")
        add("dims_ok", "")
        add("dims_detail", "")

    # -- framebuffer ------------------------------------------------------
    mode = opts.get("screen", "none")
    shot = opts.get("screen_file", "")
    add("screen_mode", mode)
    add("screen_file", shot)

    if mode == "none" or not shot or not os.path.exists(shot):
        for k in SCREEN_BLANK:
            add(k, "")
        print("\n".join(out))
        return 0

    try:
        w, h, data = read_ppm(shot)
    except Exception as exc:                         # noqa: BLE001 - reported
        add("screen_detail", esc("cannot read screendump: %s" % exc))
        for k in SCREEN_BLANK:
            if k != "screen_detail":
                add(k, "")
        print("\n".join(out))
        return 0

    add("screen_w", w)
    add("screen_h", h)
    add("screen_pixels", w * h)

    if mode == "dims":
        match = dw is not None and dh is not None and dw == w and dh == h
        add("screen_dims_match", match)
        add("screen_ok", match)
        add("screen_detail", "gfx_width/gfx_height reported %sx%s, the "
                             "screendump is %dx%d" % (dw, dh, w, h))
    else:
        bg = tuple(int(v) for v in opts["bg"].split(","))
        expect_px = [(opts["text"], int(opts["x"]), int(opts["y"]),
                      int(opts["scale"]),
                      tuple(int(v) for v in opts["fg"].split(",")))]
        rep = screen_report(w, h, data, bg, expect_px)
        # A full-screen fill must really cover the screen. 99% leaves room for
        # the glyphs themselves without letting a fill that only did part of the
        # job pass.
        bg_ok = rep["bg_frac"] >= 0.99
        # If the program reported its own idea of the framebuffer geometry, it
        # has to match what the card actually gave us.
        dims_match = "" if dw is None else (dw == w and dh == h)
        ok = (bg_ok and rep["missing_px"] == 0 and rep["extra_px"] == 0
              and rep["unexpected_colours"] == 0
              and dims_match is not False)
        add("screen_bg_px", rep["bg_px"])
        add("screen_bg_frac", "%.6f" % rep["bg_frac"])
        add("screen_bg_ok", bg_ok)
        add("screen_lit_px", rep["lit_px"])
        add("screen_lit_bbox", rep["lit_bbox"])
        add("screen_lit_colours", rep["lit_colours"])
        add("screen_expected_px", rep["expected_px"])
        add("screen_missing_px", rep["missing_px"])
        add("screen_extra_px", rep["extra_px"])
        add("screen_unexpected_colours", rep["unexpected_colours"])
        add("screen_dims_match", dims_match)
        add("screen_ok", ok)
        add("screen_detail",
            "%d of %d px are the fill colour, %d lit (expected %d), "
            "%d missing, %d extra, %d unexpected colour(s), bbox %s [%s]%s"
            % (rep["bg_px"], rep["pixels"], rep["lit_px"], rep["expected_px"],
               rep["missing_px"], rep["extra_px"], rep["unexpected_colours"],
               rep["lit_bbox"], rep["lit_colours"],
               "" if dims_match is not False
               else "; the program said %sx%s" % (dw, dh)))

    print("\n".join(out))
    return 0


def cmd_stream(opts, pos):
    image = load_image(pos[1]) if len(pos) > 1 else None
    traces = parse(read_slice(pos[0]), image)
    sys.stdout.write(traces[0].text if traces else "")
    return 0


def cmd_trace(opts, pos):
    image = load_image(pos[1]) if len(pos) > 1 else None
    traces = parse(read_slice(pos[0]), image)
    if not traces:
        print("no exec trace found in %s" % pos[0])
        return 1
    for i, t in enumerate(traces):
        print("=== trace %d: loaded=%s returned=%s faulted=%s calls=%d rejected=%d"
              % (i, t.loaded, t.returned, t.faulted, len(t.calls), t.rejected))
        if image is not None:
            print("  windows : %r" % image)
        print(t.dump())
        print("  stream: %s" % esc(t.text))
        bad = t.bad_pointers()
        if bad:
            print("  %d accepted pointer(s) outside image+stack:" % len(bad))
            for c in bad[:8]:
                print("    0x%016x" % c.addr)
    return 0


USAGE = """usage:
  selfassert.py facts  <slice> <name> <file.self>
                       [--screen=dims|glyphs|none] [--screen_file=FILE]
                       [--bg=R,G,B] [--fg=R,G,B] [--text=S] [--x=N] [--y=N]
                       [--scale=N]
  selfassert.py stream <slice> [<file.self>]
  selfassert.py trace  <slice> [<file.self>]
"""


def main(argv):
    if len(argv) < 2:
        sys.stderr.write(USAGE)
        return 2
    cmd = argv[1]
    opts, pos = _opts(argv[2:])
    # The chunked copy of t_puts.c's kPayload is the whole point of that probe,
    # so a drift between the two is a harness bug, not an OS bug. Say so loudly
    # rather than quietly asserting something weaker than intended.
    if "".join(T_CHUNKS) != T_PAYLOAD:
        sys.stderr.write("selfassert: T_CHUNKS does not concatenate back to "
                         "T_PAYLOAD; userland/t_puts.c and this file disagree\n")
        return 3
    if cmd == "facts" and len(pos) >= 3:
        return cmd_facts(opts, pos)
    if cmd == "stream" and len(pos) >= 1:
        return cmd_stream(opts, pos)
    if cmd == "trace" and len(pos) >= 1:
        return cmd_trace(opts, pos)
    sys.stderr.write(USAGE)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))