#!/usr/bin/env python3
"""Generate tools/emulator/ts1c.mesh.gz, the shapes of the station and the iron that the emulator's page shows
(tools/emulator/scene.js).

  python3 tools/emulator/mesh.py

They come from the component card miniware-ts1c on the owner's hammerola hub, its view of the iron standing in the
dock at the revision below, without the plug that view keeps room for. The hub's address and the token are HUB_URL and
EDIT_TOKEN of ~/.config/hammerola/env.

The file, gzipped: the length of the header, uint32; the header, JSON padded with spaces to a whole 4 bytes; then every
part's positions (int16 x, y, z in steps of `step` mm), every part's triangles (uint16 indices) and every part's
normals (int8 x, y, z, 127 for 1), the parts in the header's order, all little-endian. The dock's parts are in the
dock's frame and the iron's, pen-*, in the iron's own; `docked` is where the iron stands in the dock: its origin and
its turn, a quaternion x, y, z, w.
"""

import gzip
import json
import os
import struct
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'ts1c.mesh.gz')
HUB_ENV = os.path.expanduser('~/.config/hammerola/env')
PROJECT = 'b69d6d8af791'
REVISION = '8c84af27e1fefc3b73e66da34dd7d244a4bb3660'
VIEW = 'pen-in-dock'
LEFT_OUT = 'dock-usb_c_plug'
STEP = 1 / 160                       # mm: int16 then reaches 204 mm, past the iron's 193


def download():
    env = dict(line.strip().split('=', 1) for line in open(HUB_ENV) if '=' in line)
    url = '%s/project/%s/%s/%s.json' % (env['HUB_URL'].rstrip('/'), PROJECT, REVISION, VIEW)
    request = urllib.request.Request(url, headers={'X-Hammerola-Token': env['EDIT_TOKEN']})
    with urllib.request.urlopen(request) as reply:
        return json.load(reply)


def pack(code, values):
    return struct.pack('<%d%s' % (len(values), code), *values)


def main():
    parts = [p for p in download()['parts'] if p['name'] != LEFT_OUT]
    docked = next(p['loc'] for p in parts if p['name'] == 'pen-shell')
    header = {'step': STEP, 'docked': docked, 'parts': []}
    positions, triangles, normals = b'', b'', b''
    for p in parts:
        shape = p['shape']
        header['parts'].append({'name': p['name'], 'vertices': len(shape['vertices']) // 3,
                                'indices': len(shape['triangles'])})
        positions += pack('h', [round(v / STEP) for v in shape['vertices']])
        triangles += pack('H', shape['triangles'])
        normals += pack('b', [round(v * 127) for v in shape['normals']])
    head = json.dumps(header, separators=(',', ':')).encode()
    head += b' ' * (-len(head) % 4)
    with open(OUT, 'wb') as f:
        f.write(gzip.compress(struct.pack('<I', len(head)) + head + positions + triangles + normals, 9, mtime=0))
    print('%s: %d parts, %d triangles, %d bytes' % (OUT, len(parts), len(triangles) // 6, os.path.getsize(OUT)))


if __name__ == '__main__':
    main()
