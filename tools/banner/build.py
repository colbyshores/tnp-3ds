#!/usr/bin/env python3
"""build.py - the 3DS HOME Menu's banner: the comic's cover as a pop-up book.

  build.py OUT [--preview]      assets/banner/layers/*.png -> OUT/banner.cgfx

Every part of the cover is a flat picture at its own depth, so the 3D slider pulls them apart. They spring up one after another, and then the
whole thing sways as if one looked past it: what is near goes one way, what is far the other.

What a banner may be was found on consoles by the sibling ports forsaken, t2k and n2o_remix; check() holds to it:
  - The model and its animation are named COMMON; under 512 KB; textures RGB565 or RGBA4, at most 256 wide. No bones that bend, no colours
    that change.
  - The menu turns the whole scene about its vertical axis. A flat layer that shall face us needs a node of its own at the origin with a
    billboard, and its place in its corners. The sway is therefore ours: a node goes sideways as far as its depth would make it.
  - What is drawn over what is the material's layer, 0 to 3; the menu does not sort what blends.

Provenance: original; the way through pycgfx and the rules after n2o_remix's tools/banner/build.py (the owner's own).
"""
import argparse
import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'src/third_party/pycgfx'))
import gltflib                                                              # noqa: E402
import main as pycgfx                                                       # noqa: E402
from cgfx import swizzler                                                   # noqa: E402
from cgfx.canm import FloatAnimationCurve, FloatSegment, InterpolationType, QuantizationType, StepLinear64Key      # noqa: E402
from cgfx.mtob import DepthFlag, MTOBFlag                                   # noqa: E402
from cgfx.sobj import BillboardMode                                         # noqa: E402
from cgfx.txob import TextureFormat                                         # noqa: E402

CAMERA_Y, CAMERA_Z, FIELD, ASPECT = 1.0, 44.786, 0.523599, 400 / 240        # the menu's: pycgfx/banner-camera.gltf
LIMIT = 512 * 1024
ART = ROOT / 'assets/banner/layers'
RGB, RGBA = (TextureFormat.RGB565, (31, 63, 31, 255)), (TextureFormat.RGBA4, (15, 15, 15, 15))

# ---- pictures: name -> size, format, {part: (x, y, w, h), of which file, the piece of it that is taken}
SHEETS = {
    'wall': ((256, 256), RGB, {'wall': ((0, 0, 256, 256), 'wall', (0, 226, 600, 586))}),
    'slade': ((256, 256), RGBA, {'slade': ((0, 0, 256, 256), 'slade', (0, 0, 450, 345))}),
    'title': ((256, 128), RGBA, {'title': ((0, 0, 256, 128), 'title', None)}),
    'light': ((256, 256), RGBA, {'burst': ((0, 0, 140, 82), 'burst', None), 'disc1': ((142, 0, 112, 126), 'disc1', None), 'disc2': ((0, 84, 100, 116), 'disc2', None),
                                 'men': ((102, 128, 78, 126), 'men', None), 'fire': ((182, 128, 44, 126), 'fire', None), 'flash': ((228, 128, 28, 30), 'flash', None),
                                 'beam': ((0, 204, 100, 10), 'beam', None)}),
}

# ---- the stage: node -> picture, drawing layer, depth, when and from where it comes (seconds; screens to the right, up), and its parts:
# (part, middle across and down in screens from the upper left, width in screens, degrees, mirrored)
STAGE = {
    'wall': ('wall', 0, -14.0, None, [('wall', .5, .5, 1.12, 0, 0)]),
    'far': ('light', 1, -8.0, (.25, 0, -1.2), [('men', .10, .60, .22, 0, 0), ('fire', .975, .41, .235, 0, 0), ('flash', .245, .33, .10, 25, 0), ('flash', .83, .80, .17, 0, 0)]),
    'slade': ('slade', 2, 0.0, (.6, 0, -1.3), [('slade', .515, .705, .73, 0, 0)]),
    'title': ('title', 3, 3.5, (1.0, 0, 1.1), [('title', .485, .277, .48, 0, 0)]),
    'beams': ('light', 3, 6.0, (1.45, 1.6, -.70), [('beam', .66, .905, 1.0, 15, 1), ('beam', .80, .845, .62, 17, 1)]),
    'discs': ('light', 3, 8.5, (1.75, -1.2, -1.1), [('disc1', .135, .90, .21, 0, 0)]),
    'front': ('light', 3, 11.0, (1.9, 1.1, -1.0), [('burst', .86, 1.0, .40, 0, 1), ('disc2', .955, .70, .13, 0, 1)]),
}
SWAY, PERIOD, LOOP, RISE = 7.0, 8.0, 32.0, .55                              # degrees; seconds


def half_view(z):
    high = (CAMERA_Z - z) * math.tan(FIELD / 2)
    return high * ASPECT, high


