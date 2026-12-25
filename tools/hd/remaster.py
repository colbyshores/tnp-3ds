"""remaster.py — one cartridge texture in, one HD picture out.

Routes (chosen by recipes.py):
  smooth   filtered resize, no network: water, light, fire, sky, screens, intensity textures
  plain    RealESRGAN, twice, shrunk to the target; the fine relief of its material (add_surface); colour lock
  repaint  the plain result (or a filtered resize) repainted by a tile-guided diffusion model; colour lock

Every step pads by the wrap mode of its axis: 'wrap' (tile), 'mirror', 'edge'. Cut-outs: colour is spread outwards from inside the shape
before every network, the outline is enlarged on its own and never comes from the diffusion model.
Images are float32 HWC, 0..1. Nothing here touches the graphics card; the networks are passed in.

Provenance: original; copied from the owner's port of Turok 2 (tools/hd/remaster.py, branch parity/hdtex, c09af5a7).
"""
import numpy as np
from PIL import Image
from scipy.ndimage import binary_erosion, distance_transform_edt, gaussian_filter

LUMA = np.array([.299, .587, .114], np.float32)
NP_PAD = {'wrap': 'wrap', 'mirror': 'symmetric', 'edge': 'edge'}
SP_PAD = {'wrap': 'wrap', 'mirror': 'reflect', 'edge': 'nearest'}      # scipy's 'reflect' repeats the edge texel, like 'symmetric'


def pad(x, p, m):
    p0, p1 = (p, p) if isinstance(p, int) else p
    x = np.pad(x, ((p0, p0), (0, 0), (0, 0)), mode=NP_PAD[m[0]])
    return np.pad(x, ((0, 0), (p1, p1), (0, 0)), mode=NP_PAD[m[1]])


def blur(x, s, m):
    md = [SP_PAD[q] for q in m]
    if x.ndim == 3:
        return np.stack([gaussian_filter(x[..., c], s, mode=md) for c in range(x.shape[2])], -1)
    return gaussian_filter(x, s, mode=md)


def resample(x, w, h, f):
    return np.stack([np.asarray(Image.fromarray(x[..., c].astype(np.float32), 'F').resize((w, h), f)) for c in range(x.shape[2])], -1)


def enlarge(x, w, h, m, f=Image.BICUBIC):
    """Filtered resize to a whole multiple that continues over the edges the way the axis does."""
    sy, sx = h // x.shape[0], w // x.shape[1]
    p = (min(4, x.shape[0]), min(4, x.shape[1]))
    q = resample(pad(x, p, m), (x.shape[1] + 2 * p[1]) * sx, (x.shape[0] + 2 * p[0]) * sy, f)
    return q[p[0] * sy:p[0] * sy + h, p[1] * sx:p[1] * sx + w]


def shrink(y, w, h):
    """Box average by a whole factor."""
    ky, kx = y.shape[0] // h, y.shape[1] // w
    return y if ky == kx == 1 else y.reshape(h, ky, w, kx, -1).mean((1, 3))


def target(w, h, scale=8, top=512):
    s = 1
    while s * 2 <= scale and max(w, h) * s * 2 <= top:
        s *= 2
    return w * s, h * s


