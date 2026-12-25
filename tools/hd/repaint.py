"""repaint.py - the plain picture, painted over by a guided diffusion model, so that its material gets detail the upscale cannot know.

  venv/bin/python tools/hd/repaint.py --prompts                                  once, on the processor
  venv/bin/python ~/.local/bin/gpu_job.py tools/hd/repaint.py [--minutes 18] name... (or @file)

Reads WORK/done/NAME.png (finish.py's plain picture), writes WORK/repaint/NAME.npy (uint8 RGB at the model's size) and NAME.txt with model, seed,
strength and prompt. What is there is left alone. finish.py --repaint makes the final picture of it on the processor.

Models, in WORK/../models: Lykon/dreamshaper-8 (Stable Diffusion 1.5, CreativeML OpenRAIL-M) and lllyasviel/control_v11p_sd15_softedge
(OpenRAIL). The runner rests between layers only, so whatever is large is cut up here: convolutions into strips, attention into pieces of its
queries. A convolution pads the way the texture repeats: tiles still tile.

Provenance: original.
"""
import math
import os
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import art           # noqa: E402
import recipes       # noqa: E402
import remaster      # noqa: E402
import sr            # noqa: E402

MODELS = os.path.join(os.path.dirname(art.WORK), 'models')
OUT = os.path.join(art.WORK, 'repaint')
MODEL = 'Lykon/dreamshaper-8 a7e52b98 + control_v11p_sd15_softedge'
WORK_AT_ONCE = 5e9                    # multiplications of one piece
QUERIES = 1024
NEGATIVE = 'text, letters, logo, face, person, blurry, bokeh, smooth plastic, cartoon, painting, bright, oversaturated, glossy, ornament'
TAIL = ', photorealistic game texture, flat front view, dark, weathered, gritty, highly detailed, sharp focus'
# strength, weight of the control picture, until which part of the steps it counts, what the surface is made of
MATERIAL = {
    'machinery': (.50, .8, .8, 'industrial machinery panel, steel plates, bolts, pipes, worn paint, oil stains'),
    'metal': (.35, .9, .9, 'worn steel plates, scratches, rivets, rust and grime'),
    'carved': (.50, .8, .8, 'carved stone relief, chisel marks'),
    'foliage': (.45, .8, .8, 'dense leaves and grass'),
    'stone': (.35, .9, .9, 'rough old stone wall, pores and chipped edges'),
    'brick': (.35, .9, .9, 'old brick wall, rough mortar, chipped bricks'),
    'concrete': (.32, .9, .9, 'rough concrete, stains, fine pores'),
    'ground': (.35, .9, .9, 'soil, gravel and dirt'),
    'wood': (.35, .9, .9, 'old wooden boards, wood grain, nails'),
    'cloth': (.30, .9, .9, 'coarse woven fabric'),
}


def prompt(material):
    return MATERIAL[material][3] + TAIL


def make_prompts():
    """The text half of the model, on the processor, once."""
    import torch
    from transformers import CLIPTextModel, CLIPTokenizer
    torch.set_num_threads(3)
    tok = CLIPTokenizer.from_pretrained(MODELS + '/sd15/tokenizer')
    enc = CLIPTextModel.from_pretrained(MODELS + '/sd15/text_encoder', variant='fp16', torch_dtype=torch.float32).eval()
    out = {}
    with torch.inference_mode():
        for text in [prompt(k) for k in MATERIAL] + [NEGATIVE]:
            ids = tok(text, padding='max_length', max_length=tok.model_max_length, truncation=True, return_tensors='pt').input_ids
            out[text] = enc(ids)[0].numpy().astype(np.float16)
    np.savez(os.path.join(OUT, 'prompts.npz'), **{str(i): v for i, v in enumerate(out.values())}, texts=np.array(list(out)))
    print(len(out), 'prompts')


