#!/usr/bin/env python3
"""Build the shared, data-only sphere, panel sockets and moving ear caps."""
import json
import math
from pathlib import Path

COLS, ROWS = 80, 20
ROTATION = 98  # travel around the tangent at the upper edge of each cap
SHELL = '#bfdc77'


def surface(theta, lat, radius=1):
    return [radius * math.sin(theta) * math.cos(lat),
            -radius * math.cos(theta) * math.cos(lat), radius * math.sin(lat)]


def seam(theta):
    # A shallow symmetrical arch across the face, fading softly onto the back.
    front = math.cos(theta)
    return -.07 + .29 * max(0, front)**3 - .085 * math.sin(theta)**2 + .075 * min(0, front)**2


def point(u, v, upper, radius):
    t = u * math.tau / COLS
    mid = seam(t) + (.006 if upper else -.006)
    lo, hi = (mid, math.pi/2) if upper else (-math.pi/2, mid)
    return surface(t, lo + (hi - lo) * v / ROWS, radius)


def part(name, bone, color, vertices, triangles, **material):
    return dict(name=name, bone=bone, color=color, **material,
                vertices=[[round(v, 5) for v in p] for p in vertices], triangles=triangles)


def connect(tris, a, b):
    """Join two CCW loops: a is the outer and b the inner loop."""
    for i in range(len(a)):
        j = (i + 1) % len(a)
        tris.extend(((a[i], a[j], b[j]), (a[i], b[j], b[i])))


def shell_section(upper, windows):
    vertices = [point(x, y, upper, 1) for y in range(ROWS + 1) for x in range(COLS)]
    tris = []
    for y in range(ROWS):
        for x in range(COLS):
            if any(x0 <= x < x1 and y0 <= y < y1 for x0, x1, y0, y1 in windows):
                continue
            a, b = y * COLS + x, y * COLS + (x + 1) % COLS
            tris.extend(((a, b, b + COLS), (a, b + COLS, a + COLS)))
    for x0, x1, y0, y1 in windows:
        frame = ([(x, y0) for x in range(x0, x1)] + [(x1, y) for y in range(y0, y1)] +
                 [(x, y1) for x in range(x1, x0, -1)] + [(x0, y) for y in range(y1, y0, -1)])
        yield frame, [y * COLS + x for x, y in frame], vertices, tris


def window(upper, name, bone, box, frame, outer, body_vertices, body_tris):
    x0, x1, y0, y1 = box
    cx, cy = (x0+x1)/2, (y0+y1)/2
    wx, wy = (x1-x0)/2, (y1-y0)/2
    angles = [math.atan2((y-cy)/wy, (x-cx)/wx) for x, y in frame]

    def ring(factor, radius):
        return [point(cx + wx*factor*math.cos(a), cy + wy*factor*math.sin(a), upper, radius) for a in angles]

    def append(vertices, loop):
        start = len(vertices)
        vertices.extend(loop)
        return range(start, len(vertices))

    socket = append(body_vertices, ring(.95, 1))
    connect(body_tris, outer, socket)
    socket_vertices, socket_tris = [], []
    outer = append(socket_vertices, ring(.95, 1))
    edge = append(socket_vertices, ring(.885, .985))
    connect(socket_tris, outer, edge)
    inner = append(socket_vertices, ring(.79, .884))
    connect(socket_tris, edge, inner)
    yield part(name + ' / recessed rim', 'body', '#626830', socket_vertices, socket_tris)

    # An inset well is exposed when an ear swings out. The lower covers share
    # the same geometry but are weighted to the body, so they never open.
    well_vertices, well_tris = ring(.79, .884), []
    center = append(well_vertices, [point(cx, cy, upper, .879)])[0]
    for i in range(center):
        well_tris.append((i, (i+1) % center, center))
    if upper:
        yield part(name + ' / socket', 'body', '#9a4d55', well_vertices, well_tris)

    cap_vertices, cap_tris = [], []
    outer = append(cap_vertices, ring(.899, .999))
    for s in (.68, .39):
        inner = append(cap_vertices, ring(s, .999))
        connect(cap_tris, outer, inner)
        outer = inner
    center = append(cap_vertices, [point(cx, cy, upper, .999)])[0]
    cap_tris.extend((i, outer[(j+1) % len(outer)], center) for j, i in enumerate(outer))
    yield part(name + ' / cap', bone, SHELL, cap_vertices, cap_tris)
    if upper:
        # A beveled edge and warm-colored inner face give the ear thickness.
        v, t = [], []
        outer = append(v, ring(.899, .999))
        inner = append(v, ring(.87, .961))
        connect(t, outer, inner)
        yield part(name + ' / bevel', bone, '#8f9a4b', v, [tuple(reversed(face)) for face in t], flat=True)
        v, t = [], []
        outer = append(v, ring(.87, .961))
        center = append(v, [point(cx, cy, upper, .955)])[0]
        t.extend((i, center, outer[(j+1) % len(outer)]) for j, i in enumerate(outer))
        yield part(name + ' / lining', bone, '#e0b064', v, t, inward=True)


