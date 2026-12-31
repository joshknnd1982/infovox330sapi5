#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""test_voices.py FOLDER: voices of one's own, the engine's tags in a text, and
the letters that the engine's rules stumble over. FOLDER has sd_infovox330 and
infovox330-voices in it; the engine is where SDM_DATADIR says."""
import array, os, random, subprocess, sys, tempfile, wave
from test_module import Module, check, failed, loud      # this sets HOME to a new folder

bin_ = os.path.abspath(sys.argv[1])
FILE = os.environ["XDG_CONFIG_HOME"] + "/speech-voices/infovox330-voices.ini"
RATE = 16000


def voices(*words, code=0):
    r = subprocess.run([f"{bin_}/infovox330-voices", *words], capture_output=True, text=True)
    if r.returncode != code:
        check("infovox330-voices " + " ".join(words), False, f"code {r.returncode}: {r.stdout}{r.stderr}")
    return r.stdout + r.stderr


m = Module(f"{bin_}/sd_infovox330")
m.ask("INIT")
m.send("AUDIO"); m.reply(); m.send("audio_output_method=server", "."); m.reply()


def names():
    return [v[4:].split("\t") for v in m.ask("LIST VOICES").splitlines() if v.startswith("200-")]


def esc(text):
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def say(text, voice="American English Larry", raw=False, **kw):
    """the sound, once more when it was asked for before, for this engine's repeats differ a little"""
    m.set(**{"rate": 0, "pitch": 0, "volume": 100, "synthesis_voice": voice, **kw})
    return m.speak(f"<speak>{text if raw else esc(text)}</speak>")


def secs(*a, **kw):
    return len(say(*a, **kw)["pcm"]) / RATE


