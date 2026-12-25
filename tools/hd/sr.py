"""sr.py — RealESRGAN_x4plus (RRDBNet), the plain 4x upscale, in tiles of 512 output pixels; and the door to the graphics card.

The card also draws the desktop, so GPU work runs only below tools/gpu_job.py, which hooks every layer, waits for the card and rests.
card() refuses to go on without those hooks. Whatever runs outside a torch.nn layer is not sliced: weights go up one tensor at a time
with a rest after each, and all arithmetic between networks stays on the CPU.

Provenance: original; copied from the owner's port of Turok 2 (tools/hd/sr.py, branch parity/hdtex, c09af5a7).
"""
import os
import queue
import threading
import time

import numpy as np

TILE, OVER = 128, 24                 # input texels of one tile and how far neighbours overlap


def card():
    """torch, if this process runs below tools/gpu_job.py; SystemExit otherwise."""
    import torch
    if not torch.nn.modules.module._global_forward_hooks:
        raise SystemExit('sr.py: the graphics card is only used below tools/gpu_job.py')
    torch.set_num_threads(2)
    return torch


def wait_for_quiet(limit=120., every=15.):
    """Before each picture: wait while the machine is busier than `limit`. The runner's slices are wall-clock time, so a crowded processor
    stretches them, and the picture would only take processor time from the others."""
    told = False
    while os.getloadavg()[0] > limit:
        if not told:
            print('waiting: load %.0f' % os.getloadavg()[0], flush=True)
            told = True
        time.sleep(every)


def hot_spot():
    """The card's hottest reading in degrees, straight from the driver."""
    import glob
    return max(int(open(f).read()) for f in glob.glob('/sys/bus/pci/devices/0000:03:00.0/hwmon/hwmon*/temp*_input')) // 1000


def wait_for_card(limit=50, every=.5):
    """Before work that heats the card: wait until it is below `limit` degrees."""
    while hot_spot() > limit:
        time.sleep(every)


def to_card(torch, model, piece=64 << 20):
    """Move a network to the card in pieces of at most 64 MB, waiting for the card and resting after each. The source is ordinary memory,
    never a mapped file: the driver would map the file's pages for the card and spend long stretches restoring them."""
    since = 0

    def rest():
        torch.cuda.synchronize()
        time.sleep(.1)
    for t in list(model.parameters()) + list(model.buffers()):
        ram = t.data.clone().contiguous()
        flat = ram.view(-1)
        out = torch.empty(flat.shape, dtype=flat.dtype, device='cuda')
        n = piece // flat.element_size()
        for i in range(0, flat.numel(), n):
            q = flat[i:i + n]
            size = q.numel() * q.element_size()
            if since + size > piece:
                rest()
                since = 0
            out[i:i + n].copy_(q)
            since += size
        torch.cuda.synchronize()
        t.data = out.view(ram.shape)
    rest()
    return model


class Saver:
    """Runs CPU work behind a network on a thread of its own. The runner's clock counts everything between two layers as the card's
    work, so a picture finished and written on the network's thread would show up as a slice of its own and be rested for."""

    def __init__(self):
        self.q, self.error = queue.Queue(8), None
        self.t = threading.Thread(target=self._run, daemon=True)
        self.t.start()

    def _run(self):
        while (f := self.q.get()) is not None:
            try:
                f()
            except Exception as e:              # reported by the next do() or by close()
                self.error = self.error or e

    def do(self, f):
        if self.error:
            raise self.error
        self.q.put(f)

    def close(self):
        self.q.put(None)
        self.t.join()
        if self.error:
            raise self.error