def bleed(rgb, a, m):
    """Fill the invisible texels from the nearest visible one, across wrapped edges too, softened."""
    if a.all() or not a.any():
        return rgb
    h, w = a.shape
    p = (h // 2, w // 2)
    A, C = pad(a[..., None], p, m)[..., 0], pad(rgb, p, m)
    ix = distance_transform_edt(~A, return_distances=False, return_indices=True)
    f = C[ix[0], ix[1]][p[0]:p[0] + h, p[1]:p[1] + w]
    return np.where(a[..., None], rgb, blur(f, max(1., min(h, w) / 64), m)).astype(np.float32)


def sr_to(x, m, w, h, net):
    """The 4x network until the target is reached, then the box average. Padded by the wrap mode before each pass: by 12 texels, or by
    what fills one tile of the network, so that it always sees the same shape."""
    y = x
    while y.shape[1] < w:
        p = tuple(max(12, (net.TILE - n + 1) // 2) for n in y.shape[:2])
        q = net(pad(y, p, m))
        y = q[p[0] * 4:q.shape[0] - p[0] * 4, p[1] * 4:q.shape[1] - p[1] * 4]
    return shrink(y, w, h)


def lock(y, x, m, sigma=.8, amount=.85):
    """Pull the colour below about one texel back to the cartridge's, so neighbouring pieces still match."""
    h, w = y.shape[:2]
    low = blur(x, sigma, m) - blur(shrink(y, x.shape[1], x.shape[0]), sigma, m)
    return np.clip(y + amount * enlarge(low, w, h, m), 0, 1)


def lock_soft(y, x, m, sigma=1.2):
    """The lock for a repaint: the cartridge's tone without printing its texels into the new picture. A local gain and a local offset bring
    brightness and hue back at the scale of about a texel; a soft ceiling keeps highlights at the brightest colour the cartridge has nearby
    (plus a tenth), because the model likes glare. Dark crevices may go deeper than the cartridge's."""
    h, w = y.shape[:2]
    low = lambda q: blur(shrink(q, x.shape[1], x.shape[0]), sigma, m)
    xs = blur(x, sigma, m)
    p = pad(x, 1, m)
    near = np.max([p[1 + j:p.shape[0] - 1 + j, 1 + i:p.shape[1] - 1 + i] for j in (-1, 0, 1) for i in (-1, 0, 1)], 0)
    top = np.clip(enlarge(blur(near, .7, m), w, h, m) * 1.1 + .03, .05, 1)
    for _ in range(3):
        y = y * enlarge(np.clip((xs + .02) / (low(y) + .02), .5, 2.), w, h, m)
        y = np.where(y > .8 * top, .8 * top + .2 * top * np.tanh((y - .8 * top) / (.2 * top)), y)
    return np.clip(y + enlarge(xs - low(y), w, h, m), 0, 1).astype(np.float32)


def outline(big, a, m):
    """Alpha of a cut-out from its own upscale `big`, sharpened to about one HD texel of transition."""
    h, w = big.shape
    y = .6 * big + .4 * enlarge(a[..., None], w, h, m)[..., 0]
    g = np.hypot(*np.gradient(blur(y, .7, m))) + 1e-3
    return np.clip((y - .5) / np.maximum(g * 1.6, .12) + .5, 0, 1).astype(np.float32)


def bands(rng, h, w, lo, hi, along=None):
    """Periodic noise with unit deviation and features of about lo..hi pixels. along = (axis, times): stretched that much along one axis."""
    f = lambda s: (s, s) if along is None else (s * along[1], s) if along[0] == 0 else (s, s * along[1])
    n = rng.standard_normal((h, w)).astype(np.float32)
    d = gaussian_filter(n, f(lo), mode='wrap') - gaussian_filter(n, f(hi), mode='wrap')
    return d / d.std()


def lit(z):
    """A height field as seen under light from above and a little from the left: slopes that face it are bright, hollows are dark."""
    s = (np.roll(z, -1, 0) - np.roll(z, 1, 0)) + .5 * (np.roll(z, -1, 1) - np.roll(z, 1, 1))
    return s / s.std() + .45 * z / z.std()


def grain_axis(lum, m):
    """The axis along which a picture changes least: the direction of wood fibre or of brushed metal."""
    p = pad(lum[..., None], 1, m)[..., 0]                         # the median: a few hoops across the staves do not count
    return 0 if np.median(np.abs(p[2:, 1:-1] - p[:-2, 1:-1])) < np.median(np.abs(p[1:-1, 2:] - p[1:-1, :-2])) else 1


def surface(material, rng, h, w, axis):
    """The relief of a material below the size of a cartridge texel (8 pixels): what the cartridge could not hold. Unit deviation."""
    B = lambda lo, hi, along=None: bands(rng, h, w, lo, hi, along)
    if material in ('stone', 'rock', 'carved'):                    # grit, pores, soft chisel marks
        z = .5 * B(.7, 1.6) + .8 * B(1.4, 3.5) + (.9 if material == 'rock' else .6) * B(3, 8)
        pores = np.maximum(B(1.1, 3) - 1.3, 0)
        z = z - 1.6 * pores / max(pores.std(), 1e-6) * .5
        d = lit(z)
    elif material == 'wood':                                       # fibre: long along the grain, fine across it
        z = .9 * B(.6, 1.8, (axis, 14)) + .8 * B(1.2, 4, (axis, 10)) + .25 * B(.7, 2)
        d = lit(z)
    elif material == 'metal':                                      # hair-fine scratches, sparse pits, cloudy grime; no weave
        hair = np.maximum(bands(rng, h, w, .5, 1.1, (axis, 40)) - 1.6, 0)
        cross = np.maximum(bands(rng, h, w, .5, 1.1, (1 - axis, 25)) - 2.3, 0)
        pits = np.maximum(B(.9, 2.2) - 2.2, 0)
        d = .8 * B(6, 18) + .7 * B(2.5, 7) + .35 * B(.6, 1.4) + 1.3 * hair + 1.0 * cross - 1.8 * pits
    else:                                                          # organic: pores and fine folds
        z = .5 * B(.8, 2) + .8 * B(1.6, 4.5) + .5 * np.abs(B(2.5, 6))
        d = lit(z)
    return np.clip(d / d.std(), -3, 3)


def add_surface(y, x, m, material, seed, amount, clarity):
    """The upscale with a surface: first its own light and dark a little deeper (the network leaves it soft), then the relief of its material,
    in proportion to the light that falls on it: joints and shadows stay calm. Nothing larger than a cartridge texel is drawn."""
    h, w = y.shape[:2]
    k = w / x.shape[1]
    lum = y @ LUMA
    d = surface(material, np.random.default_rng(seed), h, w, grain_axis(blur(lum, 1.5, m), m))
    fine, broad = lum - blur(lum, .4 * k, m), lum - blur(lum, 1.6 * k, m)
    t = lum + clarity * (.9 * fine + .45 * broad + .35 * np.minimum(broad, 0))
    light = lum / (lum + .05)
    calm = 1 - np.clip(np.abs(fine) / .08, 0, .5)                 # an edge the network drew stays clean
    t = t * (1 + amount * light * calm * d)
    t = np.clip(t, lum * .3, None)
    t = np.where(t > .85, .85 + .15 * np.tanh((t - .85) / .15), t)
    return np.clip(y * (t / np.maximum(lum, .015))[..., None], 0, 1).astype(np.float32)


def seam_excess(y, x, m):
    """Per wrapping axis: the jump over the edge relative to the steps beside it, HD against cartridge. About 1 or below = no new seam."""
    out = []
    for ax in (0, 1):
        if m[ax] != 'wrap':
            continue
        r = []
        for q in (y, x):
            q = np.moveaxis(q[..., :3], ax, 0)
            near = (np.abs(q[1] - q[0]).mean() + np.abs(q[-1] - q[-2]).mean()) / 2
            r.append((np.abs(q[0] - q[-1]).mean() + 1 / 255) / (near + 1 / 255))
        out.append(float(r[0] / max(r[1], 1.)))
    return out


def heal_seam(y, m, width=8):
    """Last resort for a wrapping axis with a visible jump: spread half of the jump over `width` texels on both sides."""
    y = y.copy()
    for ax in (0, 1):
        if m[ax] == 'wrap':
            q = np.moveaxis(y, ax, 0)
            j = (q[0] - q[-1]) / 2
            f = (1 - np.arange(width) / width)[:, None, None] ** 2
            q[:width] -= j * f
            q[-width:] += (j * f)[::-1]
    return np.clip(y, 0, 1)


def smooth(im, m, scale=8, top=512):
    """No network: slight blur against the palette steps, then a filtered resize."""
    x = im.astype(np.float32) / 255
    w, h = target(im.shape[1], im.shape[0], scale, top)
    a = x[..., 3]
    col = bleed(x[..., :3], a > 0, m)
    y = np.dstack([col, a])
    return np.clip(enlarge(blur(y, .45, m), w, h, m), 0, 1).astype(np.float32)


def smooth_surface(y, im, m, seed, surface_of, amount, clarity):
    """smooth()'s picture with the fine relief of its material: for what the network misreads."""
    col, _ = split(im, m)
    z = lock(add_surface(y[..., :3], col, m, surface_of, seed, amount, clarity), col, m)
    return np.dstack([z, y[..., 3]]).astype(np.float32)


def split(im, m):
    """(colour with the invisible texels filled, alpha) of a cartridge image, float."""
    x = im.astype(np.float32) / 255
    return bleed(x[..., :3], x[..., 3] > 0, m), x[..., 3]


def upscale(im, m, net, scale=8, top=512, soft=0.):
    """The network's half of `plain`: float RGBA, colour and alpha enlarged separately. The finish needs no network.
    soft: blur in texels before the network, for a dithered palette it would take for a weave."""
    col, a = split(im, m)
    if soft:
        col = blur(col, soft, m)
    w, h = target(im.shape[1], im.shape[0], scale, top)
    A = sr_to(np.repeat(a[..., None], 3, 2), m, w, h, net).mean(-1) if a.min() < 1 else np.ones((h, w), np.float32)
    return np.dstack([sr_to(col, m, w, h, net), A]).astype(np.float32)


def finish_plain(raw, im, m, seed=0, surface_of='', amount=0., clarity=0.):
    """upscale() -> the plain picture; with surface_of (a material) also the fine relief of that material."""
    col, a = split(im, m)
    y, A = raw[..., :3], raw[..., 3]
    if a.min() < 1:
        A = outline(A, a, m)
        sol = binary_erosion(A > .9, iterations=max(1, raw.shape[1] // im.shape[1] // 3), border_value=1)
        y = np.clip(bleed(y, sol if sol.sum() > .3 * (A > .5).sum() else A > .9, m), 0, 1)
    if surface_of:
        y = add_surface(y, col, m, surface_of, seed, amount, clarity)
    y = lock(y, col, m, *((1., .6) if a.min() < 1 else (.8, .85)))
    return np.dstack([y, A]).astype(np.float32)


def work_size(w, h, side=512):
    """The working size of the diffusion model: the texture's aspect, the longer side `side` pixels, multiples of 64."""
    k = side / max(w, h)
    return max(64, round(w * k / 64) * 64), max(64, round(h * k / 64) * 64)


def soft_edges(x, m, width=1.5):
    """The control picture, 0..1: thin soft lines where brightness or colour change, the look its network was trained on. Broad edges would tell
    it that the scene is out of focus."""
    out = 0
    for s in (2., 5.):
        p = pad(blur(x, s, m), 2, m)
        gy, gx = p[3:-1, 2:-2] - p[1:-3, 2:-2], p[2:-2, 3:-1] - p[2:-2, 1:-3]
        c = np.argmax(np.abs(gx) + np.abs(gy), -1)[..., None]
        gy, gx = np.take_along_axis(gy, c, 2)[..., 0], np.take_along_axis(gx, c, 2)[..., 0]
        g = np.hypot(gx, gy)
        q = pad(g[..., None], 1, m)[..., 0]
        row = np.abs(gy) > np.abs(gx)                       # keep the crest of each edge across its steeper axis
        top = np.where(row, (g >= q[:-2, 1:-1]) & (g >= q[2:, 1:-1]), (g >= q[1:-1, :-2]) & (g >= q[1:-1, 2:]))
        line = blur((g * top).astype(np.float32), width, m) * width
        out = np.maximum(out, line / max(float(np.percentile(line, 97)), .02))
    return np.clip(out, 0, 1).astype(np.float32)


def square(x, m):
    """A narrow picture repeated to a square: a wrapping axis repeats, another one is mirrored. -> picture, repeats (rows, columns)"""
    r = [max(1, max(x.shape[:2]) // n) for n in x.shape[:2]]
    for ax in (0, 1):
        if r[ax] > 1:
            flip = m[ax] != 'wrap'
            x = np.concatenate([np.flip(x, ax) if flip and i % 2 else x for i in range(r[ax])], ax)
    return x, r


def crisp(x, m, seed, texel, grain=.035):
    """The start of a repaint: sharpened at the scale of the cartridge's texels and given a little grain, so that the model neither sees nor
    keeps the blur of the enlargement."""
    g = np.random.default_rng(seed).standard_normal(x.shape[:2] + (1,)).astype(np.float32)
    return np.clip(x + .7 * (x - blur(x, texel * .5, m)) + grain * blur(g, .6, m) * 2, 0, 1)


def paint(im, m, base, painter, prompt, negative, seed, strength=.6, cn=.7, cn_end=1., guidance=6., side=512, grain=.035):
    """The diffusion half of a repaint, at its working size. base: finish_plain()'s picture. The model always sees a full square; a repeated
    tile gets the same noise in every repeat, so its repeats come out the same and it still tiles."""
    W, H = work_size(im.shape[1], im.shape[0], side)
    clean = np.clip(resample_wrap(base[..., :3], W, H, m), 0, 1)
    edges = square(soft_edges(clean, m)[..., None], m)[0][..., 0]              # before the grain goes in: grain is not layout
    init, r = square(crisp(clean, m, seed, W / im.shape[1], grain), m)
    periods = [n if q == 'wrap' else 1 for n, q in zip(r, m)]
    y = painter(init, edges, (m[0] == 'wrap', m[1] == 'wrap'), prompt, negative, seed, strength, cn, cn_end, 20, guidance, periods)
    return y[:H, :W]


def finish_repaint(raw, im, m, base):
    """paint() -> the final picture at base's size, with the cartridge's tone and base's outline."""
    col, _ = split(im, m)
    h, w = base.shape[:2]
    y = lock_soft(np.clip(resample_wrap(raw, w, h, m), 0, 1), col, m)
    return np.dstack([y, base[..., 3]]).astype(np.float32)


def resample_wrap(x, w, h, m, f=Image.LANCZOS):
    """Any size to any size, continuing over the edges by the wrap mode."""
    if x.shape[:2] == (h, w):
        return x
    ny, nx = x.shape[:2]
    p = (max(1, ny // 8), max(1, nx // 8))
    q = pad(x, p, m)
    ims = [Image.fromarray(q[..., c].astype(np.float32), 'F').resize((w, h), f, box=(p[1], p[0], p[1] + nx, p[0] + ny))
           for c in range(x.shape[2])]
    return np.stack([np.asarray(i) for i in ims], -1)
