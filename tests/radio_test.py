#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""radio_test.py RADIO [4]: the radio program on a chip that is only memory (fake_chip.cpp), with sticks over pseudo terminals.
What must never happen: armed on the air without having been disarmed before; old packets; a stop that does not stop. 4: with ExpressLRS 4 on both sides, all that this can make a difference to."""
import os
import pty
import subprocess
import sys
import threading
import time

FAIL = []
V4 = sys.argv[2:] == ["4"]


def crc(b):
    c = 0
    for x in b:
        c ^= x
        for _ in range(8):
            c = (c << 1 ^ 0xD5) & 255 if c & 128 else c << 1
    return c


def frame(ch):
    p = sum(c << 11 * i for i, c in enumerate(ch)).to_bytes(22, "little")
    return bytes([0xEE, 24, 0x16]) + p + bytes([crc(b"\x16" + p)])


SAFE = frame([992, 992, 172, 992, 191] + [191] * 11)
ARMED = frame([992, 992, 1500, 992, 1792] + [191] * 11)


class Radio:
    def __init__(self, name, start=0.2, source="usb", **env):
        self.name, self.log, self.t0 = name, [], time.monotonic()
        self.usb, a = pty.openpty()
        self.uart, b = pty.openpty()
        for f in (self.usb, self.uart):
            os.set_blocking(f, False)
        self.env = env
        self.near, self.back, self.other = (a, b), b"", b""  # back: what came out of the port the sticks go into; other: of the other one
        self.p = subprocess.Popen([sys.argv[1], "--usb", os.ttyname(a), "--uart", os.ttyname(b)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1,
                                  env={**os.environ, "START": str(start), "VERSION": "4" if V4 else "3", **env})
        for f, cut in ((self.p.stdout, 0), (self.p.stderr, 1)):
            threading.Thread(target=self.read, args=(f, cut), daemon=True).start()
        self.say("phrase one", f"version {4 if V4 else 3}", "uart 420000", "source " + source)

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
                    if f != port:
                        self.other += b
                    else:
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
        self.check("FROZEN" in self.env or len(self.lines("slow")) <= len(self.lines("air")) // 5, "this computer is too slow for the test")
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


def held_up_between(rate):
    # what is in store goes to the chip in two parts where its places begin anew: held up between them, right after it is disarmed. Every second slot
    # is the receiver's, so that it often happens in one of these
    r = Radio(f"held up in the middle of the store at {rate} Hz", HELD_UP="30", HELD_AT="packets", ELRS_RATIO="2")
    r.say(f"rate {rate}", "mode tx")
    r.feed(SAFE, 1.6)
    spans = []
    for _ in range(16):
        r.feed(ARMED, 0.15)
        t = r.now()
        r.feed(SAFE, 0.2)
        spans.append((t, r.now()))
    n = slow = 0
    for t, end in spans:
        a = [x for at, x in r.air(t) if at < end]
        slow += any(at < end for at, _ in r.lines("slow", t))
        n += 0 in a and 1 in a[a.index(0):] and not any(at < end for at, _ in r.lines("slow", t))
    held = [t for t, _ in r.lines("held")]
    r.check(len(held) >= 3 and sum(x for _, x in r.air()) > 16, f"held {len(held)} times: little was tried")
    r.check(not n and slow < 8, f"armed again after disarmed, {n} times of {len(spans)}; this computer was too slow {slow} times")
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


def left_out(r, ring=4096, since=""):
    # what it says once RECEIVE has ended, for the journal
    said = [" ".join(l) for _, l in r.lines("samples")]
    r.check(said == [f"left out by the filter: {r.env.get('LAPPED', 0)} times{since}, at most 70 of {ring} behind; by the CPU: 0 times, at most 0 of {ring} behind"], f"of samples left out it says {said}")


def hears(name, hear, secs, want, gap=None, **env):
    # the receiver: what it hands on, frame by frame, of a radio whose AUX1 is low and AUX2 high; want: channels from the fifth on, and how many frames at least;
    # gap: never so long without one, in s
    r = Radio(name, HEAR=hear, **env)
    r.say("source keys", "mode rx")
    out, at, buf, end = [], [], b"", time.monotonic() + secs + 3 * V4  # (4: its signal takes longer to make, no two packets are the same)
    while time.monotonic() < end:
        time.sleep(0.002)
        for f in (r.usb, r.uart):
            try:
                b = os.read(f, 65536)
                buf += b if f == r.usb else b""
            except BlockingIOError:
                pass
        while len(buf) > 2 and len(buf) >= buf[1] + 2:
            f, buf = buf[:buf[1] + 2], buf[buf[1] + 2:]
            if f[2] == 0x16:
                at.append(time.monotonic())
                out.append(tuple(int.from_bytes(f[3:25], "little") >> 11 * i & 2047 for i in range(16)))
    sticks = [600, 704, 184, 800]
    r.check(all(abs(a - b) < 3 for c in out for a, b in zip(c, sticks)), f"wrong sticks: {[c[:5] for c in out if any(abs(a - b) > 2 for a, b in zip(c, sticks))][:4]}")
    r.check(all(c[4] < 992 for c in out), f"armed, {sum(c[4] >= 992 for c in out)} times")
    for (aux, least) in want:
        least = least * 0.45 if V4 else least  # (every other packet counts)
        n = sum(all(b is None or abs(a - b) < 9 for a, b in zip(c[4:], aux)) for c in out)
        r.check(n >= least, f"{n} frames of {len(out)} with {aux}; others: {[c[4:] for c in out][:: max(1, len(out) // 5)]}")
    r.check(not r.lines("error"), f"it says {r.lines('error')}")
    longest = max([b - a for a, b in zip(at, at[1:])] or [9])
    r.check(gap is None or longest < gap, f"{longest:.2f} s without a frame")
    odd = sum(not any(all(b is None or abs(a - b) < 9 for a, b in zip(c[4:], aux)) for aux, _ in want) for c in out)
    r.check(odd <= len(want) - 1, f"{odd} frames as none of them")
    r.end()
    left_out(r)


def EIGHT(cases):  # in version 4 those with more than 8 channels are for too_many()
    return [c for c in cases if not V4 or all(int(p.split()[1]) <= 8 for p in c[1].split(","))]


def too_many(channels, rate):
    # version 4: only every other packet is sure, and AUX1 or the sticks are in every other one: it says so, and hands nothing wrong on
    r = Radio(f"{channels} channels at {rate} Hz", HEAR=f"{rate} {channels} 6", RATIO="32")
    r.say("source keys", "mode rx")
    r.feed(None, 5.5)
    r.check([a[:4] for _, a in r.lines("error")] == [["the", "radio", "sends", "more"]] and r.lines("state")[-1][1] == ["off"], f"it says {r.lines('error')}, {r.lines('state')[-1:]}")
    out = [[int.from_bytes(f[3:25], "little") >> 11 * i & 2047 for i in range(16)] for f in frames(r.back.replace(b"\xee\x18", b"\xc8\x18"), 0x16)]
    r.check(all(all_near(c, [600, 704, 184, 800, 192, 1800, 904, 1000]) for c in out) and (channels == 12 or not out), f"channels come out: {out[:2]}")
    r.end()


def all_near(c, want):
    return all(b is None or abs(a - b) < 9 for a, b in zip(c, want))


def answers(name, hear, ratio, secs, least, order="on", models="-1", wanted="none", says=(), stop=False, slip=0):
    # the receiver answers the radio: in each slot left free, on its channel, between its packets; and in no other. says: frames from a flight controller, at the UART
    # slip: its counter goes on by so much at once; until its next sync packet says so, a second later at most, they are in other slots.
    # (Version 4 reads nothing until then, and turns the gain down: what it hears here does not get weaker by that, so it seems to be stronger)
    r = Radio(name, HEAR=hear, RATIO=str(ratio), MODELS=models, SLIP=str(slip))
    r.say("source keys", f"models {wanted}", f"answer {order}", "mode rx")
    end = time.monotonic() + secs + V4
    while time.monotonic() < end:
        r.feed(says[0] if says else None, 0.1, r.uart)
    if stop:
        r.say("mode off")
        r.feed(None, 0.3)
    got = r.lines("answer")
    r.check(not r.lines("answer-close"), f"{len(r.lines('answer-close'))} answers too soon after the one before")
    if slip:
        bad = [t for t, a in got if len(a) < 4 or a[2] != "1"]
        r.check(bad and bad[-1] - bad[0] < 1.3 and got[-1][0] - bad[-1] > 1, f"wrong ones from {bad[:1]} to {bad[-1:]}, the last at {got[-1:]}")
        got = [(t, a) for t, a in got if t > bad[-1]] if bad else got
    r.check(bool(r.lines("answering")) == (order == "on" and models in ("-1", wanted)), f"it says {r.lines('answering')[:2]}")
    after = [float(a[0]) for _, a in r.lines("answer-after")]
    r.check(not after or max(after) < 600, f"it goes on for {max(after or [0])} ms after the radio's last packet")
    r.check(not [a for _, a in got if len(a) < 4], "an answer in no free slot, or none was asked for")
    good = [a for _, a in got if len(a) == 4]
    wrong = [a for a in good if a[2] != "1"]
    r.check(not wrong, f"{len(wrong)} of {len(good)} on another channel, or into the radio's packets: {wrong[:3]}")
    r.check(least <= len(good) and (least or not good), f"{len(good)} answers")
    full = good and len(good[0][3]) == 26
    b = [bytes.fromhex(a[3]) for a in good]
    r.check(all(x[0] & 3 < 2 if V4 else x[0] & 3 == 3 for x in b), "one that is no answer")
    link = lambda x: x[0] & 3 == 0 if V4 else x[0] & 4 if full else x[1] & 3 == 1
    stats = [x[1:5] if full else x[2:6] for x in b if link(x)]
    r.check(not least or (stats and all((20 if not slip else 9) < s[0] < 100 and s[1] == s[0] | 128 and s[2] <= 100 for s in stats) and stats[-1][2] > 90), f"it says {[s.hex() for s in stats[::9]]}")
    if says:  # (this radio never says that a piece has come: always the first one, or a new beginning)
        pieces = [x for x in b if (x[0] >> 3 != 30 if full else x[1] & 127 != 126 if V4 else x[1] & 3 == 2)]
        at = lambda x: (5 if link(x) else 1, 11) if full else (6 if link(x) else 2, 7)
        r.check(pieces and all(x[slice(*at(x))] == (b"\xea" + says[0][1:])[:at(x)[1] - at(x)[0]] for x in pieces), f"{len(pieces)} pieces: {[p.hex() for p in pieces[:3]]}")
        r.check(len(pieces) < 0.7 * len(b), f"{len(pieces)} of {len(b)} are pieces: it does not say how it hears any more")
    r.end()
    left_out(r, 1024 if order == "on" else 4096, " since the last answer" if got else "")


def models_new_phrase():
    # another phrase, and no model accepted for it: nothing more is said of the old link, or its model could be accepted for the new one
    r = Radio("another phrase while linked to a model", start=1, HEAR="500 0 6", MODELS="5")
    r.say("source keys", "models 5", "mode rx")
    r.feed(None, 3 + V4)
    r.check(["locked"] in [a for _, a in r.lines("state")], "no link")
    n = len(r.log)
    r.say("mode off", "phrase two", "models none", "mode rx")
    r.feed(None, 1.5)
    said = [l for _, l in r.log[n:] if l and (l[0] == "model" or l == ["state", "other"] or l == ["state", "locked"])]
    r.check(not said, f"said of the old link: {said}")
    r.end()


def models(name, hear, models, wanted, secs, state, least, later=None, only=None):
    # the radio's Model Match: which models' channels are handed on. Model 5's say armed, the others' do not. state: what the app is told, one after another.
    # only: the channels from the fifth on that there may be, whole: nothing of one model in another's
    r = Radio(name, HEAR=hear, MODELS=models)
    least = least * 0.45 if V4 else least
    r.say("source keys", f"models {wanted}", "mode rx")
    r.feed(None, secs)
    if later:
        r.say(f"models {later}")
        r.feed(None, 1)
    says = [" ".join([l[0]] + l[1:]) for _, l in r.log if l and l[0] in ("state", "model") and l[1] != "off"]  # ("off": only if it was quicker than the order)
    r.check(says == ["state searching"] + state, f"it says {says}")
    for port in (r.back, r.other):
        got = [[int.from_bytes(f[3:25], "little") >> 11 * i & 2047 for i in range(16)] for f in frames(port.replace(b"\xee\x18", b"\xc8\x18"), 0x16)]
        ch = [c[4] for c in got]
        odd = [c[4:] for c in got if only and not any(all_near(c[4:], o) for o in only)]
        r.check(not odd, f"{len(odd)} frames are neither model's: {odd[:2]}")
        r.check(not only or all_near(got[0][4:], only[0]) and all_near(got[-1][4:], only[-1]), "not the first model's, then the second's")
        r.check(least <= len(ch) and (least or not ch), f"{len(ch)} frames with channels")
        r.check("5" in f"{wanted} {later}".split() or all(c < 992 for c in ch), f"armed {sum(c > 992 for c in ch)} times by a model that is not wanted")
        if least and "5" in str(later or wanted).split():
            r.check(any(c > 992 for c in ch), "never armed by the model that is wanted")
    shown = [int(l[4]) for _, l in r.lines("ch")]
    r.check(bool(shown) == bool(least) and ("5" in f"{wanted} {later}".split() or all(c < 992 for c in shown)), "the app is shown its channels")
    told = {f[5] for f in frames(r.back, 0x14)}  # link statistics: the quality
    r.check(told == ({0} if not least else {0} | told) and (not least or max(told) > 90), f"the quality is said to be {told}")
    r.end()


L8 = [191, 1800, 904, 1000, 1104, 191, 191, 191, 992, 992, 1792, None]
L12 = [191, 1800, 904, 1000, 1104, 1200, 1304, 1400, 1504, 992, 1792, None]
L16 = [192, 1800, 904, 1000, 1104, 1200, 1304, 1400, 1504, 1600, 1704, 1752]
HYBRID = [191, 1792, 191, 191, 191, 191, 191, 191, 992, 992, 1792, None]


if V4:  # (AUX1 is a channel as the others at 333 and 100 Hz, and channel 14 says "armed", but with 16 there is no room for it)
    L8 = [192, 1800, 904, 1000, 191, 191, 191, 191, 992, 191, 1792, None]
    HYBRID = HYBRID[:9] + [191] + HYBRID[10:]


A5 = lambda l: [1797] + l[1:9] + ([1792] if V4 and l is not L16 else l[9:10]) + l[10:]  # model 5's: AUX1 is high
A2 = lambda l: l[:1] + [191] + l[2:]  # model 2's: AUX2 is low


RATIO = {50: 16, 100: 32, 150: 32, 250: 64, 333: 128, 500: 128}


def frames(b, kind):
    return [f for f in split(b) if f[2] == kind]


def split(b):
    out = []
    while len(b) > 4: # (what the terminal gave back before the program had it comes first)
        f = b[:b[1] + 2]
        if b[0] not in (0xEA, 0xC8) or b[1] > 62 or len(f) < 5 or len(f) != b[1] + 2 or crc(f[2:-1]) != f[-1]:
            b = b[1:]
            continue
        b = b[len(f):]
        out.append(f)
    return out


def answered(rate, gone=False, phrase="one", off=False):
    # a receiver that answers: what it says goes to the radio, as long as it comes
    r = Radio(f"answers at {rate} Hz{' that end' if gone else ''}{'' if phrase == 'one' else ' of another'}{', off' if off else ''}", ANSWER=f"93 -61 7 0.5 {2 if gone else 99} {phrase}")
    r.say(f"rate {rate}", f"answers {'off' if off else 'on'}", "mode tx")
    r.feed(SAFE, 7.5 if gone else 4.5 if rate >= 250 else 5.5)
    r.say("mode off")
    r.feed(SAFE, 0.8)
    heard, back, got = [int(a[0]) for _, a in r.lines("ear")], [a for _, a in r.lines("back")], frames(r.back, 0x14)
    ratio = 0 if off else RATIO[rate]
    codes = {int(a[2]) for _, a in r.lines("sync") if len(a) == 3 and a[1] == "ratio"}
    r.check(codes == {8 - (ratio.bit_length() - 1) if ratio else 0}, f"the receiver is told of {codes}")
    r.check(not r.lines("unheard") and not r.lines("answers:"), "samples were not taken")
    own = [l for _, l in r.log if l and l[0] in ("air", "ear", "sync") and "to" not in l][:4]
    begun = [t for t, l in r.log if l and l[0] in ("air", "ear", "sync") and "to" not in l][0]
    pause = begun - [t for t, l in r.log if l and l[0] == "sync" and "to" in l][-1]
    late = pause > 0.05 + 2.5 / rate # (this computer was busy right then: the first ones have missed their time)
    r.check(late or sum(l[0] == "sync" for l in own) >= 1, f"it does not begin with sync packets: {own}")
    if off:
        return r.check(not heard and not back and not got, "it listens"), r.end()
    slots = [int(a[0]) for _, a in r.lines("air")]
    r.check(heard and all((k - heard[0]) % ratio == 0 for k in heard) and len(heard) >= (max(slots) - min(slots)) // ratio - 1, f"it listens at {heard[:9]}")
    if phrase != "one":
        return r.check(not got and set(map(tuple, back)) == {("none",)}, f"taken for ours: {back[-1:]}"), r.end()
    want = [256 - 65, 256 - 61, 93, 7, 1, ({50: 21, 100: 23, 150: 24, 250: 27, 333: 28, 500: 29} if V4 else {50: 2, 100: 4, 150: 5, 250: 7, 333: 8, 500: 9})[rate], 0]
    r.check(len(got) > (8 if gone else 6), f"{len(got)} frames")
    r.check(all(list(f[3:10]) == want for f in got) and got[-1:] and got[-1][10] in range(256 - 52, 256 - 39), f"they say {[list(f[3:13]) for f in got[:5]]}, not {want}")
    says = [a for a in back if a[0] != "none"]
    r.check(says and all(a[:3] == ["93", "-61", "7"] for a in says), f"the app is told {says[:2]} .. {back[-3:]}")
    r.check(all(f[0] == 0xEA for f in got), "not to the radio")
    r.check(not frames(r.other, 0x14) and frames(r.other, 0x16), "the other port gets them too, or no channels")
    r.check(pause > 0.04, f"the link begins {1e3 * pause:.0f} ms after the receiver was told to come")
    r.check((back[-1][0] == "none") == gone and back[0][0] == "none", f"in the end: {back[-1]}, first: {back[0]}")
    if gone: # 1.5 s of answers; when five have not come it is known to be away
        r.check(len(got) < (1.5 + 5 * ratio / rate + 0.4) / 0.24, f"{len(got)} frames, though the receiver is away")
    r.end()


def unfit(rate):
    # a receiver that is set to a model answers, and says that it hands nothing on
    for more, want in (({"UNFIT": "1"}, "0"), ({}, "1")):
        r = Radio(f"a receiver that is {'not ' if more else ''}for this model, {rate} Hz", ANSWER="93 -61 7 0 99 one", **more)
        r.say(f"rate {rate}", "mode tx")
        r.feed(SAFE, 3.5)
        says = [a for _, a in r.lines("back") if a[0] != "none"]
        r.check(says and all(a[8:] == [want] for a in says), f"the app is told {says[-2:]}")
        r.end()


def answers_missing(rate, yes, no):
    # some answers do not come: four in a row are no loss, more are; and after a loss nothing old is said
    r = Radio(f"{no} of {yes + no} answers missing, {rate} Hz", ANSWER="93 -61 7 0 99 one", ANSWER_TURNS=f"{yes} {no}")
    r.say(f"rate {rate}", "mode tx")
    r.feed(SAFE, 9)
    r.say("mode off")
    r.feed(SAFE, 0.8)
    back = [a[0] for _, a in r.lines("back")]
    back = back[next((i for i, x in enumerate(back) if x != "none"), 0):]
    lost = [i for i in range(1, len(back)) if back[i] == "none" != back[i - 1]]
    r.check(len(set(back)) >= 4, f"too little was tried: {back}")
    r.check((len(lost) >= 2) if no > 4 else not lost, f"lost {len(lost)} times: {back}")
    r.check(all(back[i] != back[i - j] for i in range(1, len(back)) if back[i] != "none" == back[i - 1] for j in range(i) if back[i - j] != "none" and j), f"old news after a loss: {back}")
    r.end()


def mirrored(rate):
    # chirps that run the other way (every second phrase): each answer is read, wherever in a symbol's time it begins
    r = Radio(f"mirrored answers at {rate} Hz", ANSWER="93 -61 7 0 99 mirror", WANDER="1", ELRS_RATIO="4")
    r.say("phrase mirror", f"rate {rate}", "mode tx")
    r.feed(SAFE, 4)
    r.say("mode off")
    r.feed(SAFE, 0.8)
    says = [a for _, a in r.lines("back") if a[0] != "none"]
    r.check(says and int(says[-1][7]) > rate // 2 and says[-1][6] == says[-1][7], f"read, of: {says[-1:]}")
    r.end()


def crsf(kind, load):
    return bytes([0xC8, len(load) + 2, kind]) + load + bytes([crc(bytes([kind]) + load)])


FLIGHT = [crsf(0x08, bytes([0, 164, 0, 123, 0, 4, 226, 62])), crsf(0x21, b"ANGLE\0"), crsf(0x02, bytes(8) + bytes([1, 164, 0, 0, 4, 76, 12])), crsf(0x21, b"OK\0"),
          crsf(0x7A, bytes(range(58))), crsf(0x09, b"\1\2"), crsf(0x08, bytes([0, 158, 0, 99, 1, 0, 0, 7])), crsf(0x21, b"!DIS*\0")]


def flight(rate, ratio, yes, no, secs=9, **more):
    # what the flight controller says comes to the radio whole, once, and in its order, whatever answers are lost; and to nobody else. secs: twice what it takes, or near it
    r = Radio(f"flight data at {rate} Hz, {no} of {yes + no} answers missing", ANSWER="93 -61 7 0 99 one", ANSWER_TURNS=f"{yes} {no}", ELRS_RATIO=str(ratio), FLIGHT=",".join(f.hex() for f in FLIGHT), **more)
    r.say(f"rate {rate}", "mode tx")
    r.feed(SAFE, secs)
    r.say("mode off")
    r.feed(SAFE, 0.8)
    r.check(not r.lines("held"), f"{len(r.lines('held'))} times a packet could have gone out with the bit turned back")
    kinds = {f[2] for f in FLIGHT}
    got = [f for f in split(r.back) if f[2] in kinds]
    want = [b"\xea" + f[1:] for f in FLIGHT]
    r.check(got == want, f"{len(got)} of {len(want)} frames: {[f[:12].hex() for f in got]}")
    r.check(not [f for f in split(r.other) if f[2] in kinds], "the other port has them too")
    r.check([a for _, a in r.lines("battery")] == [["16.4", "12.3", "1250", "62"], ["15.8", "9.9", "65536", "7"]], f"battery {r.lines('battery')}")
    r.check([a for _, a in r.lines("gps")] == [["12", "42", "100"]], f"gps {r.lines('gps')}")
    r.check([a for _, a in r.lines("flies")] == [["ANGLE"], ["OK"], ["!DIS*"]], f"mode {r.lines('flies')}")
    r.end()


def flight_again(rate):
    # stopped and begun again in the middle of it: both sides go on where they were
    r = Radio(f"flight data over three starts, {rate} Hz", ANSWER="93 -61 7 0 99 one", ELRS_RATIO="32" if V4 and rate == 500 else "16", FLIGHT=",".join(f.hex() for f in FLIGHT))
    r.say(f"rate {rate}")
    for secs in (1.8, 1.9, 6.5):
        r.say("mode tx")
        r.feed(SAFE, secs)
        r.say("mode off")
        r.feed(SAFE, 0.8)
    kinds = {f[2] for f in FLIGHT}
    got = [f for f in split(r.back) if f[2] in kinds]
    r.check(got == [b"\xea" + f[1:] for f in FLIGHT] and len(r.lines("begin")) == 3, f"{len(got)} of {len(FLIGHT)} frames: {[f[:12].hex() for f in got]}")
    r.end()


def bit_stays(rate):
    # begun again: the bit is as it was from the first packet on. (One frame of three pieces, and nothing after it: 5 bytes each, or 6 and 10 in turns; in version 4 5 and 1)
    r = Radio(f"the bit over four starts, {rate} Hz", ANSWER="93 -61 7 0 99 one", ELRS_RATIO="32" if V4 else "8", FLIGHT=(crsf(0x7A, bytes(18)) if rate == 333 else FLIGHT[V4]).hex())
    r.say(f"rate {rate}")
    for secs in (2.5, 0.5, 0.7, 0.6):
        r.say("mode tx")
        r.feed(SAFE, secs + 0.6)
        r.say("mode off")
        r.feed(SAFE, 0.7)
    bits = [a[0] for _, a in r.lines("bit")]
    r.check(len(r.lines("begin")) == 4 and bits in (["0", "1", "0", "1"], ["1", "0", "1"]), f"the bit: {bits}") # (the first answer can come before the first packet with sticks)
    r.end()


def flight_other_size():
    # the receiver begins anew when the packets have another size: so must this side. (The first frame has three pieces of 5 bytes: the bit is turned after it)
    r = Radio("flight data, then packets of another size", ANSWER="93 -61 7 0 99 one", ELRS_RATIO="8", FLIGHT=FLIGHT[0].hex() + ",|" + FLIGHT[1].hex() + "," + FLIGHT[2].hex())
    for rate, secs in ((250, 2.2), (333, 7.5)):
        r.say(f"rate {rate}", "mode tx")
        r.feed(SAFE, secs)
        r.say("mode off")
        r.feed(SAFE, 0.8)
    got = [f for f in split(r.back) if f[2] in (0x08, 0x21, 0x02)]
    r.check(got == [b"\xea" + f[1:] for f in FLIGHT[:3]], f"{len(got)} of 3 frames: {[f[:12].hex() for f in got]}")
    r.end()


def echoed_sticks(rate):
    # channels that say armed, from the far end, and a radio's port that gives back what it gets: they must not come in as sticks
    armed = b"\xc8" + ARMED[1:]
    r = Radio(f"channels from the far end, echoed, {rate} Hz", ANSWER="93 -61 7 0 99 one", ELRS_RATIO="4", FLIGHT=",".join(f.hex() for f in [FLIGHT[3], armed, FLIGHT[3], armed, armed, FLIGHT[0]]))
    r.say(f"rate {rate}", "mode tx")
    end = time.monotonic() + 14 # (on a busy computer answers come too late, and the pieces are said again)
    due = 0
    while time.monotonic() < end:
        if any(f[2] == 0x08 for f in split(r.back)): # (the last one: and a while more, for what should not come)
            end = min(end, time.monotonic() + 1.5)
        if time.monotonic() > due:
            os.write(r.usb, SAFE)
            due = time.monotonic() + 0.1
        time.sleep(0.0005)
        try:
            b = os.read(r.usb, 65536)
            r.back += b
            os.write(r.usb, b.replace(b"\xea\x18\x16", b"\xc8\x18\x16") if rate == 250 else b)
        except BlockingIOError:
            pass
    got = [f[2] for f in split(r.back) if f[2] in (0x16, 0x21, 0x08)]
    r.check(got == [0x21, 0x21, 0x08], f"the radio gets {[hex(x) for x in got]}")
    r.check(len(r.air()) > 100 and not any(x for _, x in r.air()), "armed on the air")
    r.end()


def not_ours(name, least, **env):
    # somebody else's bursts, however strong, are no reason to turn the gain down for a receiver that is read
    r = Radio(f"gain and {name}", ANSWER="93 -61 7 0 99 one", **env)
    r.say("rate 500", "mode tx")
    r.feed(SAFE, 7)
    r.say("mode off")
    r.feed(SAFE, 0.8)
    back = [a for _, a in r.lines("back") if a[0] != "none"]
    r.check(len(back) > 15 and min(int(a[5]) for a in back) >= least, f"gain {[a[5] for a in back]}")
    r.end()


def loud():
    # the receiver is right beside it: the gain goes down after a few answers, not after ten that cannot be read
    r = Radio("a loud receiver", ANSWER="93 -61 7 0 99 one", LOUD="22")
    r.say("rate 500", "mode tx")
    r.feed(SAFE, 4.5)
    r.say("mode off")
    r.feed(SAFE, 0.8)
    back = [a for _, a in r.lines("back") if a[0] != "none"]
    low = next((int(a[7]) for a in back if int(a[5]) <= 10), 99)
    r.check(low <= 5 and back and 2 <= int(back[-1][5]) <= 10, f"gain after so many answers: {[(a[5], a[7]) for a in back]}")
    r.end()


def deaf():
    # one time it gets no samples: that is no reason not to begin again when the sticks have been away
    r = Radio("deaf once", DEAF="2", ANSWER="93 -61 7 0 99 one")
    r.say("rate 250", "mode tx")
    r.feed(SAFE, 2.5), r.feed(None, 2.2)
    t = r.now()
    r.feed(SAFE, 2)
    r.check(not r.lines("error") and len(r.air(t)) > 100, f"{len(r.air(t))} packets after the silence, {r.lines('error')}")
    r.end()


def quick_arm(rate, ms, silence):
    # AUX1 high right after it began, or right after the sticks came back: the first tenth of a second on the air says disarmed all the same
    r = Radio(f"armed {ms} ms after {'a silence' if silence else 'it began'}, {rate} Hz")
    r.say(f"rate {rate}", "mode tx")
    if silence:
        r.feed(SAFE, 1.5), r.feed(ARMED, 0.5), r.feed(None, 0.75)
    t, n = r.now(), len(r.lines("state"))
    begun = lambda: r.lines("air") or any("ratio" in l for _, l in r.lines("sync")) # (the link's first packet: not what it says on the other rates before)
    while not silence and not begun() and r.now() < t + 4:
        os.write(r.usb, SAFE), time.sleep(0.001)
    if silence:
        t = r.now()
        os.write(r.usb, SAFE)
    time.sleep(ms * 1e-3 + (1.5 / rate if silence else 0)) # (one look at the low AUX1 it must have had)
    r.feed(ARMED, 0.6)
    air = r.air(t) # (from the very first packet on, however late this one has seen it)
    a = [x for _, x in air]
    r.check(a and a[0] == 0 and a[-1] == 1, f"AUX1 on the air: {a[:12]} .. {a[-3:]}")
    armed = [at for at, x in air if x]
    r.check(armed and armed[0] - air[0][0] > 0.09 and a.index(1) >= 5, f"armed {1e3 * (armed[0] - air[0][0]) if armed else 0:.0f} ms and {a.index(1) if armed else 0} packets after the first")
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
            i = buf.find(b"\xea\x0d\x3a")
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
    told = {(int(l[2]), int(l[4])) for _, l in r.lines("sync") if len(l) > 3}
    r.check(told == {({50: 9, 100: 8, 250: 6, 333: 5}[rate], x) for x in {50, 100, 150, 250, 333, 500} - {rate}}, f"does not announce its rate: {told}")
    i = r.back.find(b"\xea\x0d\x3a\xea\xee\x10")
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


ANY = [silence, short_silence, armed_in_start, echo, cancelled, stopped, damaged, count, in_turns, new_phrase, too_hot, stands_still, early_stop, other_rate, too_long, input_ends, stop_in_wait, timing]
tests = [short_silence, armed_in_start, stopped, count, in_turns, other_rate] if V4 else ANY
tests += [lambda a=a: hears(*a) for a in EIGHT((
    ("hears 8 channels", "333 8 2.5", 4, [(L8, 700)]), ("hears 12", "333 12 2.5", 4, [(L12, 700)]), ("hears 16", "333 16 2.5", 4, [(L16, 700)]), ("hears 100 Hz", "100 16 5", 7, [(L16, 420)]),
    ("hears 16, then 8", "333 16 1.5, 333 8 2.5", 5.5, [(L16, 350), (L8, 400)]), ("hears 8, then 12", "333 8 1.5, 333 12 2.5", 5.5, [(L8, 350), (L12, 400)]), ("hears 8, then 16", "333 8 1.5, 333 16 2.5", 5.5, [(L8, 350), (L16, 400)]),
    ("hears 500 Hz, then 333 with 16", "500 0 1.5, 333 16 5", 8.5, [(HYBRID, 550), (L16, 500)]), ("hears 333 with 16, then 500 Hz", "333 16 1.5, 500 0 5", 8.5, [(L16, 350), (HYBRID, 800)])))]
tests += [lambda: hears("samples left out", "500 0 2", 3.5, [(HYBRID, 500)], LAPPED="3")]
# The radio's counter goes on by itself: found again with the next sync packet, and without waiting for one more. Until then packets of version 3 are read at 333 Hz; in version 4 none is
tests += [lambda a=a: hears(f"its counter goes on, {a[0].split()[0]} Hz", a[0], 7.5, [(a[1][:10] + [None, None], a[2])], gap=1.5 if V4 else 0.5, SLIP="1") for a in (("333 8 6", L8, 1400), ("250 0 6", HYBRID, 900), ("500 0 6", HYBRID, 2000))]
# A real receiver's answers where RECEIVE does not expect them: never sticks, never armed; and the sticks go on
LOST = lambda l: l[:10] + [None, None]  # (some packets do not come: the quality, channel 15, goes down)
if V4:
    tests += [lambda: hears("told at 100 Hz to go on at 50", "100 8 2, 50 0 6", 11, [(L8, 0), (HYBRID, 110)], GOES_TO="50")]
    # three packets of a second set that never was, 1.5 s apart, and no sync packet between: no reason to stop
    tests += [lambda: hears("damaged packets, as of 12 channels", "333 8 9", 10.5, [(LOST(L8), 2400)], STRAYS="512")]
    tests += [lambda a=a: too_many(*a) for a in ((12, 333), (16, 333), (12, 100), (16, 100))] + [lambda a=a, n=n, m=m: hears(f"{a[0]}, and 1 in {n} is a real receiver's{', that missed it' if m else ''}", *a[1:], RATIO="64", BOOST=str(n), **m) for m in ({}, {"BOOST_HEARD": "1"}) for n in (2, 4) for a in (
        ("hears 8 channels", "333 8 5", 6.5, [(LOST(L8), 1200)]), ("hears 100 Hz", "100 8 8", 9.5, [(LOST(L8), 550)]),
        ("hears 500 Hz", "500 0 4", 5.5, [(LOST(HYBRID), 1500)]), ("hears 50 Hz", "50 0 8", 9.5, [(LOST(HYBRID), 280)]))]
OTHER, OURS = ["model 5", "state other"], ["model none", "state locked"]
BATTERY = b"\xc8\x0a\x08" + bytes([0, 168, 0, 21, 0, 1, 44, 88])
BATTERY += bytes([crc(BATTERY[2:])])
tests += [lambda a=a: answers(*a) for a in (
    ("answers at 500 Hz, 1 in 128", "500 0 5", 128, 6.5, 14), ("answers at 500 Hz, 1 in 2", "500 0 2.5", 2, 4, 400), ("answers at 333 Hz, 1 in 8", "333 8 2.5", 8, 4, 60),
    ("answers at 250 Hz, 1 in 4", "250 0 3", 4, 4.5, 120), ("answers at 100 Hz, 1 in 2", "100 8 4", 2, 5.5, 120), ("answers at 50 Hz, 1 in 2", "50 0 5", 2, 6.5, 80),
    ("no answers when they are off", "500 0 2.5", 8, 4, 0, "off"), ("no answers when the radio wants none", "500 0 2.5", 0, 4, 0),
    ("no answers for another model", "500 0 2.5", 8, 4, 0, "on", "5", "2"), ("answers for the model that is wanted", "500 0 2.5", 8, 4, 80, "on", "5", "5"),
    ("answers with a battery", "500 0 2.5", 4, 4, 180, "on", "-1", "none", (BATTERY,)), ("answers with a battery, 333 Hz", "333 8 2.5", 4, 4, 120, "on", "-1", "none", (BATTERY,)))]
tests += [lambda a=a: answers(f"answers 1 in {a[1]}, and its counter goes on, {a[0].split()[0]} Hz", a[0], a[1], 7, a[2], slip=1) for a in (("333 8 6", 8, 60), ("250 0 6", 8, 40), ("500 0 6", 8, 90), ("500 0 6", 2, 300), ("333 8 6", 2, 200))]
tests += [models_new_phrase] + [lambda a=a: models(*a) for a in EIGHT((
    ("another model", "500 0 2.5", "5", "none", 4, OTHER, 0), ("another model, 333 Hz", "333 8 2.5", "5", "3 62", 4, OTHER, 0),
    ("the model that is wanted", "500 0 2.5", "5", "3 5", 4, ["model 5", "state locked"], 700), ("Model Match off", "500 0 2.5", "-1", "3", 4, OURS, 700),
    ("another model meanwhile", "500 0 1.5, 500 0 1.5, 500 0 1.5", "-1 5 -1", "none", 6, OURS + OTHER + OURS, 700),
    ("another model meanwhile, 333 Hz", "333 12 1.5, 333 12 1.5, 333 12 1.5", "-1 5 -1", "none", 6, OURS + OTHER + OURS, 600),
    ("one that is wanted, then another", "500 0 1.5, 500 0 1.5", "5 2", "2 5", 5, ["model 5", "state locked", "model 2"], 700, None, [A5(HYBRID), A2(HYBRID)]),
    ("16 channels, then another with 8", "333 16 1.5, 333 8 1.5", "5 2", "2 5", 5, ["model 5", "state locked", "model 2"], 500, None, [A5(L16), A2(L8)]),
    ("8 channels, then another with 16", "333 8 1.5, 333 16 1.5", "5 2", "2 5", 5, ["model 5", "state locked", "model 2"], 500, None, [A5(L8), A2(L16)]),
    ("12 channels, then another with 12", "333 12 1.5, 333 12 1.5", "5 2", "2 5", 5, ["model 5", "state locked", "model 2"], 500, None, [A5(L12), A2(L12)]),
    ("accepted meanwhile", "500 0 4.5", "5", "none", 3, OTHER + ["state locked"], 200, "5"), ("no more accepted", "500 0 5", "2", "2", 3, ["model 2", "state locked", "state other"], 150, "none")))]
tests += [lambda q=q: answered(q) for q in RATIO] + [lambda: answered(500, gone=True), lambda: answered(100, gone=True), lambda: answered(250, phrase="two"), lambda: answered(333, phrase="two"), lambda: answered(500, off=True)]
# (Version 4: its pieces have 5 bytes and 1 in turns, so the bit has to be back before the next answer, or both sides count them differently. It always is at the ratios
# this program uses; the "Full" rates of version 3 are the same. At 50 Hz it takes 2 or 3 packets, now and then 5: 1 in 4 is too often there)
tests += [lambda a=a: flight(*a) for a in (((50, 8, 5, 0, 15), (250, 16, 5, 2), (500, 32, 5, 2), (100, 8, 5, 0), (333, 16, 5, 1)) if V4 else ((50, 2, 5, 0), (250, 4, 5, 2), (500, 8, 3, 2), (100, 8, 5, 0), (333, 4, 1, 3)))]
tests += [lambda q=q: unfit(q) for q in (333, 500)]
tests += [deaf, loud, flight_other_size, lambda: not_ours("a short burst", 14, BURST="1700"), lambda: not_ours("somebody loud", 14, OTHER="1", ANSWER_TURNS="3 2", LOUD="-9")]
tests += [lambda q=q: bit_stays(q) for q in (250, 333, 500)] + [lambda q=q: mirrored(q) for q in (250, 333, 500)]
tests += [lambda q=q: echoed_sticks(q) for q in (250, 500)] + [lambda a=a: flight(*a, HELD_AT="turn", HELD_UP="25") for a in (((250, 16, 5, 0), (500, 32, 5, 0), (333, 16, 5, 0)) if V4 else ((250, 4, 5, 0), (500, 8, 5, 0), (333, 8, 5, 0)))]
tests += [lambda q=q: flight_again(q) for q in (250, 333, 500)] + [lambda a=a: answers_missing(*a) for a in ((500, 5, 4), (250, 5, 4), (150, 5, 4), (500, 4, 8), (150, 4, 8))]
tests += [lambda q=q: held_up_at_change(q) for q in (120, 800, 1300)]
tests += [lambda a=a: quick_arm(*a) for a in ((500, 0, False), (500, 3, False), (250, 4, False), (50, 5, False), (500, 1, True), (250, 3, True), (333, 0, False), (100, 4, False), (333, 2, True))]
tests += [lambda a=a: held_up(*a) for a in ((50, 60, False), (150, 30, False), (250, 12, False), (500, 6, False), (500, 30, False), (250, 30, True), (500, 30, True), (100, 40, False), (333, 30, False), (333, 30, True))]
tests += [lambda a=a: held_up(*a, HELD_AT="newest") for a in ((50, 60, False), (150, 30, False), (250, 30, False), (500, 30, False), (250, 30, True), (100, 40, False), (333, 30, False), (333, 30, True))]
tests += [lambda q=q: held_up_between(q) for q in (250, 333, 500)]
tests += [lambda q=q: newest(q) for q in (50, 100, 250, 333)]
# (they measure times: not more at once than a computer keeps up with. With 32 it failed now and then on one with 12 cores)
room = threading.Semaphore(16)


def run(f):
    with room:
        f()


threads = [threading.Thread(target=run, args=(f,)) for f in tests]
for t in threads:
    t.start()
for t in threads:
    t.join()
print("\n".join(FAIL) or "ok")
sys.exit(bool(FAIL))