def tiles(n, size, over):
    """Starts of tiles of `size` that cover n with at least `over` in common; one tile if it fits."""
    if n <= size:
        return [0]
    k = -(-(n - over) // (size - over))
    return [round(i * (n - size) / (k - 1)) for i in range(k)]


def ramp(n, start, size, over):
    """The blend weight of a tile along one axis: 1 inside, falling to 0 over `over` where a neighbour follows."""
    w = np.ones(size, np.float32)
    r = (np.arange(over) + .5) / over
    if start > 0:
        w[:over] = r
    if start + size < n:
        w[-over:] = r[::-1]
    return w


def tiled(x, size, over, k, f):
    """Run f on overlapping tiles of the HWC array x and blend its results, k times larger, on the CPU."""
    h, w = x.shape[:2]
    out = n = None
    for y0 in tiles(h, size, over):
        for x0 in tiles(w, size, over):
            t = f(x[y0:y0 + size, x0:x0 + size])
            if out is None:
                out, n = np.zeros((h * k, w * k, t.shape[2]), np.float32), np.zeros((h * k, w * k, 1), np.float32)
            q = np.outer(ramp(h * k, y0 * k, t.shape[0], over * k), ramp(w * k, x0 * k, t.shape[1], over * k))[..., None]
            out[y0 * k:y0 * k + t.shape[0], x0 * k:x0 * k + t.shape[1]] += t * q
            n[y0 * k:y0 * k + t.shape[0], x0 * k:x0 * k + t.shape[1]] += q
    return out / n


def _net():
    import torch
    import torch.nn as nn
    import torch.nn.functional as F

    class RDB(nn.Module):
        def __init__(self, n=64, g=32):
            super().__init__()
            for i in range(1, 6):
                setattr(self, 'conv%d' % i, nn.Conv2d(n + (i - 1) * g, g if i < 5 else n, 3, 1, 1))

        def forward(self, x):
            f = [x]
            for i in range(1, 5):
                f.append(F.leaky_relu(getattr(self, 'conv%d' % i)(torch.cat(f, 1)), 0.2))
            return self.conv5(torch.cat(f, 1)) * 0.2 + x

    class RRDB(nn.Module):
        def __init__(self):
            super().__init__()
            self.rdb1, self.rdb2, self.rdb3 = RDB(), RDB(), RDB()

        def forward(self, x):
            return self.rdb3(self.rdb2(self.rdb1(x))) * 0.2 + x

    class RRDBNet(nn.Module):
        def __init__(self, nb=23):
            super().__init__()
            c = lambda a, b: nn.Conv2d(a, b, 3, 1, 1)
            self.conv_first, self.body, self.conv_body = c(3, 64), nn.Sequential(*[RRDB() for _ in range(nb)]), c(64, 64)
            self.conv_up1, self.conv_up2, self.conv_hr, self.conv_last = c(64, 64), c(64, 64), c(64, 64), c(64, 3)

        def forward(self, x):
            f = self.conv_first(x)
            f = f + self.conv_body(self.body(f))
            up = lambda t: F.interpolate(t, scale_factor=2, mode='nearest')
            act = lambda t: F.leaky_relu(t, 0.2)
            f = act(self.conv_up2(up(act(self.conv_up1(up(f))))))
            return self.conv_last(act(self.conv_hr(f)))
    return RRDBNet()


class SR:
    """float HWC RGB 0..1 -> 4x"""
    TILE = TILE

    def __init__(self, models):
        torch = self.torch = card()
        d = torch.load(os.path.join(models, 'realesrgan', 'RealESRGAN_x4plus.pth'), map_location='cpu', weights_only=True)
        self.net = _net()
        self.net.load_state_dict(d.get('params_ema', d))
        to_card(torch, self.net.eval().requires_grad_(False).half())

    def _tile(self, x):
        t = self.torch.from_numpy(np.ascontiguousarray(x.astype(np.float16).transpose(2, 0, 1)[None]))
        with self.torch.inference_mode():
            y = self.net(t.to('cuda')).cpu().numpy()
        return y[0].transpose(1, 2, 0).astype(np.float32)

    def __call__(self, x):
        y = tiled(x, TILE, OVER, 4, self._tile)
        if not np.isfinite(y).all():
            raise ValueError('the upscale is not finite')
        return np.clip(y, 0, 1)
