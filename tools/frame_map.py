"""Turn a frame inventory (observe.ps1 -Inventory) into a Markdown map of X4's render passes.

Usage: frame_map.py <capture directory or events.jsonl> [--output docs/MULTIVIEW_FRAME_MAP.md]
The class column is a proposal for multiview stereo (docs/MULTIVIEW_PLAN.md):
  shared   depth-only pass (shadow maps)
  face     draws into one layer of an image that already has layers (cube probes)
  per eye  everything else
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import sys

FORMATS = {9: 'R8', 16: 'RG8', 37: 'RGBA8', 43: 'RGBA8s', 44: 'BGRA8', 50: 'BGRA8s', 64: 'A2BGR10', 70: 'R16', 76: 'R16F',
           77: 'RG16', 83: 'RG16F', 91: 'RGBA16', 97: 'RGBA16F', 98: 'R32U', 100: 'R32F', 103: 'RG32F', 109: 'RGBA32F',
           122: 'R11G11B10F', 124: 'D16', 126: 'D32F', 129: 'D24S8', 130: 'D32FS8', 13: 'R8U', 74: 'R16U'}
DEPTH = range(124, 131)
PRESENT_LAYOUT = 1000001002
TRANSFERS = ('copy', 'blit', 'resolve', 'clear_color', 'clear_depth', 'upload', 'readback')


def span(packed):
    count = packed & 0xffffffff
    return f"{packed >> 32}+{'all' if count == 0xffffffff else count}"


class Inventory:
    """Events in order, so that a reused handle means its newest object."""

    def __init__(self, events):
        self.images, self.views, self.passes, self.buffers = {}, {}, {}, {}
        self.frames, self.layouts, self.memory, self.summary = [], [], Counter(), {}
        self.device, self.swapchain, self.copies = {}, {}, False
        for e in events:
            kind = e['event']
            if kind == 'image': self.images[e['image']] = e
            elif kind == 'image_view': self.views[e['view']] = {**e, 'of': self.images.get(e['image'])}
            elif kind == 'render_pass': self.passes[e['pass']] = e
            elif kind == 'framebuffer':
                self.buffers[e['framebuffer']] = {**e, 'resolved': [self.views.get(v) for v in e['views']]}
            elif kind == 'frame': self.frames.append(self.describe(e))
            elif kind == 'inventory_descriptor_layout': self.layouts.append(e['bindings'])
            elif kind == 'memory': self.memory[(e['bytes'], e['dedicated'])] += 1
            elif kind == 'inventory_summary': self.summary = e
            elif kind == 'device_features': self.device = e
            elif kind == 'inventory_swapchain': self.swapchain = e
            elif kind == 'descriptor_copies_used': self.copies = True

    def image_name(self, image):
        i = self.images.get(image)
        return f"{FORMATS.get(i['format'], i['format'])} {i['width']}x{i['height']}" if i else ('-' if not image else 'other image')

    def describe(self, frame):
        rows, other = [], Counter()
        for kind, draws, *v in frame['commands']:
            if kind == 'pass':
                p, b = self.passes.get(v[0]), self.buffers.get(v[1])
                if not p or not b:
                    rows.append((kind, f'{v[2] >> 32}x{v[2] & 0xffffffff}', 'created before the recording', draws, '?'))
                    continue
                colors = {a for s in p['subpasses'] for a in s['color'] if a >= 0}
                layered = any(r and r['of'] and r['of']['layers'] > 1 for r in b['resolved'])
                name = 'shared' if not colors else 'face' if layered else 'per eye'
                targets = ' '.join(FORMATS.get(a['format'], str(a['format'])) for a in p['attachments'])
                inputs = sum(len(s['input']) for s in p['subpasses'])
                notes = [f"{len(p['subpasses'])} subpasses"] if len(p['subpasses']) > 1 else []
                notes += [f'{inputs} inputs'] if inputs else []
                notes += ['present'] if any(a['final'] == PRESENT_LAYOUT for a in p['attachments']) else []
                notes += ['MSAA'] if any(a['samples'] > 1 for a in p['attachments']) else []
                rows.append((kind, f"{b['width']}x{b['height']}", targets + (f" ({', '.join(notes)})" if notes else ''), draws, name))
            elif kind == 'pass_dynamic': rows.append((kind, f'{v[2] >> 32}x{v[2] & 0xffffffff}', f'{v[3]} colors', draws, '?'))
            elif kind == 'dispatch': rows.append((kind, f'{v[1]}x{v[2]}x{v[3]}', f'pipeline {v[0]:x}', 0, 'compute'))
            elif kind in TRANSFERS:
                rows.append((kind, f'{v[4]} regions', f'{self.image_name(v[0])} [{span(v[2])}] to {self.image_name(v[1])} [{span(v[3])}]', 0, 'transfer'))
            elif kind == 'barrier': other[f'layers {span(v[1])}'] += 1
            elif kind != 'end': other[kind] += 1
        return {'present': frame['present'], 'rows': rows, 'other': other}


def merged(rows):
    """Consecutive equal rows as one, with their count and total draws."""
    out = []
    for r in rows:
        if out and out[-1][0][:3] == r[:3] and out[-1][0][4] == r[4]: out[-1][1] += 1; out[-1][2] += r[3]
        else: out.append([r, 1, r[3]])
    return out


def report(inv):
    d = inv.device
    yield '# X4 frame map\n'
    yield 'Made by `tools/frame_map.py` from an `observe.ps1 -Inventory` run.\n'
    yield '## Device and resources\n'
    yield f"- Multiview: supported {d.get('multiview_supported')}, up to {d.get('max_views')} views; enabled by X4: {d.get('multiview_enabled')} (-1 = not in its chain)."
    yield f"- Device feature chain (sType): {d.get('chain')}"
    s = inv.swapchain
    yield f"- Swapchain: {s.get('width')}x{s.get('height')}, {s.get('layers')} layer(s), at least {s.get('min_images')} images, present mode {s.get('present_mode')}."
    for bindings in inv.layouts:
        tables = [b for b in bindings if b['count'] > 64]
        if tables: yield '- Texture tables: ' + ', '.join(f"binding {b['binding']} type {b['type']} count {b['count']}" for b in tables)
    entries = Counter()
    for e in inv.summary.get('descriptor_entries', []): entries[e['binding'], e['type']] = max(entries[e['binding'], e['type']], e['entries'])
    yield '- Highest table entry written: ' + (', '.join(f'binding {b} type {t}: {n}' for (b, t), n in sorted(entries.items())) or 'none')
    yield f'- vkUpdateDescriptorSets copies used: {inv.copies}'
    blocks = sorted(((n, size, dedicated) for (size, dedicated), n in inv.memory.items()), reverse=True)[:8]
    yield '- Memory allocations from 1 MiB: ' + ', '.join(f"{n} x {size/2**20:.1f} MiB{' dedicated' if dedicated else ''}" for n, size, dedicated in blocks)
    layered = Counter((i['width'], i['height'], i['layers'], i['format'], i['flags']) for i in inv.images.values() if i['layers'] > 1)
    yield '- Attachment or storage images with layers: ' + (', '.join(f'{n} x {FORMATS.get(f, f)} {w}x{h} layers {l} flags {g}' for (w, h, l, f, g), n in layered.items()) or 'none')
    both, face = set(), set()
    for b in inv.buffers.values():
        hit = any(r and r['of'] and r['of']['layers'] > 1 for r in b['resolved'])
        (face if hit else both).add(b['pass'])
    yield f'- Render passes used with both plain and layered targets: {len(both & face)} (each needs a single-view and a two-view version).\n'
    for f in inv.frames:
        rows = merged(f['rows'])
        classes = Counter(r[0][4] for r in rows for _ in range(r[1]))
        yield f"## Frame at present {f['present']}\n"
        yield ', '.join(f'{n} {c}' for c, n in classes.most_common()) + '.\n'
        yield '| # | Command | Size | Targets | Draws | Class |\n|---|---|---|---|---|---|'
        for i, (r, n, draws) in enumerate(rows): yield f"| {i} | {r[0]}{f' x{n}' if n > 1 else ''} | {r[1]} | {r[2]} | {draws or ''} | {r[4]} |"
        yield '\nOther: ' + (', '.join(f'{k}: {n}' for k, n in f['other'].most_common()) or 'none') + '\n'


def load(path):
    path = path/'events.jsonl' if path.is_dir() else path
    events = []
    for line in path.read_text(encoding='utf-8').splitlines():
        try: events.append(json.loads(line))
        except ValueError: pass  # the last line of a running or killed game
    return events


def self_test():
    wide = 100 << 32 | 50
    def scene(layers, formats, colors):
        return [{'event': 'image', 'image': 1, 'format': formats[0], 'width': 100, 'height': 50, 'layers': layers, 'flags': 0},
                {'event': 'image_view', 'view': 2, 'image': 1},
                {'event': 'render_pass', 'pass': 3, 'attachments': [{'format': f, 'samples': 1, 'final': 0} for f in formats],
                 'subpasses': [{'color': colors, 'input': []}]},
                {'event': 'framebuffer', 'framebuffer': 4, 'pass': 3, 'views': [2], 'width': 100, 'height': 50},
                {'event': 'frame', 'present': 1, 'commands': [['pass', 5, 3, 4, wide, 0, 0, 0], ['end', 0] + [0]*6]}]
    for events, expected in ((scene(1, [97], [0]), 'per eye'), (scene(6, [97], [0]), 'face'), (scene(1, [126], []), 'shared')):
        inventory = Inventory(events)
        assert inventory.frames[0]['rows'][0][4] == expected, (inventory.frames, expected)
        assert '100x50' in '\n'.join(report(inventory))
    print('frame_map self-test passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('capture', type=Path, nargs='?')
    parser.add_argument('--output', type=Path)
    parser.add_argument('--self-test', action='store_true')
    args = parser.parse_args()
    if args.self_test: return self_test()
    if not args.capture: parser.error('capture is required')
    text = '\n'.join(report(Inventory(load(args.capture)))) + '\n'
    if args.output: args.output.write_text(text, encoding='utf-8')
    else: sys.stdout.reconfigure(encoding='utf-8'); print(text)


if __name__ == '__main__':
    main()
