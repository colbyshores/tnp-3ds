#!/usr/bin/env python3
"""Whole network games on this PC: a host and joining machines, each a process, over 127.0.0.1, played by the computer.

usage: engine_net_match.py ENGINE TNP.VPK MAPS.VPK WORKDIR [test...]
What each machine drew is compared with what the host had at that moment (--net-trace, the clock of the host's states).
The tests run two at a time and take about a minute. Exit status 1 on any failure.

Provenance: original.
"""
import bisect
import os
import re
import signal
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

ENGINE, PACKS, WORK = os.path.abspath(sys.argv[1]), [os.path.abspath(p) for p in sys.argv[2:4]], os.path.abspath(sys.argv[4])
PORT = 21000 + os.getpid() % 4000 * 10
FAILS = []


def check(name, ok, what):
    if not ok:
        FAILS.append(name)
        print("FAIL %s: %s" % (name, what))


class Machine:
    def __init__(self, test, name, frames, args, script=None):
        self.path = os.path.join(WORK, test)
        os.makedirs(self.path, exist_ok=True)
        self.log = os.path.join(self.path, name + ".txt")
        cmd = [ENGINE, "--vpk", PACKS[0], "--vpk", PACKS[1], "--map", "MAPS\\KAW1.VBM", "--name", name, "--local", "--net-trace",
               "--frames", str(frames)] + args
        if script:
            with open(os.path.join(self.path, name + ".keys"), "w") as f:
                f.write(script)
            cmd += ["--script", name + ".keys"]
        self.p = subprocess.Popen(cmd, cwd=self.path, stdout=open(self.log, "w"), stderr=subprocess.STDOUT,
                                  env=dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy"))

    def text(self):
        with open(self.log, errors="replace") as f:
            return f.read()

    def wait_for(self, words, seconds):
        end = time.time() + seconds
        while time.time() < end:
            if words in self.text():
                return True
            if self.p.poll() is not None:
                return words in self.text()
            time.sleep(0.1)
        return False

    def end(self, test, killed=False):
        try:
            rc = self.p.wait(timeout=60)
        except subprocess.TimeoutExpired:
            self.p.kill()
            rc = "never ended"
        if not killed:
            check(test, rc == 0, "%s: exit %s" % (self.log, rc))
            check(test, "faults=0" in self.text(), "%s: script faults" % self.log)
        return self.text()


def places(text):
    d = {}
    for m in re.finditer(r"NETAT e=(\d+) ms=(\d+) p=(\d+) slot=(\d+) (\S+) (\S+) (\S+)", text):
        d.setdefault((int(m[1]), int(m[3])), []).append((int(m[2]), float(m[5]), float(m[6]), float(m[7]), int(m[4])))
    return d


def compare(test, host, guest, who, least):
    """Every actor of a player the guest drew, against where the host had him at that time. Units of the world."""
    h, g = places(host), places(guest)
    off, wrong, n = [], 0, 0
    for k in g:
        if k not in h:
            wrong += len(g[k])
            continue
        t = [x[0] for x in h[k]]
        for x in g[k]:
            i = bisect.bisect_left(t, x[0])
            if i == 0 or i >= len(t):
                continue
            a, b = h[k][i - 1], h[k][i]
            if max(abs(b[j] - a[j]) for j in (1, 2, 3)) > 100:      # put somewhere else in between
                continue
            f = (x[0] - a[0]) / max(1, b[0] - a[0])
            n += 1
            off.append(max(abs(a[j] + (b[j] - a[j]) * f - x[j]) for j in (1, 2, 3)))
    off.sort()
    check(test, n >= least and wrong == 0, "%s drew %d places, %d of nobody" % (who, n, wrong))
    if off:
        print("  %-9s %-6s %5d places of players drawn: %.1f units off in the middle, %.1f at 95 %%" %
              (test, who, n, off[len(off) // 2], off[int(len(off) * 0.95)]))
        check(test, off[len(off) // 2] < 1.0 and off[int(len(off) * 0.95)] < 12.0, "%s drew them elsewhere" % who)


def last(text, key):
    m = re.findall(r"NET END: .*?\b%s=(\S+)" % key, text)
    return m[-1] if m else ""


def scores(text):
    """name -> score, of the last full second."""
    m = re.findall(r"NET: role=.*players=(\S*)", text)
    return dict(re.findall(r"\d+:([^:,]+):(-?\d+)", m[-1])) if m else {}


def t_match(test, port):
    host = Machine(test, "Host", 1500, ["--host", "KAW3", "--bots", "1", "--port", port, "--net-bad", "5", "40", "30"])
    check(test, host.wait_for("open to others", 15), "the host does not open")
    a = Machine(test, "Ann", 1150, ["--join", "127.0.0.1", "--bot", "--port", port, "--net-bad", "5", "40", "30"])
    time.sleep(4)
    b = Machine(test, "Ben", 500, ["--join", "127.0.0.1", "--bot", "--port", port])       # comes late, leaves early
    ta, tb, th = a.end(test), b.end(test), host.end(test)
    compare(test, th, ta, "Ann", 1500)
    compare(test, th, tb, "Ben", 800)
    check(test, set(scores(ta)) >= {"Host", "Bishop", "Ann"}, "Ann sees %s" % scores(ta))
    check(test, "Ben left the game" in th and "Ann joins the game" in th, "nobody said who came and went")
    for name, t in (("Ann", ta), ("Ben", tb)):
        check(test, "nonsense=0" in t.split("NET END")[-1], "%s could not read something" % name)
        off = float(last(t, "off").split("/")[0] or 99)
        print("  %-9s %-6s own player %s units from the host's (middle/most), %s corrections" % (test, name, last(t, "off"), last(t, "corrections")))
        check(test, off < 8.0, "%s's own player is not where the host has him" % name)


def t_levels(test, port):
    host = Machine(test, "Host", 1100, ["--host", "KAW3", "--port", port],
                   "420 cmd hostmap KAW1 1\n1000 cmd disconnect\n")
    check(test, host.wait_for("open to others", 15), "the host does not open")
    a = Machine(test, "Ann", 1300, ["--join", "127.0.0.1", "--bot", "--port", port])
    ta, th = a.end(test), host.end(test)
    check(test, "in the level KAW3" in ta and "in the level KAW1" in ta, "Ann did not follow to the next level")
    check(test, "over: The host has left" in ta, "Ann was not told that the host has left")
    compare(test, th, ta, "Ann", 500)


def t_alone(test, port):
    host = Machine(test, "Host", 700, ["--host", "KAW3", "--port", port], "380 cmd map KAW1\n")
    check(test, host.wait_for("open to others", 15), "the host does not open")
    a = Machine(test, "Ann", 600, ["--join", "127.0.0.1", "--bot", "--port", port])
    ta, th = a.end(test), host.end(test)
    check(test, "in the level KAW3" in ta and "over: The host plays alone now" in ta, "Ann was not told that he plays alone")


def keys(at, *names):
    """Those keys one after the other from frame `at` on."""
    return "".join("%d tap %s\n" % (at + 6 * i, k) for i, k in enumerate(names))


def t_menu(test, port):
    """Alone, before the others: it takes the first game that is found."""
    host = Machine(test, "Host", 1000, ["--menu", "--port", port], keys(20, "down", "enter", "enter", "enter"))
    check(test, host.wait_for("open to others", 15), "Host Game does not start one")
    a = Machine(test, "Ann", 700, ["--menu"],
                keys(20, "down", "enter", "down", "enter") + keys(150, "up", "enter") + keys(560, "esc", "down", "enter", "enter"))
    ta, th = a.end(test), host.end(test)
    check(test, "in the level KAW3" in ta, "Ann did not get in by the menu")
    check(test, {"Host", "Bishop", "Mack", "Ann"} == set(scores(ta.split("NET END")[0])), "Ann sees %s" % scores(ta))
    check(test, "NET END: role=client" in ta and "Ann left the game" in th, "Leave the Game does not")


def t_nobody(test, port):
    a = Machine(test, "Ann", 500, ["--join", "127.0.0.1", "--bot", "--port", port])
    check(test, "over: Nobody answers there" in a.end(test), "nobody there, and she was not told")


def t_chat(test, port):
    """What one says, everybody hears, also over a bad line: "Ann: all; echo ran" has 18 letters, and is no command; "Host: so, it is" 15, "Ben: me" 7."""
    host = Machine(test, "Host", 1500, ["--host", "KAW3", "--port", port], "800 cmd say so, it is\n")
    check(test, host.wait_for("open to others", 15), "the host does not open")
    bad = ["--net-bad", "10", "40", "30"]
    a = Machine(test, "Ann", 1200, ["--join", "127.0.0.1", "--bot", "--port", port] + bad, '500 cmd say "all; echo ran"\n')
    b = Machine(test, "Ben", 1200, ["--join", "127.0.0.1", "--bot", "--port", port] + bad, "620 cmd say me\n")
    ta, tb, th = a.end(test), b.end(test), host.end(test)
    who = {n: int(k) for k, n in re.findall(r"(\d):(\w+):", re.findall(r"NET: role=.*players=(\S*)", th)[len(re.findall("NET: role", th)) // 2])}
    for name, n in (("Host", 9), ("Ann", 13), ("Ben", 2)):
        check(test, name in who, "the host has no %s: %s" % (name, who))
        check(test, "CHAT: player %d to all, %d letters" % (who.get(name, -1), n) in th, "the host does not know that %s said something" % name)
    for name, t in (("Host", th), ("Ann", ta), ("Ben", tb)):
        check(test, re.search(r"^(INFO: )?ran$", t, re.M) is None, "%s did what was only said" % name)
    for name, t in (("Ann", ta), ("Ben", tb)):
        check(test, sorted(re.findall(r"CHAT: heard (\d+) letters", t)) == ["15", "18", "7"], "%s heard %s" % (name, re.findall(r"CHAT: .*", t)))


def t_lost(test, port):
    host = Machine(test, "Host", 1000, ["--host", "KAW3", "--port", port])
    check(test, host.wait_for("open to others", 15), "the host does not open")
    a = Machine(test, "Ann", 4000, ["--join", "127.0.0.1", "--bot", "--port", port])
    check(test, a.wait_for("in the level", 15), "Ann does not get in")
    time.sleep(1.5)
    a.p.send_signal(signal.SIGKILL)                     # as when the battery is taken out
    a.end(test, killed=True)
    th = host.end(test)
    check(test, "Ann lost the connection" in th, "the host did not notice")
    check(test, set(scores(th)) == {"Host"}, "she is still in the table: %s" % scores(th))


def t_end(test, port):
    host = Machine(test, "Host", 1900, ["--host", "KAW3", "--players", "2", "--minutes", "0.1", "--port", port])
    check(test, host.wait_for("open to others", 15), "the host does not open")
    a = Machine(test, "Ann", 1700, ["--join", "127.0.0.1", "--bot", "--port", port])
    check(test, a.wait_for("in the level", 15), "Ann does not get in")
    c = Machine(test, "Cid", 200, ["--join", "127.0.0.1", "--bot", "--port", port])
    check(test, "over: The game is full" in c.end(test), "a third one was not refused")
    ta, th = a.end(test), host.end(test)
    check(test, "the game is over" in th, "the time limit did not end it")
    check(test, ta.count("in the level KAW3") >= 2, "the next game did not begin for Ann")


TESTS = {"menu": t_menu, "match": t_match, "levels": t_levels, "lost": t_lost, "end": t_end, "alone": t_alone, "nobody": t_nobody, "chat": t_chat}


def main():
    names = sys.argv[5:] or list(TESTS)
    if "menu" in names:
        t_menu("menu", str(PORT + 100))
    with ThreadPoolExecutor(2) as pool:
        jobs = [pool.submit(TESTS[n], n, str(PORT + i * 2)) for i, n in enumerate(names) if n != "menu"]
        for j in jobs:
            j.result()
    print("engine_net_match: %d tests, %d failures" % (len(names), len(FAILS)))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