def eyes(name, theta, bones):
    lat = .45
    n = surface(theta, lat)
    u = (math.cos(theta), math.sin(theta), 0)
    v = (-math.sin(theta) * math.sin(lat), math.cos(theta) * math.sin(lat), math.cos(lat))
    bones[name] = {'parent': 'body', 'pivot': n}
    for label, color, width, height, rad, emission in (
        ('bezel', '#683524', .038, .054, 1.006, 0),
        ('lamp', '#ff9542', .027, .041, 1.009, 1),
    ):
        count = 24
        vertices = []
        for i in range(count):
            a = i * math.tau / count
            x, y = width*math.cos(a), height*math.sin(a)
            vertices.append([rad * (n[k]*math.sqrt(1-x*x-y*y) + u[k]*x + v[k]*y) for k in range(3)])
        vertices.append(surface(theta, lat, rad))
        triangles = [(i, (i+1) % count, count) for i in range(count)]
        yield part(f'{name} / {label}', name, color, vertices, triangles, emission=emission)


def generate():
    bones = {'root': {'pivot': [0, 0, -1]}, 'body': {'parent': 'root', 'pivot': [0, 0, 0]}}
    parts = []
    for upper in (True, False):
        cx, wx = (23, 7) if upper else (14, 7)
        y0, y1 = (3, 15) if upper else (3, 17)
        windows = [(c-wx, c+wx, y0, y1) for c in (cx, COLS-cx)]
        for (window_index, (frame, outer, verts, tris)) in enumerate(shell_section(upper, windows)):
            side = 'R' if window_index == 0 else 'L'
            x0, x1, lo, hi = windows[window_index]
            bone = 'ear.' + side if upper else 'body'
            if upper:
                pivot = point((x0+x1)/2, (lo+hi)/2 + (hi-lo)*.899/2, True, .999)
                theta = (x0+x1)/2 * math.tau / COLS
                axis = [-math.cos(theta), -math.sin(theta), 0]
                bones[bone] = {'parent': 'body', 'pivot': pivot, 'axis': axis, 'openDegrees': ROTATION}
            parts.extend(window(upper, ('Ear ' if upper else 'Lower cover ') + side,
                                bone, windows[window_index], frame, outer, verts, tris))
        parts.append(part('Upper sphere' if upper else 'Lower sphere', 'body', SHELL, verts, tris))
    # A single line connects both sides flush with the outer surface.
    verts = [point(x, 0 if upper else ROWS, upper, 1) for upper in (False, True) for x in range(COLS)]
    tris = []
    for x in range(COLS):
        y = (x+1) % COLS
        tris.extend(((x, y, y+COLS), (x, y+COLS, x+COLS)))
    parts.insert(0, part('Fine equator seam', 'body', '#5e6935', verts, tris))
    parts.extend(eyes('eye.L', -.17, bones))
    parts.extend(eyes('eye.R', .17, bones))
    return {'format': 'bestie.lan-mesh.v3', 'bones': bones, 'parts': parts}


def write_asset(target):
    model = generate()
    compact = lambda value: json.dumps(value, separators=(',', ':'))
    lines = ['{', '"format":' + compact(model['format']) + ',',
             '"bones":' + compact(model['bones']) + ',', '"parts":[']
    for index, p in enumerate(model['parts']):
        metadata = {k: v for k, v in p.items() if k not in ('vertices', 'triangles')}
        lines.append(compact(metadata)[:-1] + ',')
        for field in ('vertices', 'triangles'):
            values = p[field]
            lines.append(compact(field) + ':[')
            batches = [','.join(map(compact, values[i:i+8])) for i in range(0, len(values), 8)]
            lines += [line + (',' if i < len(batches)-1 else '') for i, line in enumerate(batches)]
            lines.append('],' if field == 'vertices' else ']')
        lines.append('},' if index < len(model['parts'])-1 else '}')
    target.write_text('\n'.join(lines + [']', '}']) + '\n', encoding='utf-8')


if __name__ == '__main__':
    write_asset(Path(__file__).resolve().parents[1] / 'plugins/starter/assets/lan-mesh.json')
