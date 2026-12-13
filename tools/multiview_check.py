"""Checks the eye distance of native stereo (stereo=2) in a running X4, against X4's own camera.

The right eye of a frame must look exactly like the left eye of a frame whose head is one eye
distance further right: X4 itself moved the second camera. Needs X4 in VR mode (the headset may lie
on the desk) with a save loaded and paused in the cockpit, so that nothing moves. Cursor out of the
picture. The worst tenth of the tiles does not count: reflections and glass use X4's camera (the
left eye) for both eyes, so they are a bit off in the right one. It does hide an error in one small place: look at the pictures too.

    python tools/multiview_check.py            # the running X4; restores stereo.txt afterwards
    python tools/multiview_check.py --self-test
"""
import argparse
import json
import random
import sys
import time
from pathlib import Path

CAPTURES = Path(__file__).resolve().parents[1]/'reports'/'captures'
TILES = 16
STEP = 4  # every 4th pixel in both directions is enough, and plain Python stays fast


def dump(timeout=20):
    """The two submitted eye images as rows of luminance, without the black border."""
    info = CAPTURES/'eye-dump.txt'
    info.unlink(missing_ok=True)
    (CAPTURES/'dump.txt').write_text('')
    end = time.time()+timeout
    while not info.exists():
        if time.time() > end:
            raise SystemExit('no eye images: is X4 running in VR mode with a save loaded?')
        time.sleep(0.05)
    time.sleep(0.2)
    width, height, _, left, top = (int(v) for v in info.read_text().split()[:5])
    return [rows((CAPTURES/f'eye-{eye}.raw').read_bytes(), width, height, left, top) for eye in range(2)]


def rows(raw, width, height, left=0, top=0):
    out = []
    for y in range(top, height-top, STEP):
        line = raw[(y*width+left)*4:(y*width+width-left)*4]
        out.append([a+b+c for a, b, c in zip(line[0::4*STEP], line[1::4*STEP], line[2::4*STEP])])
    return out


def compare(a, b):
    """Per tile, in grey levels of 255: mean absolute difference and one-sided difference. Each as the
    value that nine tenths of the tiles stay below."""
    height, width = len(a), len(a[0])
    tiles = [[0, 0, 0] for _ in range(TILES*TILES)]
    for y, (p, q) in enumerate(zip(a, b)):
        for x, (u, v) in enumerate(zip(p, q)):
            tile = tiles[y*TILES//height*TILES + x*TILES//width]
            tile[0] += abs(v-u)
            tile[1] += v-u
            tile[2] += 1
    at = len(tiles)*9//10
    return sorted(d/3/n for d, _, n in tiles)[at], sorted(abs(s)/3/n for _, s, n in tiles)[at]


def verdict(noise, moved, apart):
    """noise: the same view twice; moved: our right eye against X4's camera; apart: left against right."""
    if apart[0] < 2*noise[0]+0.2:
        return 'UNCLEAR: both eyes look almost the same; go near something, e.g. the cockpit frame'
    if noise[0] > apart[0]/3:
        return 'UNCLEAR: the picture moves; pause the game'
    ok = moved[0] < 2*noise[0]+0.15*apart[0] and moved[1] < 2*noise[1]+1
    return 'OK: the right eye matches X4\'s own camera' if ok else 'WRONG: the right eye differs from X4\'s own camera'


def eye_distance():
    captures = sorted(CAPTURES.glob('process-*/events.jsonl'), key=lambda p: p.stat().st_mtime)
    for line in captures[-1].read_text(encoding='utf-8').splitlines() if captures else []:
        if '"multiview_eyes"' in line:
            return json.loads(line)['apart']
    raise SystemExit('the newest X4 run does not use stereo=2')


def check():
    apart = eye_distance()
    settings = CAPTURES/'stereo.txt'
    before = settings.read_bytes()
    keep = [line for line in before.decode().splitlines() if not line.startswith('synth')]

    def at(x):
        settings.write_text('\n'.join(keep+['synth=1', f'synth_base={x:.5f} 0 0 0 0 0', 'synth_alt=0 0 0 0 0 0', '']))
        time.sleep(2)
        return dump()
    try:
        here, again, right = at(0), at(0), at(apart)
    finally:
        settings.write_bytes(before)
    results = dict(noise=compare(here[0], again[0]), moved=compare(here[1], right[0]), apart=compare(here[0], here[1]))
    print(f'eye distance {1000*apart:.1f} mm; difference and one-sided difference (grey levels):')
    for name, text in (('noise', 'same view twice'), ('apart', 'left eye against right eye'), ('moved', 'right eye against X4\'s camera')):
        print(f'  {text:32} {results[name][0]:7.3f} {results[name][1]:7.3f}')
    result = verdict(**results)
    print(result)
    return 0 if result.startswith('OK') else 1


def self_test():
    random.seed(1)
    width, height = 256, 128
    scene = [[random.randrange(256) for _ in range(width//8+20)] for _ in range(height)]

    def view(shift, light=1.0):
        raw = bytearray()
        for y in range(height):
            for x in range(width):
                raw += bytes([int(light*scene[y//8][(x+shift)//8])])*3 + b'\xff'
        return rows(bytes(raw), width, height)
    left, right = view(0), view(12)
    def judge(ours, left=left):
        return verdict(compare(left, left), compare(ours, right), compare(left, ours))
    assert judge(right).startswith('OK')
    assert judge(view(6)).startswith('WRONG')         # half the eye distance
    assert judge(view(12, 0.8)).startswith('WRONG')   # right eye too dark
    assert judge(left).startswith('UNCLEAR')          # no eye distance at all
    hud = [row[:] for row in right]
    for row in hud[:len(hud)//4]:
        row[:len(row)//4] = [0]*(len(row)//4)
    assert judge(hud).startswith('OK')                # an error in one small place
    print('self-test passed')
    return 0


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--self-test', action='store_true')
    sys.exit(self_test() if parser.parse_args().self_test else check())
