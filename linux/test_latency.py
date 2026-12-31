#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""test_latency.py MODULE: how quickly the voice answers, measured the way a
screen reader feels it: from the message to the first sound that can be heard,
silence at its start included. The limits are on the middle one of several
tries, so that a busy computer does not fail a good voice."""
import statistics, subprocess, sys, time
from test_module import Module, check, failed, loud

LIMIT = 50                                # milliseconds
WORDS = "The quick brown fox jumps over the lazy dog, and then it sits down in the sun for a while"
SAYINGS = (("a letter", "CHAR", "a", 15), ("a word", "SPEAK", "<speak>Desktop</speak>", 15),
           ("a menu entry", "SPEAK", "<speak>Save as, menu item, 4 of 12</speak>", 15),
           ("a sentence", "SPEAK", f'<speak>{WORDS}.<mark name="0"/></speak>', 9),
           ("a long sentence", "SPEAK", "<speak>" + ", ".join([WORDS] * 4) + '.<mark name="0"/></speak>', 5),
           ("a page", "SPEAK", "<speak>" + "".join(f'{WORDS}.<mark name="{i}"/> ' for i in range(25)) + "</speak>", 5))


def ms(x):
    return f"{x * 1000:.0f} ms"


def heard(m, kind, text):
    """Seconds to the first sound that can be heard; then it is stopped, and seconds until that is said."""
    r = m.speak(text, kind, stop_after=1)
    pcm, rate = r["pcm"], max(r["rate"], 1)
    top = max(loud(pcm), 1000)
    silent = next((i for i, x in enumerate(pcm) if abs(x) > top / 50), len(pcm)) / rate
    return r["first"] + silent, silent, r["stop"]


def middle(xs):
    xs = [x for x in xs if x is not None]
    return statistics.median(xs) if xs else 0


t = time.monotonic()
m = Module(sys.argv[1])
check("starts", "299 OK LOADED" in m.ask("INIT"))
start = time.monotonic() - t
check("is ready soon after it starts", start < 0.5, ms(start))
m.send("AUDIO"); m.reply(); m.send("audio_output_method=server", "."); m.reply()
voices = [v[4:].split("\t") for v in m.ask("LIST VOICES").splitlines() if v.startswith("200-")]
usual = dict(rate=0, pitch=0, pitch_range=0, volume=100, voice="male1", language="en-US", synthesis_voice="NULL",
             punctuation_mode="none", spelling_mode="off", cap_let_recogn="none")
m.set(**usual)
stops = []
for name, kind, text, times in SAYINGS:
    got = [heard(m, kind, text) for _ in range(times)]
    first, silent = middle([g[0] for g in got]), middle([g[1] for g in got])
    stops += [g[2] for g in got if g[2] is not None]
    check(f"first sound of {name}", first * 1000 < LIMIT, f"{ms(first)}, slowest {ms(max(g[0] for g in got))}, silence in it {ms(silent)}")
if stops:
    check("silent after a stop", middle(stops) * 1000 < LIMIT, f"{ms(middle(stops))}, slowest {ms(max(stops))}")

# moving through a text letter by letter: each one cuts the one before it off
got = []
for i in range(50):
    t = time.monotonic()
    m.set(**usual)
    m.speak("abcdefghijklmnopqrstuvwxyz"[i % 26], "CHAR", stop_after=1)
    got.append(time.monotonic() - t)
check("fifty letters in a row, each cut off by the next", middle(got) * 1000 < LIMIT, f"{ms(middle(got))} each, slowest {ms(max(got))}")

# another voice for every message
some = voices[:: max(1, len(voices) // 12)]
if len(some) > 1:
    got = []
    for v in some * 2:
        t = time.monotonic()
        m.set(synthesis_voice=v[0], language=v[1])
        got.append(heard(m, "SPEAK", "<speak>One.</speak>")[0] + time.monotonic() - t)
    check("first sound after a change of voice", middle(got) * 1000 < 2 * LIMIT, f"{ms(middle(got))}, slowest {ms(max(got))}")
    m.set(**usual)

# speaks faster than it is heard, at the slowest rate and at the fastest
for rate in (-100, 0, 100):
    m.set(rate=rate)
    t = time.monotonic()
    r = m.speak(f"<speak>{WORDS}. {WORDS}.</speak>")
    took, long = time.monotonic() - t, len(r["pcm"]) / r["rate"]
    check(f"keeps up at rate {rate}", took < long / 4, f"{long:.1f} s of speech in {ms(took)}")
m.ask("QUIT")
print(f"{len(failed)} failed" if failed else "all passed")
sys.exit(1 if failed else 0)
