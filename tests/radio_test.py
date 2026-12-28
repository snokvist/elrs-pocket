#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""radio_test.py RADIO: the radio program on a chip that is only memory (fake_chip.cpp), with sticks over pseudo terminals.
What must never happen: armed on the air without having been disarmed before; old packets; a stop that does not stop."""
import os
import pty
import subprocess
import sys
import threading
import time

FAIL = []


def frame(ch):
    p = sum(c << 11 * i for i, c in enumerate(ch)).to_bytes(22, "little")
    c = 0
    for x in b"\x16" + p:
        c ^= x
        for _ in range(8):
            c = (c << 1 ^ 0xD5) & 255 if c & 128 else c << 1
    return bytes([0xEE, 24, 0x16]) + p + bytes([c])


SAFE = frame([992, 992, 172, 992, 191] + [191] * 11)
ARMED = frame([992, 992, 1500, 992, 1792] + [191] * 11)


class Radio:
    def __init__(self, name, start=0.2, source="usb", **env):
        self.name, self.log, self.t0 = name, [], time.monotonic()
        self.usb, a = pty.openpty()
        self.uart, b = pty.openpty()
        for f in (self.usb, self.uart):
            os.set_blocking(f, False)
        self.near, self.back = (a, b), b""  # back: what came out of the port the sticks go into
        self.p = subprocess.Popen([sys.argv[1], "--usb", os.ttyname(a), "--uart", os.ttyname(b)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1,
                                  env={**os.environ, "START": str(start), **env})
        for f, cut in ((self.p.stdout, 0), (self.p.stderr, 1)):
            threading.Thread(target=self.read, args=(f, cut), daemon=True).start()
        self.say("phrase one", "uart 420000", "source " + source)

    def read(self, f, cut):
        for l in f:
            self.log.append((time.monotonic() - self.t0, l.split()[cut:]))

    def say(self, *lines):
        for l in lines:
            self.p.stdin.write(l + "\n")

    def feed(self, what, secs, port=None, echo=False):
        port = port or self.usb
        end = time.monotonic() + secs
        while time.monotonic() < end:
            if what:
                os.write(port, what)
            time.sleep(0.02)
            for f in (self.usb, self.uart):
                try:
                    b = os.read(f, 65536)
                    if f == port:
                        self.back += b
                        if echo:
                            os.write(f, b)
                except BlockingIOError:
                    pass

    def now(self):
        return time.monotonic() - self.t0

    def lines(self, word, since=0):
        return [(t, l[1:]) for t, l in list(self.log) if l and l[0] == word and t >= since]

    def air(self, since=0):
        return [(t, int(a[1])) for t, a in self.lines("air", since)]

    def check(self, ok, what):
        if not ok:
            FAIL.append(f"{self.name}: {what}")

    def end(self):
        t = time.monotonic()
        self.p.stdin.close()
        self.p.wait(10)
        time.sleep(0.05)
        self.check(time.monotonic() - t < 3.5, "slow to end")
        self.check(not self.lines("stale") and not self.lines("garbage"), "old packets on the air")
        on = False  # each time on the air begins disarmed
        first = True
        for t, l in list(self.log):
            if l and l[0] == "begin":
                first = True
            if l and l[0] == "air":
                self.check(not (first and l[2] == "1"), "armed from the first packet on")
                first = False


def silence():
    r = Radio("silence while armed")
    r.say("mode tx")
    r.feed(ARMED, 0.6)
    r.check(not r.lines("begin"), "it began although armed")
    r.feed(SAFE, 1)
    r.feed(ARMED, 0.6)
    r.check(r.air() and r.air()[-1][1] == 1, "not armed when it should be")
    r.feed(None, 0.9)
    t = r.now()
    r.feed(ARMED, 1.5)
    r.check(not any(a for _, a in r.air(t)), "armed again by itself after a silence")
    r.feed(SAFE, 1)
    r.feed(ARMED, 0.5)
    r.check(r.air()[-1][1] == 1, "does not come back after a silence")
    r.end()


def short_silence():
    r = Radio("disarmed after a silence")  # comes back disarmed before the chip has ended it: the same run goes on
    r.say("mode tx")
    r.feed(SAFE, 1), r.feed(ARMED, 1.5), r.feed(None, 0.8), r.feed(SAFE, 0.3)
    r.check(len(r.lines("begin")) == 1 and r.air()[-1][0] > r.now() - 0.1, "the run did not go on")
    r.end()


def armed_in_start():
    r = Radio("armed while the chip starts", start=0.8)
    r.say("mode rx")
    time.sleep(1.2)
    r.say("mode tx")
    r.feed(SAFE, 0.3), r.feed(ARMED, 2)
    r.check(r.lines("begin") and not any(a for _, a in r.air()), "armed right after the start")
    r.end()


def echo():
    r = Radio("its own frames come back", source="uart")
    r.say("mode tx")
    r.feed(SAFE, 1, r.uart), r.feed(ARMED, 0.5, r.uart), r.feed(None, 1.8, r.uart, echo=True)
    r.check(r.air() and r.air()[-1][0] < r.now() - 0.8, "an echo keeps the sticks alive")
    r.end()


def cancelled():
    r = Radio("stopped during the start", start=0.8)
    r.say("mode rx")
    time.sleep(1.2)
    r.say("mode tx")
    r.feed(SAFE, 0.4)
    r.say("mode off")
    r.feed(SAFE, 1.3)
    r.check(not r.lines("begin"), "went on the air after it was stopped")
    r.check([l for _, l in r.lines("state")][-1] == ["off"], "not off")
    r.end()


def stopped():
    r = Radio("stopped while armed")
    r.say("mode tx")
    r.feed(SAFE, 1), r.feed(ARMED, 0.5)
    r.say("mode off")
    t = r.now()
    r.feed(ARMED, 0.8)
    a = r.air(t + 0.08)
    r.check(8 <= len(a) <= 16 and not any(x for _, x in a) and a[-1][0] < t + 0.5, f"not disarmed and gone: {len(a)} packets")
    r.end()


def held_up(rate, ms, bye, **at):
    # the program does not get on for a while right after the first disarmed packet: what is in store on the chip then must not say armed
    r = Radio(f"held up {ms} ms at {rate} Hz{', stopped' if bye else ''}{' ' + str(at) if at else ''}", HELD_UP=str(ms), **at)
    r.say(f"rate {rate}", "mode tx")
    r.feed(SAFE, 1.3), r.feed(ARMED, 0.5)
    if bye:
        r.say("mode off")
    r.feed(ARMED if bye else SAFE, 0.8)
    a = "".join(str(x) for _, x in r.air())
    r.check(len(r.lines("held")) == 1 and "1" in a, "nothing was tried")
    r.check("1" not in a[a.find("1"):].lstrip("1"), f"armed again after disarmed: {a[a.find('1'):].lstrip('1')[:30]}")
    r.end()


def held_up_at_change(ms):
    # before the change from the last rate it announced on: up to a second the run goes on, after that the chip has ended it, and it begins again at once
    r = Radio(f"held up {ms} ms at the change of rate", HELD_UP=str(ms), HELD_AT="rate")
    r.say("mode tx")
    r.feed(SAFE, 3.6 + ms * 1e-3)
    begun, held = len(r.lines("begin")), r.lines("held")
    r.check(len(held) == 1 and begun == (1 if ms < 900 else 2) and not r.lines("error"), f"begun {begun} times, {r.lines('error')}")
    if held:
        t = held[0][0] + ms * 1e-3
        r.check(any(x < t + 2 for x, _ in r.air(t)), "nothing on the air for 2 s after it")
    r.end()


def quick_arm(rate, ms, silence):
    # AUX1 high right after it began, or right after the sticks came back: the first tenth of a second on the air says disarmed all the same
    r = Radio(f"armed {ms} ms after {'a silence' if silence else 'it began'}, {rate} Hz")
    r.say(f"rate {rate}", "mode tx")
    if silence:
        r.feed(SAFE, 1.5), r.feed(ARMED, 0.5), r.feed(None, 0.75)
    t, n = r.now(), len(r.lines("state"))
    while not silence and ["sending"] not in [l for _, l in r.lines("state")] and r.now() < t + 4:
        os.write(r.usb, SAFE), time.sleep(0.001)
    t = r.now()
    if silence:
        os.write(r.usb, SAFE)
    time.sleep(ms * 1e-3)
    r.feed(ARMED, 0.6)
    air = r.air(t)
    a = [x for _, x in air]
    # (or none at all: it has seen no low AUX1 then, and waits for one)
    r.check(not a or (a[0] == 0 and a[-1] == 1), f"AUX1 on the air: {a[:12]} .. {a[-3:]}")
    armed = [at for at, x in air if x]
    r.check(not armed or (armed[0] - air[0][0] > 0.075 and a.index(1) >= 4), f"armed {1e3 * (armed[0] - air[0][0]) if armed else 0:.0f} ms and {a.index(1) if armed else 0} packets after the first")
    r.end()


def too_long():
    r = Radio("sticks that stop coming")
    r.say("rate 250", "mode tx")
    r.feed(SAFE, 1.5)
    t = r.now()
    r.feed(None, 1.0)
    last = max([x for x, _ in r.air()] + [x for x, _ in r.lines("sync")])
    r.check(0.4 < last - t < 0.65, f"sent for {last - t:.2f} s more")
    r.end()


def input_ends():
    r = Radio("the app is gone")
    r.say("rate 250", "mode tx")
    r.feed(SAFE, 1.3), r.feed(ARMED, 0.5)
    r.p.stdin.close()
    t = r.now()
    r.p.wait(5)
    r.check(r.now() - t < 1, f"ends after {r.now() - t:.1f} s")
    time.sleep(0.05)
    a = [x for _, x in r.air(t + 0.03)]
    r.check(len(a) > 30 and not any(a), "its last packets do not say disarmed")
    r.end()


def stop_in_wait():
    r = Radio("stopped while it waits for the receiver")
    r.say("rate 150", "mode tx")
    r.feed(SAFE, 1.3)
    r.say("mode off", "rate 500", "mode tx")
    r.feed(SAFE, 1.5)
    r.say("mode off")
    t = r.now()
    r.feed(SAFE, 4.5)
    r.check(not r.lines("begin", t - 1.4) and r.lines("state")[-1][1] == ["off"] and r.lines("state")[-1][0] < t + 0.3, "does not stop at once")
    r.end()


def timing():
    # a radio that does not follow them, 20 ms a frame at 50 Hz: they say how long before they were needed its sticks came, less 0.3 ms
    r = Radio("timing frames")
    r.say("mode tx")
    r.feed(SAFE, 1.2)
    off, wrote, buf = [], 0, b""
    for _ in range(130):
        os.write(r.usb, SAFE)
        wrote, end = time.monotonic(), time.monotonic() + 0.02
        while time.monotonic() < end:
            time.sleep(0.0003)
            try:
                buf = (buf + os.read(r.usb, 4096))[-256:]
            except BlockingIOError:
                continue
            i = buf.find(b"\xc8\x0d\x3a")
            if 0 <= i <= len(buf) - 15:
                off.append((int.from_bytes(buf[i + 10:i + 14], "big", signed=True) / 1e4, 1e3 * (time.monotonic() - wrote)))
                buf = b""
    r.check(8 <= len(off) <= 15, f"{len(off)} in 2.6 s")
    wrong = [x for x in off if abs(x[0] + 0.3 - x[1]) > 1.5]
    r.check(len(wrong) <= len(off) // 4, f"what they say and what was, ms: {[(round(a, 1), round(b, 1)) for a, b in off]}")
    r.end()


def too_hot():
    r = Radio("too hot at the start", HOT="1")
    r.say("mode tx")
    r.feed(SAFE, 1.5)
    r.check(any("hot:" in l for _, l in r.lines("error")) and not r.air(), f"says {r.lines('error')}")
    r.end()


def stands_still():
    r = Radio("the chip stands still", FROZEN="60")
    r.say("mode tx")
    r.feed(SAFE, 2.8)
    r.check(len(r.lines("error")) == 1 and [l for _, l in r.lines("state")][-1] == ["off"], "is not noticed")
    r.end()


def early_stop():
    r = Radio("stopped while it announces its rate")
    r.say("mode tx")
    while not r.lines("begin") and r.now() < 3:
        r.feed(SAFE, 0.02)
    r.say("mode off")
    t = r.now()
    r.feed(SAFE, 0.8)
    r.check(not r.air() and r.lines("sync") and r.lines("sync")[-1][0] < t + 0.2 and r.lines("end") and not r.lines("error"), "goes on")
    r.end()


def other_rate():
    r = Radio("another rate")
    r.say("rate 150", "mode tx")
    r.feed(SAFE, 1.3)
    r.say("mode off", "rate 500", "mode tx")
    t = r.now()
    r.feed(SAFE, 6)
    begun = [x for x, _ in r.lines("begin", t)]
    r.check(len(begun) == 1 and 4.2 < begun[0] - t < 5.5 and len(r.air(begun[0])) > 100, "does not wait for the receiver, or does not come back")
    r.end()


def damaged():
    r = Radio("damaged tones", DAMAGED="1")
    r.say("mode tx")
    r.feed(SAFE, 1.5)
    r.check(len(r.lines("begin")) == 1 and not r.air() and not r.lines("sync"), "sent although the tones are damaged, or tried again")
    r.check(len(r.lines("error")) == 1 and [l for _, l in r.lines("state")][-1] == ["off"], "does not say so and stop")
    r.end()


def count():
    r = Radio("the count of packets")
    r.say("mode tx")
    r.feed(SAFE, 1), r.feed(None, 0.8), r.feed(SAFE, 0.5)
    r.say("mode off")
    r.feed(SAFE, 0.7)
    sent = len(r.air()) + len(r.lines("sync"))
    r.check(len(r.lines("done")) == 1 and int(r.lines("done")[0][1][1]) == sent, f"{sent} on the air, it says {r.lines('done')}")
    r.end()


def newest(rate):
    # like a radio's module: a packet has the sticks of the last moment, at every rate, and the radio is told when that is
    r = Radio(f"the newest sticks, {rate} Hz")
    r.say(f"rate {rate}", "mode tx")
    r.feed(SAFE, 1)
    late = []
    for i in range(12):
        r.feed(SAFE, 0.05 + i * 0.0017)
        t = r.now()
        r.feed(ARMED, 0.09)
        on = [a for a, x in r.air(t) if x]
        late.append(on[0] - t if on else 9)
    slot = 1 / rate
    # (a sync packet can lie between, and other programs run here too: not the slowest)
    r.check(sorted(late)[8] < slot + 0.006, f"old sticks: {[round(1e3 * x, 1) for x in late]} ms")
    t = r.now()
    r.feed(SAFE, 0.5)
    n = len(r.air(t)) + len(r.lines("sync", t))
    r.check(abs(n - 0.5 * rate) < 0.04 * rate + 2, f"{n} packets in half a second")
    # before it began, it told receivers at each other rate where to go
    told = {(int(l[2]), int(l[4])) for _, l in r.lines("sync") if len(l) > 2}
    r.check(told == {({50: 9, 100: 8, 250: 6, 333: 5}[rate], x) for x in {50, 100, 150, 250, 333, 500} - {rate}}, f"does not announce its rate: {told}")
    i = r.back.find(b"\xc8\x0d\x3a\xea\xee\x10")
    r.check(i >= 0 and int.from_bytes(r.back[i + 6:i + 10], "big") == {50: 200000, 100: 100000, 250: 40000, 333: 30030}[rate], "the radio is not told when")
    r.end()


def in_turns():
    r = Radio("receive and transmit in turns")
    for _ in range(2):
        r.say("mode rx")
        r.feed(None, 0.5)
        r.say("mode tx")
        r.feed(SAFE, 1)
    r.check(len(r.lines("listen")) == 2 and len(r.lines("begin")) == 2 and not r.lines("error"), "does not change over")
    r.end()


def new_phrase():
    r = Radio("a new phrase")
    r.say("mode rx")
    time.sleep(0.6)
    r.say("mode off", "phrase two", "mode rx")
    time.sleep(0.8)
    r.check(len(r.lines("listen")) == 2, "goes on with the old phrase")
    r.end()


tests = [silence, short_silence, armed_in_start, echo, cancelled, stopped, damaged, count, in_turns, new_phrase, too_hot, stands_still, early_stop, other_rate, too_long, input_ends, stop_in_wait, timing]
tests += [lambda q=q: held_up_at_change(q) for q in (120, 800, 1300)]
tests += [lambda a=a: quick_arm(*a) for a in ((500, 0, False), (500, 3, False), (250, 4, False), (50, 5, False), (500, 1, True), (250, 3, True), (333, 0, False), (100, 4, False), (333, 2, True))]
tests += [lambda a=a: held_up(*a) for a in ((50, 60, False), (150, 30, False), (250, 12, False), (500, 6, False), (500, 30, False), (250, 30, True), (500, 30, True), (100, 40, False), (333, 30, False), (333, 30, True))]
tests += [lambda a=a: held_up(*a, HELD_AT="newest") for a in ((50, 60, False), (150, 30, False), (250, 30, False), (500, 30, False), (250, 30, True), (100, 40, False), (333, 30, False), (333, 30, True))]
tests += [lambda q=q: newest(q) for q in (50, 100, 250, 333)]
threads = [threading.Thread(target=f) for f in tests]
for t in threads:
    t.start()
for t in threads:
    t.join()
print("\n".join(FAIL) or "ok")
sys.exit(bool(FAIL))