def dithered(rgba, levels):
    """Floyd-Steinberg down to the steps the format has. Clear and solid stay so."""
    a, levels = np.pad(rgba.astype(np.float64), ((0, 1), (1, 1), (0, 0))), np.array(levels, np.float64)
    for y in range(rgba.shape[0]):
        row, low = a[y], a[y + 1]
        for x in range(1, rgba.shape[1] + 1):
            new = np.clip(np.rint(row[x] / 255 * levels), 0, levels) / levels * 255
            error = (row[x] - new) * .8
            error[3] = 0
            row[x] = new
            row[x + 1] += error * 7 / 16
            low[x - 1:x + 2] += error * np.array([[3], [5], [1]]) / 16
    return np.clip(np.rint(a[:-1, 1:-1]), 0, 255).astype(np.uint8)


def beam():
    """One laser beam, blunt behind and pointed in front, as the cover's: pink with a pale heart."""
    w, h = 800, 80
    y, x = np.mgrid[:h, :w]
    thick = np.clip(np.minimum((w - x) / 260, x / 60), 0, 1) ** .6 * .82
    d = np.abs(y - (h - 1) / 2) / (h / 2) / np.maximum(thick, 1e-3)
    col = np.stack([np.interp(d, (0, .3, .75, 1), v) for v in ((255, 246, 224, 214), (226, 150, 70, 60), (218, 156, 92, 88))], -1)
    return Image.fromarray(np.dstack([col, np.clip((1 - d) * 5, 0, 1) * 255]).round().astype(np.uint8))


def smaller(im, w, h):
    """Resized without the colour of what is clear creeping in."""
    a = np.asarray(im.convert('RGBA')).astype(np.float32)
    k = a[..., 3:] / 255
    p = [np.asarray(Image.fromarray(c).resize((w, h), Image.Resampling.LANCZOS)) for c in np.moveaxis(np.dstack([a[..., :3] * k, k]), -1, 0)]
    alpha = np.clip(p[3], 0, 1)
    rgb = np.stack(p[:3], -1) / np.maximum(alpha[..., None], 1 / 64)
    return np.clip(np.dstack([rgb, alpha * 255]), 0, 255).round().astype(np.uint8)


def pictures():
    out = {}
    for name, (size, (_, levels), parts) in SHEETS.items():
        sheet = np.zeros((size[1], size[0], 4), np.uint8)
        for (x, y, w, h), file, piece in parts.values():
            im = beam() if file == 'beam' else Image.open(ART / f'l_{file}.png')
            got = smaller(im.crop(piece) if piece else im, w, h)
            if name == 'wall':                                              # a little darker: it is far, and Slade is not
                got[..., :3] = np.clip(got[..., :3] * np.array([.74, .76, .84]), 0, 255)
            sheet[y:y + h, x:x + w] = got
        if name != 'wall':
            # what is clear gets the colour beside it, for the filter
            for _ in range(6):
                empty = sheet[..., 3] == 0
                known = (~empty | (sheet[..., :3].sum(-1) > 0)).astype(np.float32)
                blur = lambda v: sum(np.roll(np.roll(v, i, 0), j, 1) for i in (-1, 0, 1) for j in (-1, 0, 1))
                n = blur(known)
                near = blur(sheet[..., :3] * known[..., None]) / np.maximum(n, 1)[..., None]
                sheet[..., :3] = np.where((empty & (known == 0) & (n > 0))[..., None], near, sheet[..., :3])
        out[name] = dithered(sheet, levels)
    return out


def size_of(sheet, part):
    """Height by width as it was drawn, not as it lies in the sheet."""
    (_, _, w, h), file, piece = SHEETS[sheet][2][part]
    if file == 'beam':
        return .034
    if piece:
        return (piece[3] - piece[1]) / (piece[2] - piece[0])
    w, h = Image.open(ART / f'l_{file}.png').size
    return h / w


def scene():
    nodes = {}
    for name, (sheet, layer, z, comes, parts) in STAGE.items():
        wide, tall = half_view(z)
        at, uv, faces = [], [], []
        for part, u, v, w, turn, mirror in parts:
            (px, py, pw, ph), _, _ = SHEETS[sheet][2][part]
            sw, sh = SHEETS[sheet][0]
            half = w * wide, w * wide * size_of(sheet, part)
            if name == 'wall':
                half = w * wide, w * tall
            c, s = math.cos(math.radians(-turn)), math.sin(math.radians(-turn))
            middle = (u * 2 - 1) * wide, CAMERA_Y + (1 - v * 2) * tall
            x0, x1 = (px + .5) / sw, (px + pw - .5) / sw
            if mirror:
                x0, x1 = x1, x0
            n = len(at)
            for x, y, tu, tv in ((-1, 1, x0, py + .5), (1, 1, x1, py + .5), (1, -1, x1, py + ph - .5), (-1, -1, x0, py + ph - .5)):
                x, y = x * half[0], y * half[1]
                at.append((middle[0] + x * c - y * s, middle[1] + x * s + y * c, z))
                uv.append((tu, tv / sh))
            faces += [(n, n + 3, n + 2), (n, n + 2, n + 1)]
        nodes[name] = {'picture': sheet, 'layer': layer, 'z': z, 'comes': comes, 'mesh': (np.float32(at), np.tile(np.float32([0, 0, 1]), (len(at), 1)), np.float32(uv), np.uint16(faces))}
    return nodes


