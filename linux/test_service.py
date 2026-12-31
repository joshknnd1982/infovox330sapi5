#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""test_service.py SOCKET MODULE...: how quickly voices answer through a whole
running Speech Dispatcher, from the moment a program sends its message to the
moment the sound server plays something that can be heard. test_server.sh runs
it, with eSpeak NG, which is known to be quick, to compare with."""
import array, os, socket, statistics, subprocess, sys, threading, time

rec = subprocess.Popen(["parec", "-d", "test.monitor", "--format=s16le", "--rate=44100", "--channels=1",
                        "--latency-msec=2", "--process-time-msec=1"], stdout=subprocess.PIPE)
sounds = []                               # the moments at which a piece with sound in it came


def listen():
    while True:
        b = os.read(rec.stdout.fileno(), 4096)
        if not b:
            return
        now, a = time.monotonic(), array.array("h", b[:len(b) // 2 * 2])
        if max(map(abs, a), default=0) > 150:
            sounds.append(now)


threading.Thread(target=listen, daemon=True).start()
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile("rwb")


def ask(*lines):
    f.write("".join(x + "\r\n" for x in lines).encode())
    f.flush()
    while True:
        r = f.readline()
        if r[3:4] == b" ":
            return r.decode().strip()


def first_after(t, wait=3):
    end = time.monotonic() + wait
    while time.monotonic() < end:
        got = [x for x in sounds[-4000:] if x >= t]
        if got:
            return got[0]
        time.sleep(.0005)
    return None


def quiet(length=.12):
    """waits until nothing was heard for a while"""
    while sounds and time.monotonic() - sounds[-1] < length:
        time.sleep(.005)


def speak(text):
    ask("SPEAK")
    return ask(text, ".")


def middle(xs):
    xs = [x for x in xs if x is not None]
    return round(statistics.median(xs) * 1000) if xs else None


ask("SET SELF CLIENT_NAME test:speed:main")
PAGE = "The quick brown fox jumps over the lazy dog, and then it sits down in the sun for a while. " * 12
result = {}
for module in sys.argv[2:]:
    print(ask(f"SET SELF OUTPUT_MODULE {module}"), module)
    speak("Ready."); time.sleep(1); quiet()
    r = result[module] = {}
    for name, text in (("a word", "Desktop"), ("a page", PAGE)):
        got, stops = [], []
        for _ in range(12):
            sounds.clear()
            t = time.monotonic()
            speak(text)
            x = first_after(t)
            got.append(x and x - t)
            time.sleep(.1)
            t = time.monotonic()
            ask("CANCEL SELF")
            time.sleep(.15)
            quiet(.1)
            late = [x for x in sounds if x > t]
            stops.append(late[-1] - t if late else 0)
        r[name], r["stop in " + name] = middle(got), middle(stops)
    # arrow keys: each message cuts the one before it off
    got = []
    speak(PAGE); time.sleep(.4)
    for i in range(12):
        t = time.monotonic()
        ask("CANCEL SELF")
        while sounds and time.monotonic() - sounds[-1] < .02:     # the old one has gone quiet
            time.sleep(.001)
        old = time.monotonic()
        speak("Desktop" if i % 2 else "Documents")
        x = first_after(old)
        got.append(x and x - t - .02)
        time.sleep(.12)
    r["the next message after a cancel"] = middle(got)
    ask("CANCEL SELF"); quiet()
    print(module, ", ".join(f"{k}: {v} ms" for k, v in r.items()), flush=True)
rec.terminate()
ask("QUIT")
bad = 0
own, other = result[sys.argv[2]], result.get(sys.argv[3]) if len(sys.argv) > 3 else None
for k, v in own.items():
    limit = max(60, (other[k] or 0) + 40) if other else 100
    ok = v is not None and v <= limit
    bad += not ok
    print(("ok    " if ok else "FAIL  ") + f"{k}: {v} ms, limit {limit} ms")
sys.exit(1 if bad else 0)