class Repainter:
    def __init__(self):
        self.torch = torch = sr.card()
        import torch.nn as nn
        import torch.nn.functional as F
        from diffusers import AutoencoderKL, ControlNetModel, DPMSolverMultistepScheduler, UNet2DConditionModel
        self.wrap = wrap = [False, False]

        class Piece(nn.Module):                       # a leaf of its own: the runner rests after it
            def forward(self, f, *a):
                return f(*a)

        class Strips(nn.Module):
            def __init__(self, c):
                super().__init__()
                self.weight, self.bias, self.stride, self.padding, self.piece = c.weight, c.bias, c.stride, c.padding, Piece()
                self.in_channels, self.out_channels = c.in_channels, c.out_channels

            def forward(self, x, *_):
                (py, px), (s, _s), k = self.padding, self.stride, self.weight.shape[2]
                if py or px:
                    x = F.pad(x, (0, 0, py, py), mode='circular' if wrap[0] else 'constant')
                    x = F.pad(x, (px, px, 0, 0), mode='circular' if wrap[1] else 'constant')
                rows = (x.shape[2] - k) // s + 1
                n = min(rows, max(1, math.ceil(self.weight.numel() * rows * (x.shape[3] / s) / WORK_AT_ONCE)))
                at = [rows * i // n for i in range(n + 1)]
                y = [self.piece(F.conv2d, x[:, :, a * s:(b - 1) * s + k], self.weight, self.bias, self.stride) for a, b in zip(at, at[1:])]
                return y[0] if n == 1 else torch.cat(y, 2)

        class Attention(nn.Module):
            def __init__(self):
                super().__init__()
                self.piece = Piece()

            def __call__(self, attn, x, encoder_hidden_states=None, attention_mask=None, temb=None, **_):
                was, shape = x, x.shape
                if x.ndim == 4:
                    x = x.view(shape[0], shape[1], -1).transpose(1, 2)
                if attn.group_norm is not None:
                    x = attn.group_norm(x.transpose(1, 2)).transpose(1, 2)
                e = x if encoder_hidden_states is None else encoder_hidden_states
                q, k, v = (t.view(t.shape[0], t.shape[1], attn.heads, -1).transpose(1, 2) for t in (attn.to_q(x), attn.to_k(e), attn.to_v(e)))
                y = torch.cat([self.piece(F.scaled_dot_product_attention, q[:, :, i:i + QUERIES], k, v) for i in range(0, q.shape[2], QUERIES)], 2)
                y = attn.to_out[0](y.transpose(1, 2).reshape(x.shape[0], x.shape[1], -1))
                if len(shape) == 4:
                    y = y.transpose(1, 2).reshape(shape)
                if attn.residual_connection:
                    y = y + was
                return y / attn.rescale_output_factor

        def cut(net):
            for m in list(net.modules()):
                for name, c in list(m.named_children()):
                    if isinstance(c, nn.Conv2d):
                        setattr(m, name, Strips(c))
            if hasattr(net, 'set_attn_processor'):
                net.set_attn_processor(Attention())
            return sr.to_card(torch, net.eval().requires_grad_(False))
        load = dict(torch_dtype=torch.float16, local_files_only=True, low_cpu_mem_usage=True)
        self.unet = cut(UNet2DConditionModel.from_pretrained(MODELS + '/sd15/unet', variant='fp16', **load))
        self.cn = cut(ControlNetModel.from_pretrained(MODELS + '/softedge', variant='fp16', **load))
        self.vae = cut(AutoencoderKL.from_pretrained(MODELS + '/sd15/vae', variant='fp16', **load))
        self.sched = lambda: DPMSolverMultistepScheduler.from_pretrained(MODELS + '/sd15/scheduler', use_karras_sigmas=True, algorithm_type='dpmsolver++')
        p = np.load(os.path.join(OUT, 'prompts.npz'))
        self.text = {t: torch.from_numpy(p[str(i)]).cuda() for i, t in enumerate(p['texts'])}

    def __call__(self, init, edges, wraps, text, negative, seed, strength, weight, until, steps, guidance, periods):
        torch, k = self.torch, self.vae.config.scaling_factor
        self.wrap[:] = wraps
        put = lambda a: torch.from_numpy(np.ascontiguousarray(a.transpose(2, 0, 1)[None])).cuda().half()
        with torch.inference_mode():
            z = self.vae.encode(put(init * 2 - 1)).latent_dist.mean * k
            c = put(np.repeat(edges[..., None], 3, 2))
            cell = [z.shape[2] // periods[0], z.shape[3] // periods[1]]
            noise = torch.randn((1, 4, *cell), generator=torch.Generator().manual_seed(seed)).repeat(1, 1, *periods).cuda().half()
            s = self.sched()
            s.set_timesteps(steps, device='cuda')
            begin = steps - max(1, round(steps * strength))
            s.set_begin_index(begin)
            z = s.add_noise(z, noise, s.timesteps[begin:begin + 1])
            for i, t in enumerate(s.timesteps[begin:]):
                e = []
                for words in (negative, text):          # one after the other: half the longest piece
                    down = mid = None
                    if (begin + i) / steps < until:
                        down, mid = self.cn(z, t, encoder_hidden_states=self.text[words], controlnet_cond=c, conditioning_scale=weight, return_dict=False)
                    e.append(self.unet(z, t, encoder_hidden_states=self.text[words], down_block_additional_residuals=down,
                                       mid_block_additional_residual=mid, return_dict=False)[0])
                z = s.step(e[0] + guidance * (e[1] - e[0]), t, z, return_dict=False)[0]
            y = self.vae.decode((z / k).half(), return_dict=False)[0]
            y = (y[0].float() / 2 + .5).clamp(0, 1).cpu().numpy().transpose(1, 2, 0)
        if not np.isfinite(y).all():
            raise ValueError('the model gave numbers that are none')
        return y


def main():
    a, minutes = sys.argv[1:], 18.
    os.makedirs(OUT, exist_ok=True)
    if a[:1] == ['--prompts']:
        return make_prompts()
    if a[:1] == ['--minutes']:
        minutes, a = min(float(a[1]), 25.), a[2:]
    names = [n for x in a for n in (open(x[1:]).read().split() if x[0] == '@' else [x])]
    todo = [n for n in names if not os.path.exists(f'{OUT}/{n}.npy')]
    print(len(names), 'wanted,', len(todo), 'to do', flush=True)
    if not todo:
        return
    from PIL import Image
    T, t0 = art.load(), time.time()
    net = Repainter()
    print('loaded after %.0f s, %d degrees' % (time.time() - t0, sr.hot_spot()), flush=True)
    for i, n in enumerate(todo):
        if time.time() - t0 > minutes * 60:
            print('time is up;', len(todo) - i, 'left', flush=True)
            break
        t, at, mat = T[n], time.time(), recipes.material(T[n])
        strength, weight, until, _ = MATERIAL[mat]
        seed = art.name_key(n) & 0x7fffffff
        base = np.asarray(Image.open(os.path.join(art.WORK, 'done', n + '.png'))).astype(np.float32) / 255
        y = remaster.paint(recipes.image(t), t.modes, base, net, prompt(mat), NEGATIVE, seed, strength, weight, until)
        np.save(f'{OUT}/{n}.part.npy', (y * 255 + .5).astype(np.uint8))
        os.replace(f'{OUT}/{n}.part.npy', f'{OUT}/{n}.npy')
        with open(f'{OUT}/{n}.txt', 'w') as f:
            f.write(f'{n}\t{MODEL}\tseed {seed}\tstrength {strength}\tcontrol {weight} until {until}\t20 steps, guidance 6\t{prompt(mat)}\tnot: {NEGATIVE}\n')
        print(f'{i + 1}/{len(todo)} {n} {mat} {y.shape[1]}x{y.shape[0]} {time.time() - at:.0f} s, {sr.hot_spot()} degrees, '
              f'{net.torch.cuda.max_memory_allocated() >> 20} MB', flush=True)


if __name__ == '__main__':
    main()
