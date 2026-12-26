#!/usr/bin/env python3
"""make.py - the game's own movies (AVIS/*.AVI) as .moflex for the 3DS.

  python3 tools/moflex/make.py AVIDIR OUTDIR [quantizer]

Your movies stay yours: nothing is bundled, and what comes out belongs in 3ds/tnp/AVIS/ on the card of the one who has the game. Needs
ffmpeg and a C compiler. The picture is as wide as the upper screen (400) and as high as the game shows it there (a row of 200 is 1.2 of the
screen's 240), scaled here once and well instead of there every time; the fades, ten pictures out of black and back (0x414b60), are in it.

What is newer than its movie and than these tools is left alone, so the 3DS build runs this every time ("make movies" there).

Provenance: original.
"""
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
WIDE, LINES, FADE = 400, 240, 10


def run(*a):
    return subprocess.run(a, check=True, stdout=subprocess.PIPE, text=True).stdout


def target(out, name):
    return os.path.join(out, name.rsplit('.', 1)[0].upper() + '.moflex')


def main():
    src, out, q = sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else '24'
    os.makedirs(out, exist_ok=True)
    third = os.path.join(HERE, '../../src/third_party/mobiclip')
    age = max(os.path.getmtime(os.path.join(d, f)) for d in (HERE, third) for f in os.listdir(d) if f.endswith(('.py', '.c', '.h')))
    names, all_ = [], sorted(f for f in os.listdir(src) if f.lower().endswith('.avi'))
    for name in all_:
        to = target(out, name)
        if not os.path.exists(to) or os.path.getmtime(to) < max(age, os.path.getmtime(os.path.join(src, name))):
            names.append(name)
    print(f'movies: {len(all_)}, {len(names)} to make', flush=True)
    if not names:
        return
    with tempfile.TemporaryDirectory(dir=out) as d:
        enc = d + '/enc'
        subprocess.run(['cc', '-std=c11', '-O2', HERE + '/moflex_enc.c', '-lm', '-o', enc], check=True)
        for name in names:
            path, to = os.path.join(src, name), target(out, name)
            v = json.loads(run('ffprobe', '-v', 'error', '-show_streams', '-of', 'json', path))['streams']
            sound = [s for s in v if s['codec_type'] == 'audio']
            v = [s for s in v if s['codec_type'] == 'video'][0]
            n, w, h = int(v['nb_frames']), int(v['width']), int(v['height'])
            num, den = map(int, v['r_frame_rate'].split('/'))
            high = min(LINES, round(h * WIDE / w * (LINES / 200) / (WIDE / 320)))
            whole = (high + 15) // 16 * 16
            k = f"if(lt(N,{FADE}),N/10,if(gte(N,{n - 1 - FADE}),({n - 1}-N)/10,1))"
            pic = (f"format=rgb24,geq=r='r(X,Y)*({k})':g='g(X,Y)*({k})':b='b(X,Y)*({k})',scale={WIDE}:{high}:flags=lanczos+accurate_rnd:"
                   f"out_color_matrix=bt601:out_range=tv,pad={WIDE}:{whole}:0:{(whole - high) // 2}:black,format=yuv420p")
            subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', path, '-map', '0:v', '-fps_mode', 'cfr', '-r', v['r_frame_rate'], '-vf', pic, '-frames:v', str(n), '-f', 'rawvideo', d + '/v'], check=True)
            if sound:
                subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', path, '-map', '0:a', '-ac', '1', '-f', 's16le', d + '/a'], check=True)
            # an empty picture means "the same again"; ffmpeg leaves it out, and cfr puts it back
            assert os.path.getsize(d + '/v') == n * WIDE * whole * 3 // 2, name + ': not as many pictures as it says'
            said = run(enc, str(WIDE), str(whole), str(round(num / den)), q, d + '/v', d + '/a' if sound else '-',
                       sound[0]['sample_rate'] if sound else '0', d + '/m')
            os.replace(d + '/m', to)
            print(f'{name}: {said.strip()}, {os.path.getsize(path) >> 10} -> {os.path.getsize(to) >> 10} KB', flush=True)


if __name__ == '__main__':
    main()
