#!/usr/bin/env python3
"""
stac.py - StrangeOS Super Animation Compiler
Compiles a simple .stas source (or built-in generators) into precompiled .sta.

Format (little-endian):
  0x00  char[8]   magic = "STANIM1\0"
  0x08  u32       version = 1
  0x0C  u32       type (1 = paper_fold_reveal_login)
  0x10  u32       duration_ms
  0x14  u32       flags (bit0=has_2d, bit1=has_physics_params, bit2=has_3d_hint)
  0x18  u32       frame_count
  0x1C  u32       reserved
  0x20  frame[frame_count] entries, each 16 bytes:
        u32 t_ms          (timestamp in ms, 0..duration)
        i32 fold_permille (0..1000 reveal progress / fold-open amount)
        i32 crease_permille (shadow/crease intensity 0..1000)
        i32 bend_permille   (pseudo-3d bend amount 0..1000, physics hint)
"""
import argparse, struct, math, json, os, sys

MAGIC = b"STANIM1\x00"
VERSION = 1
TYPE_PAPER_FOLD_REVEAL_LOGIN = 1

FLAG_HAS_2D = 1
FLAG_HAS_PHYSICS = 2
FLAG_HAS_3D_HINT = 4


def ease_out_cubic(t):
    # t in [0,1]
    return 1 - pow(1 - t, 3)

def ease_in_out_sine(t):
    return -(math.cos(math.pi * t) - 1) / 2

def gen_paper_fold_login(duration_ms=500, frames=36):
    out = []
    for i in range(frames):
        t = i / (frames - 1) if frames > 1 else 1.0
        t_ms = int(round(t * duration_ms))
        # Page-flip curve: page turns from side with bend/crease (book flip feel)
        p = ease_in_out_sine(t)
        # slight physics settle near end
        settle = 1.0 - 0.04 * math.sin(math.pi * t) * (1.0 - t)
        fold = max(0.0, min(1.0, p * settle))
        # crease strongest mid-flip
        crease = max(0.0, min(1.0, math.sin(math.pi * max(0.0, min(1.0, t*1.05)))))
        # bend pronounced during turn, eases as page opens flat
        bend = max(0.0, min(1.0, (math.sin(math.pi * t) ** 0.9) * (0.85 + 0.15*(1.0-fold))))
        out.append((t_ms, int(round(fold*1000)), int(round(crease*1000)), int(round(bend*1000))))
    return out


def write_sta(path, anim_type, duration_ms, frames, flags):
    with open(path, 'wb') as f:
        f.write(MAGIC)
        f.write(struct.pack('<IIIIII', VERSION, anim_type, duration_ms, flags, len(frames), 0))
        for t_ms, fold, crease, bend in frames:
            f.write(struct.pack('<Iiii', t_ms, fold, crease, bend))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('output', help='Output .sta file')
    ap.add_argument('--builtin', default='paper_fold_login', help='Builtin generator (paper_fold_login)')
    ap.add_argument('--duration', type=int, default=500)
    ap.add_argument('--frames', type=int, default=30)
    ap.add_argument('--source', help='Optional .stas JSON source')
    args = ap.parse_args()

    if args.source:
        with open(args.source, 'r', encoding='utf-8') as f:
            src = json.load(f)
        typ = src.get('type', 'paper_fold_reveal_login')
        anim_type = TYPE_PAPER_FOLD_REVEAL_LOGIN if typ == 'paper_fold_reveal_login' else int(src.get('type_id', 1))
        duration = int(src.get('duration_ms', args.duration))
        fr = src.get('frames')
        if fr:
            frames = [(int(x.get('t_ms',0)), int(x.get('fold',0)), int(x.get('crease',0)), int(x.get('bend',0))) for x in fr]
        else:
            frames = gen_paper_fold_login(duration, int(src.get('frame_count', args.frames)))
    else:
        if args.builtin != 'paper_fold_login':
            print('unknown builtin', args.builtin, file=sys.stderr); return 2
        anim_type = TYPE_PAPER_FOLD_REVEAL_LOGIN
        duration = args.duration
        frames = gen_paper_fold_login(duration, args.frames)

    flags = FLAG_HAS_2D | FLAG_HAS_PHYSICS | FLAG_HAS_3D_HINT
    os.makedirs(os.path.dirname(args.output) or '.', exist_ok=True)
    write_sta(args.output, anim_type, duration, frames, flags)
    print(f'stac: wrote {args.output} ({len(frames)} frames, {duration}ms)')

if __name__ == '__main__':
    sys.exit(main() or 0)