def spring(t):
    """0 to 1 with a little too much on the way, as paper that unfolds."""
    t = np.clip(t, 0, 1)
    return 1 + 2.2 * (t - 1) ** 3 + 1.2 * (t - 1) ** 2


def place(node, t):
    """Where a node is at a time: (across, up)."""
    z, comes = node['z'], node['comes']
    wide, tall = half_view(z)
    x = z * math.sin(math.radians(SWAY)) * math.sin(2 * math.pi * t / PERIOD) * min(1, t / 3)
    y = 0.0
    if comes:
        left = 1 - float(spring((t - comes[0]) / RISE))
        x, y = x + left * comes[1] * 2 * wide, y + left * comes[2] * 2 * tall
    return x, y


def moments():
    """Often while something comes, seldom while it sways."""
    return sorted({round(i / 30, 5) for i in range(int(2.6 * 30) + 1)} | {round(2.6 + i * .2, 5) for i in range(1, int((LOOP - 2.6) / .2) + 1)} | {LOOP})


def write_gltf(nodes, pics, out):
    data, views, accessors, meshes, made = bytearray(), [], [], [], []

    def add(array, kind, what, target=None):
        while len(data) % 4:
            data.append(0)
        raw = np.ascontiguousarray(array).tobytes()
        views.append({'buffer': 0, 'byteOffset': len(data), 'byteLength': len(raw)} | ({'target': target} if target else {}))
        data.extend(raw)
        flat = array.reshape(array.shape[0], -1)
        accessors.append({'bufferView': len(views) - 1, 'componentType': what, 'count': len(flat), 'type': kind,
                          'min': [float(x) for x in flat.min(0)], 'max': [float(x) for x in flat.max(0)]})
        return len(accessors) - 1

    for name, n in nodes.items():
        at, normal, uv, index = n['mesh']
        made.append({'name': name, 'translation': [0, 0, 0], 'mesh': len(meshes)})
        meshes.append({'name': name, 'primitives': [{'attributes': {'POSITION': add(at, 'VEC3', 5126, 34962), 'NORMAL': add(normal, 'VEC3', 5126, 34962),
                       'TEXCOORD_0': add(uv, 'VEC2', 5126, 34962)}, 'indices': add(index.reshape(-1, 1), 'SCALAR', 5123, 34963), 'material': len(meshes)}]})
    images = list(pics)
    channels, samplers, when = [], [], add(np.float32([[0], [LOOP]]), 'SCALAR', 5126)
    for i, (name, n) in enumerate(nodes.items()):
        if n['comes']:                      # stand-ins: patch() puts the real curves there
            channels.append({'sampler': len(samplers), 'target': {'node': i, 'path': 'translation'}})
            samplers.append({'input': when, 'output': add(np.float32([(0, 0, 0)] * 2), 'VEC3', 5126), 'interpolation': 'LINEAR'})
    (out / 'scene.bin').write_bytes(data)
    doc = {'asset': {'version': '2.0', 'generator': 'tnp tools/banner/build.py'}, 'scene': 0, 'scenes': [{'nodes': list(range(len(made)))}], 'nodes': made, 'meshes': meshes,
           'materials': [{'name': f'{k}_mat', 'alphaMode': 'OPAQUE' if n['layer'] == 0 else 'BLEND', 'pbrMetallicRoughness': {
               'baseColorTexture': {'index': images.index(n['picture'])}, 'metallicFactor': 0.0, 'roughnessFactor': 1.0}} for k, n in nodes.items()],
           'textures': [{'source': i, 'sampler': 0} for i in range(len(images))], 'images': [{'name': n, 'uri': f'{n}.png'} for n in images],
           'samplers': [{'magFilter': 9729, 'minFilter': 9729, 'wrapS': 33071, 'wrapT': 33071}],
           'buffers': [{'uri': 'scene.bin', 'byteLength': len(data)}], 'bufferViews': views, 'accessors': accessors,
           'animations': [{'name': 'book', 'channels': channels, 'samplers': samplers}]}
    (out / 'scene.gltf').write_text(json.dumps(doc, indent=1))
    return out / 'scene.gltf'


def items(of):
    return list(of.data.contents) if hasattr(getattr(of, 'data', None), 'contents') else [of[n] for n in of]