def hertz(pcm):
    """how high a voice is: the usual distance after which its sound repeats"""
    x, best = pcm[: len(pcm) // 2 * 2], []
    for at in range(0, len(x) - 1600, 800):
        part = x[at:at + 1600]
        if max(map(abs, part)) < 2000:
            continue
        scores = [(sum(part[i] * part[i + lag] for i in range(0, 1000, 5)), lag) for lag in range(50, 560, 2)]
        top = max(scores)[0]
        if top <= 0:
            continue
        best.append(RATE / next(lag for s, lag in scores if s > .85 * top))
    return sorted(best)[len(best) // 2] if best else 0


TEXT = "One two three four five six seven eight nine ten."
all_ = names()
check("sixteen voices in twelve languages", len(all_) == 16 and len({v[1] for v in all_}) == 12, ", ".join(f"{v[0]} {v[1]}" for v in all_))
usual = secs(TEXT)

# a voice of one's own
out = voices("add", "Slow Larry", "Larry")
check("a voice is made", "Slow Larry is a voice now" in out and ["Slow Larry", "en-US", "none"] in names(), out.strip())
check("it sounds like the one it speaks through", abs(secs(TEXT, "Slow Larry") - usual) < .1)
out = voices("set", "Slow Larry", "Rate", "75")
x = secs(TEXT, "Slow Larry")
check("its own rate", 1.6 * usual < x < 2.5 * usual, f"{usual:.2f} s, at 75 words a minute {x:.2f} s")
voices("set", "slow larry", "Rate", "default")
low = hertz(say(TEXT)["pcm"])
voices("set", "Slow Larry", "Pitch", "200")
high = hertz(say(TEXT, "Slow Larry")["pcm"])
check("its own pitch", high > 1.5 * low, f"about {low:.0f} hertz, then {high:.0f}")
voices("set", "Slow Larry", "Pitch", "default")
full = loud(say(TEXT)["pcm"])
voices("set", "Slow Larry", "Volume", "50")
half = loud(say(TEXT, "Slow Larry")["pcm"])
check("its own volume", .4 * full < half < .6 * full, f"peak {full}, then {half}")
voices("set", "Slow Larry", "Volume", "default")
fast = secs(TEXT, rate=100)
voices("set", "Slow Larry", "RateReach", "1.5")
near = secs(TEXT, "Slow Larry", rate=100)
check("the reach of its rate slider", near > 1.4 * fast and near < .85 * usual, f"{fast:.2f} s at the end of the slider, then {near:.2f} s")
voices("set", "Slow Larry", "RateReach", "0")
voices("set", "Slow Larry", "PitchReach", "1.1")
a, b = hertz(say(TEXT, pitch=100)["pcm"]), hertz(say(TEXT, "Slow Larry", pitch=100)["pcm"])
check("the reach of its pitch slider", a > 1.5 * b, f"{a:.0f} hertz at the end of the slider, then {b:.0f}")
voices("set", "Slow Larry", "PitchReach", "default")
out = voices("word", "Slow Larry", "GNOME", "a very long word indeed")
x, y = secs("The Gnome, here."), secs("The Gnome, here.", "Slow Larry")
check("a pronunciation of its own, in any case and beside a comma", y > x + .6, f"{x:.2f} s, then {y:.2f} s")
check("and only for the whole word", abs(secs("Gnomes.", "Slow Larry") - secs("Gnomes.")) < .15)
voices("word", "Slow Larry", "NVDA", "N V D A")
check("two of them stand in the file", "Substitutions=GNOME\ta very long word indeed|NVDA\tN V D A" in open(FILE).read())
voices("word", "Slow Larry", "GNOME")
check("one is taken back", "Substitutions=NVDA\tN V D A\n" in open(FILE).read())
voices("set", "Slow Larry", "Prefix", "\\Spd=300\\")
x = secs(TEXT, "Slow Larry")
check("engine tags before every text", x < .7 * usual, f"{x:.2f} s")
voices("set", "Slow Larry", "Language", "809")
voices("set", "Slow Larry", "Age", "Child")
check("the language it says it speaks", ["Slow Larry", "en-GB", "none"] in names())
out = voices("set", "Slow Larry", "Rate", "fast", code=2)
check("refuses a wrong value and says what is right", "Rate is a number from 1 to 1000" in out, out.strip())
check("refuses a setting that is none", "There is no setting called Speed" in voices("set", "Slow Larry", "Speed", "3", code=2))
check("refuses a name that is taken", "already" in voices("add", "Lucy", "Larry", code=2) and "already" in voices("add", "Slow Larry", "Lucy", code=2))
check("refuses a voice that is none", "There is no voice called Bob" in voices("add", "Uncle", "Bob", code=2))
voices("rename", "Slow Larry", "Uncle Bob")
check("a new name", ["Uncle Bob", "en-GB", "none"] in names() and not [v for v in names() if v[0] == "Slow Larry"])
voices("set", "Uncle Bob", "DisplayName", "Bob the uncle")
check("a name to show", ["Bob the uncle", "en-GB", "none"] in names())

# changes to the engine's own voices
voices("set", "Lucy", "Rate", "300")
x = secs(TEXT, "American English Lucy")
voices("remove", "Lucy")
y = secs(TEXT, "American English Lucy")
check("a voice of the engine changed and put back", x < .7 * y, f"{x:.2f} s, then {y:.2f} s")
check("their names stay", "make a voice of your own" in voices("rename", "Lucy", "Lucia", code=2).lower())

# only one's own
voices("only-mine", "yes")
check("only the voices of one's own are offered", [v[0] for v in names()] == ["Bob the uncle"])
check("and they still speak", loud(say(TEXT, "Bob the uncle")["pcm"]) > 1000)
voices("remove", "Uncle Bob")
check("never no voice at all", len(names()) == 16)
voices("only-mine", "no")

# the file of the Windows version
ini = tempfile.mktemp(suffix=".ini")
with open(ini, "w", encoding="utf-8", newline="") as f:
    f.write("\ufeff; Infovox 330 SAPI 5 settings\r\n[Settings]\r\nLogLevel=debug\r\nSoftwareVolume=1\r\nControlTags=0\r\nRealTime=-1\r\n"
            "HideBuiltInVoices=0\r\n\r\n[Voice:Larry]\r\nRate=150\r\nPitch=-1\r\nVolume=100\r\nRateSpan=3\r\n\r\n"
            "[CustomVoice:Gerda Fünf]\r\nDisplayName=Gerda Fünf\r\nBase=Helga\r\nRate=120\r\nPitch=-1\r\nVolume=100\r\n"
            "RateReach=0\r\nPitchReach=2.5\r\nPrefix=\r\nSubstitutions=GmbH\tGesellschaft\r\nLanguage=407\r\nGender=Female\r\nAge=Adult\r\n")
out = voices("import", ini)
check("the settings file of the Windows version", "2 voices are taken over" in out and "LogLevel" in out and "SoftwareVolume" not in out
      and ["Gerda Fünf", "de-DE", "none"] in names(), out.strip().replace("\n", " "))
check("with the engine's settings in it", "ControlTags no" in open(os.environ["XDG_CONFIG_HOME"] + "/speech-voices/infovox330.conf").read())
check("and what it says is heard", secs("Die GmbH.", "Gerda Fünf") > secs("Die GmbH.", "German Helga"))
print(voices(), end="")
os.remove(FILE)
subprocess.run([f"{bin_}/sd_infovox330", "--settings", "--reset"], capture_output=True)

# the engine's own tags in a text
x = secs("One. \\Pau=900\\ Two.") - secs("One. Two.")
check("\\Pau=", .75 < x < 1.05, f"{x:.2f} s longer")
r = say("One two three four. \\Vol=6553\\ One two three four.")["pcm"]
a, b = loud(r[: len(r) * 4 // 10]), loud(r[len(r) * 6 // 10:])
check("\\Vol=", b < a * .2, f"peak {a}, then {b}")
x = secs("\\Spd=300\\ " + TEXT)
check("\\Spd=", x < .7 * usual, f"{x:.2f} s")
check("and it ends with the message", abs(secs(TEXT) - usual) < .1)
deep = hertz(say("\\Pit=45\\ " + TEXT)["pcm"])
check("\\Pit=", deep < .75 * low, f"about {deep:.0f} hertz")
both = hertz(say('\\Vce=Speaker="Lucy"\\ ' + TEXT)["pcm"])
lucy = hertz(say(TEXT, "American English Lucy")["pcm"])
check('\\Vce=Speaker="Lucy"', abs(both - lucy) < .1 * lucy, f"about {both:.0f} hertz, she herself {lucy:.0f}, Larry {low:.0f}")
x, y = secs("\\Vce=Language=German\\ Guten Morgen, meine Damen und Herren."), secs("Guten Morgen, meine Damen und Herren.", "German Gerhard")
check("\\Vce=Language=German", abs(x - y) < .25, f"{x:.2f} s, the German voice itself {y:.2f} s")
r = say('One two.<mark name="a"/> \\Vce=Speaker="Lucy"\\ Three four.<mark name="b"/> \\Vce=Speaker="Larry"\\ Five six.<mark name="c"/>', raw=True)
check("marks across changes of voice", [n for n, _ in r["marks"]] == ["a", "b", "c"] and 0 < r["marks"][0][1] < r["marks"][1][1] < r["marks"][2][1], str(r["marks"]))
x, y = secs("C:\\Windows\\System32"), secs("C: Windows System32")
check("a path is no tag, and is read", .6 * y < x < 1.6 * y, f"{x:.2f} s, without its signs {y:.2f} s")
x, y = secs("Setup_1.0.0.exe, 145.2 MB."), len(say('Setup_1.<mark name="1"/>0.0.exe, 145.<mark name="2"/>2 MB.<mark name="3"/>', raw=True)["pcm"]) / RATE
check("marks inside a number don't break it up", abs(x - y) < .4, f"{x:.2f} s, with marks {y:.2f} s")

# speed over the engine's whole range
sizes = [secs(TEXT, rate=r) for r in (-100, -50, 0, 50, 100)]
check("the rate goes as far as the engine", sizes == sorted(sizes, reverse=True) and sizes[0] > 2.6 * sizes[2] and sizes[4] < .45 * sizes[2],
      " ".join(f"{x:.2f} s" for x in sizes))
tones = [hertz(say(TEXT, pitch=p)["pcm"]) for p in (-100, 0, 100)]
check("so does the pitch", tones[0] < .6 * tones[1] and tones[2] > 1.7 * tones[1], " ".join(f"{x:.0f}" for x in tones) + " hertz")

# what is lost on Windows, and must not be here
for voice, text, short in (("American English Larry", "The word Köln, für ähnliche Märkte.", 1.2), ("American English Larry", "Number #5 of them.", .9),
                           ("American English Lucy", "An Ålesund æsop.", .8), ("Italian Roberto", "Pagine 5- e poi.", .8), ("Italian Roberto", "La città di Øre.", .8),
                           ("Swedish Ingmar", "Han är 5' lång.", .8), ("Swedish AnnMarie", "Från '90 till nu.", .8), ("Swedish Ingmar", "El Niñ kommer.", .7),
                           ("German Gerhard", "Nummer #5 hier.", .8), ("French Pierre", "Le numéro #5 est là.", .9)):
    r = say(text, voice)
    check(f"{voice}: {text}", len(r["pcm"]) / RATE > short and loud(r["pcm"]) > 1000, f"{len(r['pcm']) / RATE:.2f} s")

# every sign and letter there is, in every voice: words beside it are heard
bad = []
for v in names():
    base = secs("mama papa", v[0])
    for c in [chr(i) for i in range(33, 127) if not chr(i).isalnum()] + [bytes([i]).decode("cp1252") for i in range(128, 256) if i not in (129, 141, 143, 144, 157)]:
        for text in (f"mama {c} papa", f"mama papa{c}", f"{c}mama papa"):
            if secs(text, v[0]) < .6 * base:
                bad.append(f"{v[0]}: {text}")
check("no sign and no letter silences the words beside it", not bad, f"{len(bad)}: " + "; ".join(bad[:60]) if bad else "sixteen voices, 600 texts each")

# stopped at many places, and the next message is whole
short = []
for i in range(120):
    v = all_[i % 16][0]
    m.set(rate=(i * 7) % 60, synthesis_voice=v)
    m.speak(f"<speak>{TEXT} {TEXT}</speak>", stop_after=1 + (i * 997) % 20000)
    if i % 10 == 9:
        if len(m.speak("<speak>One two three four five.</speak>")["pcm"]) < RATE * .5:
            short.append(v)
check("120 messages cut off in sixteen voices, and the next ones whole", not short, ", ".join(short))
m.ask("QUIT")

# a voice whose files are damaged must not take the others with it
data = os.environ.get("SDM_DATADIR") or f"{bin_}/../share/infovox330"
random.seed(330)
for name, size in (("sw00.ddb", None), ("sw00.phm", None), ("sw00.ddb", 60000), ("Swrules.ivx", None)):
    folder = tempfile.mkdtemp()
    os.makedirs(f"{folder}/Voices Ivx330")
    os.symlink(os.path.abspath(f"{data}/Ivx330"), f"{folder}/Ivx330")
    os.symlink(os.path.abspath(f"{data}/infovox_host.dll"), f"{folder}/infovox_host.dll")
    for f in os.listdir(f"{data}/Voices Ivx330"):
        if f != name:
            os.symlink(os.path.abspath(f"{data}/Voices Ivx330/{f}"), f"{folder}/Voices Ivx330/{f}")
    whole = open(f"{data}/Voices Ivx330/{name}", "rb").read()
    with open(f"{folder}/Voices Ivx330/{name}", "wb") as f:
        f.write(whole[:size] if size else whole[:2000] + random.randbytes(len(whole) - 2000))
    os.environ["SDM_DATADIR"] = folder
    m = Module(f"{bin_}/sd_infovox330")
    m.ask("INIT")
    m.send("AUDIO"); m.reply(); m.send("audio_output_method=server", "."); m.reply()
    got = []
    for v in ("Swedish AnnMarie", "Swedish Ingmar", "American English Larry", "Swedish AnnMarie", "Swedish Ingmar", "American English Larry"):
        r = say("One two three.", v)
        got.append(len(r["pcm"]) if r["events"][-1:] == ["702 END"] else -1)
    check(f"{name} {'cut short' if size else 'full of rubbish'}: the other voices speak", min(got) >= 0 and got[2] > 15000 and got[5] > 15000, f"samples: {got}")
    m.ask("QUIT")
print(f"{len(failed)} failed" if failed else "all passed")
sys.exit(1 if failed else 0)
