"""moflex_ffmpeg.py ROOT WORKDIR [MOFLEX...] - the 3DS's own movies: what tools/moflex writes is played alike by ffmpeg and by the port, to the
last bit of picture and sound, and damaged ones do no harm. The test movie is made up here; real ones can be given as well.

Provenance: original.
"""
import os
import subprocess
import sys

ROOT, W = sys.argv[1], sys.argv[2]
READER = [ROOT + '/src/pal/common/moflex.c', ROOT + '/src/third_party/mobiclip/mobiclip.c']


def run(*a):
    return subprocess.run(a, check=True, stdout=subprocess.PIPE, text=True).stdout


def main():
    os.makedirs(W, exist_ok=True)
    safe = ['-std=c11', '-Wall', '-Wextra', '-g', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined']
    jobs = [subprocess.Popen(['cc', *a]) for a in (
        [*safe, ROOT + '/src/pal/tests/moflex_dump.c', *READER, '-o', W + '/dump'],
        [*safe, ROOT + '/src/pal/tests/moflex_selftest.c', *READER, '-o', W + '/selftest'],
        ['-std=c11', '-O2', '-Wall', '-Wextra', ROOT + '/tools/moflex/moflex_enc.c', '-lm', '-o', W + '/enc'])]
    assert all(j.wait() == 0 for j in jobs), 'it does not compile'
    files = sys.argv[3:]
    for q, src, w, h in ((14, 'testsrc2=size=160x96:rate=15:duration=2', 160, 96), (30, 'mandelbrot=size=96x80:rate=15', 96, 80),
                         (45, 'testsrc=size=400x208:rate=15:duration=1', 400, 208)):
        run('ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i', src, '-frames:v', '30', '-vf', 'noise=alls=9:allf=t:all_seed=5', '-pix_fmt', 'yuv420p', '-f', 'rawvideo', W + '/v')
        run('ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i', 'sine=frequency=700:sample_rate=22050:duration=2', '-f', 's16le', W + '/a')
        files.append(f'{W}/{q}.moflex')
        said = run(W + '/enc', str(w), str(h), '15', str(q), W + '/v', W + '/a', '22050', files[-1])
        assert float(said.split('PSNR')[1].split()[0]) > (40 if q == 14 else 24), said
    same = 0
    for f in files:
        run(W + '/dump', f, W + '/v1', W + '/a1')
        run('ffmpeg', '-v', 'error', '-y', '-i', f, '-map', '0:v', '-f', 'rawvideo', '-pix_fmt', 'yuv420p', W + '/v2', '-map', '0:a', '-f', 's16le', W + '/a2')
        a, b, c, d = (open(W + n, 'rb').read() for n in ('/v1', '/v2', '/a1', '/a2'))
        same += a == b and c == d and len(a) > 0 and len(c) > 0
    print(f'{same}/{len(files)} movies equal')
    print(run(W + '/selftest', W + '/30.moflex').strip())
    sys.exit(same != len(files))


main()