def curve(times, values):
    c, s = FloatAnimationCurve(), FloatSegment()
    c.segments.append(s)
    c.start_frame = s.start_frame = 0.0
    c.end_frame = s.end_frame = LOOP * 60
    s.interpolation, s.quantization = InterpolationType.Linear, QuantizationType.StepLinear64
    s.keys = [StepLinear64Key(float(t * 60), float(x)) for t, x in zip(times, values)]
    return c


def patch(cgfx, nodes):
    """What glTF cannot say."""
    model = cgfx.data.models['COMMON']
    for m in items(model.meshes):
        m.mesh_node_name = m.name.split('_')[0]
    for name, n in nodes.items():
        model.skeleton.bones[name].billboard_mode = BillboardMode.YAxial
        m = model.materials[f'{name}_mat']
        m.flags = MTOBFlag(0)               # no light: the picture as it is, and the later stages pass it on
        first, *rest = m.fragment_shader.texture_combiners
        first.src_rgb = first.src_alpha = 0x003
        first.combine_rgb = first.combine_alpha = 0
        for c in rest:
            c.src_rgb = c.src_alpha = 0xFFF
            c.combine_rgb = c.combine_alpha = 0
        m.transluscency_kind = n['layer']
        depth = m.fragment_operations.depth_operation
        depth.flags = DepthFlag.TestEnabled | (DepthFlag.MaskEnabled if n['layer'] == 0 else DepthFlag(0))
        depth.commands[0].param |= 1
    book, times = cgfx.data.skeletal_animations['COMMON'], moments()
    for name, n in nodes.items():
        if n['comes']:
            bone = book.member_animations_data[name]
            at = [place(n, t) for t in times]
            bone.pos_x, bone.pos_y = curve(times, [x for x, _ in at]), curve(times, [y for _, y in at])
    book.frame_size = LOOP * 60
    book.looping = True


def check(cgfx, data, nodes):
    model, bones, book = cgfx.data.models['COMMON'], cgfx.data.models['COMMON'].skeleton.bones, cgfx.data.skeletal_animations['COMMON']
    root, *order = list(bones)
    streams = [a.usage.name for s in items(model.shapes) for a in items(s.vertex_attributes)]
    at = lambda b: (b.position.x, b.position.y, b.position.z)
    wrong = {
        'names': list(cgfx.data.models) != ['COMMON'] or list(cgfx.data.skeletal_animations) != ['COMMON'], 'nodes': sorted(order) != sorted(nodes),
        'parents': any(bones[n].parent.name != root for n in nodes), 'billboards': any(int(bones[n].billboard_mode) != 5 for n in nodes),
        'not at the origin': any(at(bones[n]) != (0, 0, 0) for n in nodes),
        'skinning': any(p.skinning_mode for s in items(model.shapes) for p in items(s.primitive_sets)) or 'BoneIndex' in streams or 'BoneWeight' in streams,
        'what moves': sorted(book.member_animations_data) != sorted(n for n in nodes if nodes[n]['comes']) or any(int(book.member_animations_data[n].primitive_type) != 5 for n in book.member_animations_data),
        'colour animation': bool(list(cgfx.data.material_animations)), 'too large': len(data) > LIMIT,
    }
    return [what for what, bad in wrong.items() if bad]


def convert(path, nodes, pics):
    def texture(cgfx, gltf, number, normal=False):          # pycgfx knows only RGBA4
        name = gltf.model.images[number].name
        if name not in cgfx.data.textures:
            made = swizzler.to_txob(Image.fromarray(pics[name]).transpose(Image.Transpose.FLIP_TOP_BOTTOM), SHEETS[name][1][0])
            made.name = name
            cgfx.data.textures.add(name, made)
        return cgfx.data.textures[name]
    pycgfx.gltf_get_texture = texture
    cgfx = pycgfx.convert_gltf(gltflib.GLTF.load(str(path), load_file_resources=True))
    patch(cgfx, nodes)
    data = bytes(pycgfx.write(cgfx))
    return data, check(cgfx, data, nodes)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out', type=Path)
    ap.add_argument('--preview', action='store_true')
    ap.add_argument('--still', action='store_true', help='the preview without the moving one')
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    nodes, pics = scene(), pictures()
    for name, p in pics.items():
        Image.fromarray(p).save(a.out / f'{name}.png')
    if a.preview or a.still:
        import preview
        preview.write(nodes, pics, a.out, a.preview)
    data, wrong = convert(write_gltf(nodes, pics, a.out), nodes, pics)
    if wrong:
        print('banner: FAILED:', '; '.join(wrong), len(data), 'bytes')
        return 1
    (a.out / 'banner.cgfx').write_bytes(data)
    print(f"{a.out / 'banner.cgfx'}: {len(data)} bytes of {LIMIT}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
