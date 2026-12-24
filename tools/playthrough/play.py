#!/usr/bin/env python3
"""play.py: play a route of plans one after the other, from the main menu.

    play.py --bot playbot --vpk TNP.VPK --vpk MAPS.VPK --out DIR [--seeds 6] [--jobs 4]
            [--resume KEYS] PLAN [PLAN...]

Fights are close and the bot is no marksman, so every plan is tried with several seeds (they
only change the rhythm in which it dodges) and the attempt that arrives with the most health
goes on. Each attempt replays the keys so far and appends its own: DIR/route.keys is one
unbroken key script from the main menu to the end. Nothing is saved, loaded or repeated in it.

Provenance: original.
"""
import argparse, os, re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bot', required=True)
    ap.add_argument('--vpk', action='append', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--seeds', type=int, default=6)
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--timeout', type=int, default=900)
    ap.add_argument('--resume', help='keys that lead up to the first plan')
    ap.add_argument('--enough', type=int, default=500, help='health with which no further seed is tried')
    ap.add_argument('--botopt', action='append', default=[], help='an option for the bot, e.g. --botopt=--flics')
    ap.add_argument('plans', nargs='+')
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    keys = os.path.abspath(a.resume) if a.resume else None
    vpk = [x for v in a.vpk for x in ('--vpk', os.path.abspath(v))]

    def attempt(job):
        n, plan, seed, prefix = job
        stem = f'{out}/{n:02d}_{os.path.basename(plan)}_{seed}'
        cmd = [os.path.abspath(a.bot), '--plan', plan, '--record', stem + '.keys', '--seed', str(seed)]
        cmd += (['--prefix', prefix] if prefix else []) + vpk + ['--menu'] + a.botopt
        with open(stem + '.log', 'w') as log:
            try:
                rc = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, cwd=out, timeout=a.timeout).returncode
            except subprocess.TimeoutExpired:
                rc = -1
        text = open(stem + '.log', errors='replace').read()
        end = re.findall(r'BOT f(\d+) (\S+) step \d+ \(line \d+ end\) hp=(-?\d+)', text)
        if rc < 0 and end and 'PLAN DONE' in text and 'SCRIPTS: live=' in text:
            print(f'  {os.path.basename(stem)}: played to the end, then died in the shutdown (signal {-rc})', flush=True)
            rc = 0                                   # the record is flushed every frame: it is whole
        faults = re.findall(r'faults=(\d+)', text)
        inside = [l for l in text.split('\n') if l.startswith('INSIDE')]
        with open(out + '/notes.txt', 'a') as f:
            why = re.findall(r'BOT f.*FAILED: .*', text)
            print(os.path.basename(stem), 'rc', rc, 'faults', faults[-1:] or '?', 'inside', len(inside), inside[-1:],
                  why[-1] if why else (end[-1] if end else 'no end'), file=f)
        with open(stem + '.log', 'w') as f:              # the tail is enough
            f.write('\n'.join([l for l in text.split('\n') if re.match(r'BOT|HURT|RIDE|INSIDE|HIT|PROBE|NEAR|COLU|TOUCH|MAP|CARRY|MEMB', l) or 'LEVEL' in l or 'FAULT' in l or 'faults=' in l][-1500:]))
        if faults and faults[-1] != '0':
            print(f'  {os.path.basename(stem)}: SCRIPT FAULTS {faults[-1]}', flush=True)
        if rc != 0 or not end:
            why = re.findall(r'FAILED: .*', text)
            return None, stem, why[-1] if why else f'rc {rc}'
        frame, level, hp = end[-1]
        return (int(hp), -int(frame), level), stem, ''

    for n, plan in enumerate(a.plans):
        if not os.path.exists(plan):
            plan = f'{HERE}/plans/{plan}.plan'
        plan = os.path.abspath(plan)                     # the bot runs in OUT
        best = None
        for first in range(0, a.seeds, a.jobs):
            jobs = [(n, plan, s, keys) for s in range(first, min(first + a.jobs, a.seeds))]
            with ThreadPoolExecutor(a.jobs) as pool:
                got = list(pool.map(attempt, jobs))
            for score, stem, why in got:
                if score is None:
                    print(f'  {os.path.basename(stem)}: {why}', flush=True)
                elif best is None or score > best[0]:
                    best = (score, stem)
            if best and best[0][0] >= a.enough:
                break
        if best is None:
            print(f'{os.path.basename(plan)}: no attempt got through')
            return 1
        (hp, frame, level), stem = best
        print(f'{os.path.basename(plan):28s} now in {level:9s} frame {-frame:6d} ({-frame / 30.0:6.0f} s)  health {hp}  [{os.path.basename(stem)}]', flush=True)
        keys = stem + '.keys'
        odd = [l for l in open(keys) if not re.fullmatch(r'\d+ (down|up) \S+\n', l)]
        if odd:
            print(f'{keys}: not a plain key record: {odd[0].strip()}')
            return 1
        shutil.copy(keys, out + '/route.keys')
        for f in os.listdir(out):                        # the attempts that led nowhere
            if f.startswith(f'{n:02d}_') and not f.startswith(os.path.basename(stem) + '.'):
                os.remove(f'{out}/{f}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
