#!/usr/bin/env python3
"""Compile a game's GLSL ES shaders for the Wii U at build time.

wkgl (the kit's OpenGL ES layer) does not compile GLSL on the console. When a
game links a program, wkgl hashes the two source strings and loads
shaders/<hash>.gsh from the game's content. This script produces those files.

  wkgl_shaders.py --compiler glslcompiler --out DIR [--pair VS_NAME:FS_NAME ...]
                  [--file-pair a.vert:b.frag ...] SOURCE.cpp ...

SOURCE files are scanned for C++ raw string literals `NAME = R"( ... )"`.
Without --pair, every VS_x is paired with FS_x. --file-pair takes shader text
from files (e.g. the ones wkgl dumps for sources it could not find).

Each vertex shader gets one addition before it is compiled: a `wkgl_clip`
uniform that wkgl uses to flip Y when drawing into a framebuffer object, so
render-to-texture results have OpenGL's orientation. The hash is always of the
original, unmodified text.
"""
import argparse, os, re, subprocess, sys, tempfile

RAW = re.compile(r'(\w+)\s*=\s*R"(\w*)\((.*?)\)\2"', re.S)


def fnv1a64(*parts):
    h = 0xCBF29CE484222325
    for i, p in enumerate(parts):
        if i:
            h = ((h ^ 0) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF  # a zero byte between the two sources
        for b in p:
            h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def patch_vertex(src):
    lines = src.split('\n')
    at = 0
    for i, l in enumerate(lines):
        s = l.strip()
        if s.startswith('#version') or s.startswith('precision') or s.startswith('#extension'):
            at = i + 1
    lines.insert(at, 'uniform vec4 wkgl_clip;')
    out = '\n'.join(lines)
    end = out.rfind('}')
    if end < 0:
        sys.exit('vertex shader has no closing brace')
    return out[:end] + ' gl_Position.y *= wkgl_clip.x; ' + out[end:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--compiler', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--pair', action='append', default=[])
    ap.add_argument('--file-pair', action='append', default=[])
    ap.add_argument('--override', help='debugging: a folder whose NAME.vert / NAME.frag replace the text of the '
                    'literal NAME when compiling (the hash stays that of the original, so the game still finds it)')
    ap.add_argument('sources', nargs='*')
    a = ap.parse_args()

    named = {}
    for path in a.sources:
        with open(path, encoding='utf-8') as f:
            for m in RAW.finditer(f.read()):
                named[m.group(1)] = m.group(3)

    jobs = []  # (label, vertex text, fragment text)
    pairs = a.pair or [f'{n}:FS_{n[3:]}' for n in sorted(named) if n.startswith('VS_') and f'FS_{n[3:]}' in named]
    for p in pairs:
        v, f = p.split(':')
        if v not in named or f not in named:
            sys.exit(f'shader pair {p}: no raw string literal with that name in the given sources')
        jobs.append((p, named[v], named[f], v, f))
    for p in a.file_pair:
        v, f = p.split(':')
        jobs.append((p, open(v, encoding='utf-8').read(), open(f, encoding='utf-8').read(), None, None))
    if not jobs:
        sys.exit('no shader pairs found')

    os.makedirs(a.out, exist_ok=True)
    index = []
    with tempfile.TemporaryDirectory() as tmp:
        for label, vs, fs, vname, fname in jobs:
            h = fnv1a64(vs.encode(), fs.encode())
            if a.override:
                for name, ext in ((vname, 'vert'), (fname, 'frag')):
                    alt = os.path.join(a.override, f'{name}.{ext}') if name else None
                    if alt and os.path.exists(alt):
                        print(f'wkgl shader OVERRIDE {alt}')
                        if ext == 'vert': vs = open(alt, encoding='utf-8').read()
                        else: fs = open(alt, encoding='utf-8').read()
            out = os.path.join(a.out, f'{h:016x}.gsh')
            vp, fp = os.path.join(tmp, 'v.vert'), os.path.join(tmp, 'f.frag')
            open(vp, 'w', encoding='utf-8').write(patch_vertex(vs))
            open(fp, 'w', encoding='utf-8').write(fs)
            r = subprocess.run([a.compiler, '-vs', vp, '-ps', fp, '-o', out, '--uniform-mode', 'register'],
                               capture_output=True, text=True)
            if r.returncode != 0 or not os.path.exists(out):
                sys.exit(f'shader pair {label} failed to compile:\n{r.stdout}{r.stderr}')
            index.append(f'{h:016x} {label}')
            print(f'wkgl shader {h:016x}.gsh  {label}')
    open(os.path.join(a.out, 'index.txt'), 'w').write('\n'.join(index) + '\n')


if __name__ == '__main__':
    main()
