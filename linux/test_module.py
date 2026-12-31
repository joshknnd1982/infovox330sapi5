#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""test_module.py MODULE: runs a Speech Dispatcher module the way the server
does and checks its answers, its events, that it really makes sound, that every
voice and language speaks and that every setting really changes something. How
quick it is, test_latency.py measures: this one runs while a package is built,
and a busy computer must not keep anybody from installing it."""
import array, math, os, queue, re, struct, subprocess, sys, tempfile, threading, time, wave

HOME = tempfile.mkdtemp(prefix="voice-test-")       # so that nobody's own settings are used or changed
os.environ.update(HOME=HOME, XDG_CONFIG_HOME=HOME + "/.config")

failed = []


def check(what, ok, detail=""):
    print(("ok    " if ok else "FAIL  ") + what + (f"  ({detail})" if detail else ""), flush=True)
    if not ok:
        failed.append(what)


class Module:
    def __init__(self, path):
        self.p = subprocess.Popen([path], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.q = queue.Queue()
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for raw in self.p.stdout:
            self.q.put((time.monotonic(), raw[:-1]))
        self.q.put((time.monotonic(), None))

    def send(self, *lines):
        self.p.stdin.write(("\n".join(lines) + "\n").encode())
        self.p.stdin.flush()

    def reply(self, timeout=60):
        """Lines up to and with the one that ends an answer ("200 OK ...")."""
        got = []
        while True:
            _, line = self.q.get(timeout=timeout)
            if line is None:
                raise SystemExit("FAIL  the module ended")
            got.append(line)
            if re.match(rb"\d\d\d ", line):
                return got

    def ask(self, *lines):
        self.send(*lines)
        return b"\n".join(self.reply()).decode("utf-8", "replace")

    def set(self, **kw):
        self.send("SET")
        a = self.reply()
        self.send(*[f"{k}={v}" for k, v in kw.items()], ".")
        return self.reply()[-1].decode()

    def speak(self, text, kind="SPEAK", stop_after=None, how="STOP"):
        self.send(kind)
        self.reply()
        self.send(*text.split("\n"), ".")
        start = time.monotonic()
        r = {"answer": self.reply()[-1].decode(), "pcm": array.array("h"), "events": [], "marks": [], "rate": 0,
             "first": None, "stop": None}
        if not r["answer"].startswith("200"):
            return r
        sent = None
        while True:
            at, line = self.q.get(timeout=60)
            if line is None:
                raise SystemExit("FAIL  the module ended while speaking")
            if line.startswith(b"705-sample_rate="):
                r["rate"] = int(line.split(b"=")[1])
            elif line.startswith(b"705-AUDIO\0"):
                data = re.sub(rb"\x7d(.)", lambda m: bytes([m.group(1)[0] ^ 0x20]), line[10:], flags=re.S)
                r["pcm"].frombytes(data)
                r["first"] = r["first"] or at - start
                if stop_after is not None and sent is None and len(r["pcm"]) >= stop_after:
                    self.send(how)
                    sent = time.monotonic()
            elif line.startswith(b"700-"):
                r["marks"].append((line[4:].decode(), len(r["pcm"])))
            elif re.match(rb"70[1234] ", line):
                r["events"].append(line.decode())
                if not line.startswith(b"701"):
                    r["stop"] = at - sent if sent else None
                    return r


def loud(pcm):
    return max((abs(x) for x in pcm), default=0)


# a sentence in each language, for the voices and for what listens to them
SENTENCES = {
    "en": "Good morning. Today the weather is beautiful, and we are walking to the market.",
    "es": "Buenos días. Hoy hace muy buen tiempo y vamos a pie al mercado.",
    "fr": "Bonjour. Aujourd'hui il fait très beau et nous allons à pied au marché.",
    "de": "Guten Morgen. Heute ist das Wetter sehr schön, und wir gehen zu Fuß zum Markt.",
    "it": "Buongiorno. Oggi il tempo è molto bello e andiamo a piedi al mercato.",
    "nl": "Goedemorgen. Vandaag is het weer heel mooi en we lopen naar de markt.",
    "pt": "Bom dia. Hoje o tempo está muito bonito e vamos a pé ao mercado.",
    "da": "Godmorgen. I dag er vejret meget smukt, og vi går til markedet.",
    "sv": "God morgon. Idag är vädret mycket vackert och vi går till marknaden.",
    "nb": "God morgen. I dag er været veldig fint, og vi går til markedet.",
    "fi": "Hyvää huomenta. Tänään sää on hyvin kaunis, ja kävelemme torille.",
    "is": "Góðan daginn. Í dag er veðrið mjög fallegt og við göngum á markaðinn.",
    "el": "Καλημέρα. Σήμερα ο καιρός είναι πολύ όμορφος και πηγαίνουμε στην αγορά.",
    "ca": "Bon dia. Avui fa molt bon temps i anem a peu al mercat.",
    "an": "Buen día. Hue fa muito buen tiempo y imos a piet ta o mercau.",
    "hu": "Jó reggelt. Ma nagyon szép az idő, és gyalog megyünk a piacra.",
    "hr": "Dobro jutro. Danas je vrijeme vrlo lijepo i idemo pješice na tržnicu.",
    "ro": "Bună dimineața. Astăzi vremea este foarte frumoasă și mergem pe jos la piață.",
    "cs": "Dobré ráno. Dnes je velmi pěkné počasí a jdeme pěšky na trh.",
    "pl": "Dzień dobry. Dzisiaj pogoda jest bardzo ładna i idziemy pieszo na targ.",
    "ms": "Selamat pagi. Hari ini cuaca sangat baik dan kami berjalan kaki ke pasar.",
    "lt": "Labas rytas. Šiandien oras labai gražus, ir mes einame pėsčiomis į turgų.",
    "cy": "Bore da. Heddiw mae'r tywydd yn braf iawn ac rydym yn cerdded i'r farchnad.",
    "hi": "नमस्ते। आज मौसम बहुत अच्छा है और हम बाज़ार जा रहे हैं।",
    "zh": "早上好。今天天气很好，我们走路去市场。",
    "ja": "おはようございます。今日は天気がとても良いので、市場まで歩きます。",
    "ko": "안녕하세요. 오늘은 날씨가 아주 좋아서 시장에 걸어갑니다.",
}

# Two words that differ in one letter with an accent, and not only in how they are written.
PAIRS = {"es": ("a\u00f1o", "ano"), "fr": ("march\u00e9", "marche"), "de": ("sch\u00f6n", "schon"), "da": ("g\u00e5r", "gar"),
         "sv": ("l\u00e4ra", "lara"), "nb": ("g\u00e5r", "gar"), "fi": ("s\u00e4\u00e4", "saa"), "is": ("\u00feak", "pak"),
         "pt": ("p\u00e3o", "pao"), "it": ("citt\u00e0", "citta")}

# These engines have no pitch range of their own to set.
NO_RANGE = {"winspeech", "cybertalk", "acuvoice", "sbtalker", "prose2000", "infovox330"}
# Text in which as many settings as possible have something to change.
RICH = "Dr. Smith of NASA has 1234567 boxes (bcdfg); is that $5.20? Yes: she sees seven hens, humming. Go home."
# What an engine's own commands look like in a text.
COMMANDS = {"provoice": "One <<S9 two three>> four.", "sbtalker": "One <<S9 two three>> four.", "cybertalk": "One \\Pit=300\\ two three.",
            "acuvoice": "One \\spd=300\\ two three four.", "softvoice": "One {{rate 400}} two three.",
            "keynote-gold": "One [r-60] two three four.", "klattara": "One [:rate 400] two three.",
            "prose2000": "One \\e[250v two three four."}
HELLO = "<speak>Hello. This is a test of the voice, on Linux.</speak>"

# What a setting needs before it can be heard: other settings, the text, the rate,
# and the values to try where the ends of its scale are not the ones to hear.
PULSE = "/tmp/pulse.wav"
ALSO = {"Octave": "EmbeddedCommands yes", "GlottalWaveKind": f"GlottalWave {PULSE}"}
TEXTS = {"Octave": "{{f0style sing}}{{c4}} La {{e4}} la {{g4}} la.", "ReadDigits": "There are 345 hens.",
         "mitalk Phonemes": "F: DH IY C: 'OW LX DD C: MM 'AE NN )N C: SS 'AE DX F: IH NN F: AX C: RR 'AA KK * - ER .",
         "infovox330 PlainLetters": "One two three. The word K\u00e4se is here. Four five six.",
         "infovox330 ControlTags": "One \\Pit=60\\ two three.",
         "softvoice Phonemes": "/HEH5LOW WER5LD DHIHS IHZ AX TEH5ST."}
RATES = {"EngineSpeeds": 60}
# Settings that an engine takes and then does nothing with, as its guide says.
IDLE = {"infovox330 SetEngineVolume", "infovox330 RealTime"}
VALUES = {"LongestPause": ["100"], "Excitation": "2 4 5 6 7".split(), "WordsPerMinute": ["30", "1920"], "PitchHertz": ["40", "550"]}


def files(engine):
    """A file of the kind each setting takes, small enough to write here, and what must be set with it."""
    def words(pairs):                    # SoftVoice's SVXF, as its re/tools/mkudict.py writes it
        data, at = b"", []
        for n in range(28):
            at.append(len(data))
            for w, p in pairs:
                if ord(w[0]) - 65 == n:
                    data += bytes([len(w) + len(p), len(w), 2]) + (w + p).encode()
            data += bytes(4)
        return b"SVXF" + bytes(20) + struct.pack("<II", len(pairs), len(data)) + struct.pack("<28I", *at) + data

    with wave.open(PULSE, "wb") as f:    # one period of 8 ms: open for half of it
        f.setnchannels(1); f.setsampwidth(2); f.setframerate(10000)
        f.writeframes(array.array("h", [int(20000 * math.sin(math.pi * i / 40) ** 2) if i < 40 else 0 for i in range(80)]).tobytes())
    word, sound = b"SEVEN\0", b"b'IYb-IY\0"
    return {"provoice": {"Dictionary": (struct.pack("<HHhII", 1, len(word + sound), 1, 0, len(word)) + word + sound, "")},
            "winspeech": {"Dictionary": (b"\x0f\x17" + bytes(6) + bytes((c - 0x40) & 255 for c in b"QQQQ") + b"\x80\x05\x06\0", ""),
                          "VoiceFont": (None, "")},
            "softvoice": {"Dictionary": (words([("SEVEN", "BIY5BIY")]), "Release october1995")},
            "prose2000": {"GlottalWave": (open(PULSE, "rb").read(), "")}}.get(engine, {})


def settings_tests(m, module):
    """Every setting of the engine's own, at both ends or in every choice."""
    name = os.path.basename(module)[3:]
    conf = f"{HOME}/.config/speech-voices/{name}.conf"
    os.makedirs(os.path.dirname(conf), exist_ok=True)

    def write(text):
        with open(conf + ".new", "w") as f:
            f.write(text + "\n")
        os.replace(conf + ".new", conf)

    def say(text, icon=False, rate=0):
        """The sound of the text, from a module that has said nothing yet when the engine's noise never repeats."""
        who = m
        if fresh:
            who = Module(module)
            who.ask("INIT")
            who.send("AUDIO"); who.reply(); who.send("audio_output_method=server", "."); who.reply()
        who.set(rate=rate, pitch=0, volume=100, synthesis_voice="NULL", language="en-US", voice="male1",
                cap_let_recogn="icon" if icon else "none")
        # as Speech Dispatcher hands over a plain text
        text = text if icon else "<speak>" + text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;") + "</speak>"
        pcm = who.speak(text, "CHAR" if icon else "SPEAK")["pcm"].tobytes()
        if fresh:
            who.ask("QUIT")
            who.p.wait(10)
        else:
            who.set(cap_let_recogn="none", rate=0)
        return pcm

    options = [x.split("\t") for x in subprocess.run([module, "--options"], capture_output=True, text=True).stdout.splitlines()]
    check("names its settings", len(options) > 1, ", ".join(o[0] for o in options))
    write("")
    fresh = False
    fresh = not same_sound(say(RICH), say(RICH))
    check("the same sound twice", same_sound(say(RICH), say(RICH)), "from a new start" if fresh else "in a row")
    files(name)
    same = {}
    if name == "infovox230":             # its setting Dictionaries is about files beside the settings
        with open(os.path.dirname(conf) + "/infovox230-dictionary.txt", "w") as f:
            f.write("smith = extraordinary\n")
    for option, kind, low, high, first, words in options:
        if kind == "file":
            good, also = files(name)[option]
            write(also)
            base = say(RICH)
            path = f"/tmp/{name}-{option}"
            if good:
                with open(path, "wb") as f:
                    f.write(good)
                write(f"{also}\n{option} {path}")
                got = say(RICH)
                check(f"setting {option}", not same_sound(got, base) and len(got) > 2000, "a small file of the right kind is heard")
            with open(path, "w") as f:
                f.write("This is a letter, and no such file at all.\n" * 9)
            write(f"{also}\n{option} {path}")
            check(f"setting {option}, given a wrong file", len(say(RICH)) > 2000, "speaks all the same")
            continue
        icon = option == "CapitalPitch"
        text = "B" if icon else COMMANDS[name] if option.startswith("Embedded") else TEXTS.get(f"{name} {option}") or TEXTS.get(option, RICH)
        how = (text, icon, RATES.get(option, 0))
        also = ALSO.get(option, "")
        if (how, also) not in same:
            write(also)
            same[how, also] = say(*how)
        base = same[how, also]
        values = VALUES.get(option) or (words.split(",") if words else [low, high])
        if first != "own":
            normal = words.split(",")[int(first) - int(low)] if words else first
            values = [v for v in values if v != normal]
        got = []
        for v in values:
            write(f"{also}\n{option} {v}")
            got.append(say(*how))
        changed = [v for v, g in zip(values, got) if not same_sound(g, base)]
        alive = all(len(g) > 2000 for g in got)
        if f"{name} {option}" in IDLE:
            check(f"setting {option}", alive and not changed, f"is taken at {', '.join(values)} and changes nothing, as the guide says")
            continue
        check(f"setting {option}", alive and (len(changed) == len(values) or (first == "own" and changed)),
              f"heard at {', '.join(changed) or 'none'} of {', '.join(values)}" + ("" if alive and changed else
              f"; {len(base) // 2} samples before, then {[len(g) // 2 for g in got]}"))
    usual = ((RICH, False, 0), "")
    write("")
    check("settings put back", same_sound(say(RICH), same[usual]))
    write("EndPause 1000")
    long = len(m.speak(HELLO)["pcm"])
    write("")
    check("a change is heard in the next message", long > len(m.speak(HELLO)["pcm"]) + 5000)
    o = options[0]
    r = subprocess.run([module, "--settings", o[0], "nonsense"], capture_output=True, text=True)
    check("refuses a wrong value and says what is right", r.returncode == 2 and "can be" in r.stderr, r.stderr.strip())
    value = o[5].split(",")[-1] if o[5] else o[3]
    r = subprocess.run([module, "--settings", o[0], value], capture_output=True, text=True)
    check("the settings command changes one", r.returncode == 0 and r.stdout.startswith(f"{o[0]} is {value}."), r.stdout.strip())
    r = subprocess.run([module, "--settings", "--reset"], capture_output=True, text=True)
    check("and puts all back", r.returncode == 0 and same_sound(say(RICH), same[usual]))
    if name == "infovox230":
        os.remove(os.path.dirname(conf) + "/infovox230-dictionary.txt")
        check("a word of the person's own dictionary", not same_sound(say(RICH), same[usual]))


def language_tests(m, voices):
    """Only the language is asked for, as a screen reader does when a text changes language."""
    tags = list(dict.fromkeys(v[1] for v in voices))
    for tag in tags:
        text = SENTENCES[tag.split("-")[0].lower()]
        m.set(synthesis_voice="NULL", voice="male1", language=tag)
        x = m.speak(f"<speak>{text}</speak>")
        secs = len(x["pcm"]) / max(x["rate"], 1)
        check(f"language {tag}", loud(x["pcm"]) > 1000 and 2 < secs < 15 and x["events"][-1] == "702 END", f"{secs:.2f} s")
        pair = PAIRS.get(tag.split("-")[0].lower())
        if pair:
            check(f"language {tag}, its own letters", *(lambda a, b: (a != b, ""))(
                *(m.speak(f"<speak>{w}</speak>")["pcm"].tobytes() for w in pair)))
    m.set(language="en-US")


def same_sound(a, b):
    """Whether two sounds are the same to a listener. CyberTalk's never are quite: a few samples of one are off by up to 8 of 32768."""
    if a == b or len(a) != len(b):
        return a == b
    return max(abs(x - y) for x, y in zip(array.array("h", a), array.array("h", b))) <= 16


def edge_tests(module):
    """Only silence is cut from a message, and no soft f, h or t at its start or end.
    With SDM_WHOLE the module sends all that the engine makes, to compare with."""
    def sound(word, whole):
        os.environ.update({"SDM_WHOLE": "1"} if whole else {})
        m = Module(module)
        os.environ.pop("SDM_WHOLE", None)
        m.ask("INIT"); m.send("AUDIO"); m.reply(); m.send("audio_output_method=server", "."); m.reply()
        m.set(rate=0, pitch=0, volume=100, voice="male1", language="en-US", synthesis_voice="NULL")
        r = m.speak(f"<speak>{word}</speak>")
        m.ask("QUIT")
        return r["pcm"], r["rate"]
    def moves(x, w):                     # how far it moves in each 5 ms; the level it rests at is not a sound
        return [(max(x[i:i + w]) - min(x[i:i + w])) // 2 for i in range(0, len(x) - w + 1, w)]

    def peak(x, w):                      # of 10 ms: one step to another level is not a sound either
        m = moves(x, w)
        return max(map(min, m, m[1:]), default=0)
    bad, most, before = [], 0, 0
    for word in ("five", "him", "thin", "fish", "cat", "half", "ship"):
        (part, rate), (all_, _) = sound(word, False), sound(word, True)
        at = all_.tobytes().find(part[:200].tobytes())
        if at < 0 or at % 2:
            bad.append(f"{word} is another sound")
            continue
        at //= 2
        n = next((i for i, (a, b) in enumerate(zip(part, all_[at:])) if a != b), min(len(part), len(all_) - at))
        w = rate // 200
        first, last = peak(all_[:at], w), peak(all_[at + n:], w)
        cut = max(first, last)
        most = max(most, cut)
        if cut > 60:
            bad.append(f"{word} loses {first} at the start, {last} at the end; {len(all_)} samples, of them {at} cut before {n}, "
                       f"which start {list(all_[at:at + 6])}")
        faint = next((i * w for i, x in enumerate(moves(all_, w)) if x > 24), 0)
        firm = next((i for i, x in enumerate(all_) if abs(x) > 300), 0)
        before = max(before, (firm - faint) * 1000 // rate)
    check("soft sounds at the edges of a word are kept", not bad,
          "; ".join(bad) or f"the loudest sample cut is {most}, the longest soft start {before} ms")


def main():
    m = Module(sys.argv[1])
    engine = os.path.basename(sys.argv[1])[3:]
    check("starts", "299 OK LOADED" in m.ask("INIT"))
    m.send("AUDIO"); m.reply(); m.send("audio_output_method=pulse", ".")
    check("refuses to play the sound itself", m.reply()[-1].startswith(b"303"))
    m.send("AUDIO"); m.reply(); m.send("audio_output_method=server", ".")
    check("gives its sound to the server", m.reply()[-1].startswith(b"203"))
    m.send("LOGLEVEL"); m.reply(); m.send("log_level=3", ".")
    check("takes a log level", m.reply()[-1].startswith(b"203"))
    voices = [v[4:].split("\t") for v in m.ask("LIST VOICES").splitlines() if v.startswith("200-")]
    check("lists its voices", voices and all(len(v) == 3 for v in voices), f"{len(voices)}")
    check("takes settings", m.set(rate=0, pitch=0, volume=100, voice="male1", language="en-US",
                                  synthesis_voice="NULL", punctuation_mode="none", spelling_mode="off",
                                  cap_let_recogn="none", pitch_range=0).startswith("203"))

    r = m.speak(HELLO)
    secs = len(r["pcm"]) / max(r["rate"], 1)
    check("speaks", r["events"] == ["701 BEGIN", "702 END"] and 1.0 < secs < 12, f"{secs:.2f} s at {r['rate']} Hz")
    check("can be heard", loud(r["pcm"]) > 2000, f"peak {loud(r['pcm'])}")
    check("starts quickly", r["first"] is not None and r["first"] < 5, f"{(r['first'] or 0) * 1000:.0f} ms")
    again = m.speak(HELLO)
    check("says the same again", abs(len(again["pcm"]) - len(r["pcm"])) < r["rate"] / 10)

    for rate, name in ((100, "faster"), (-100, "slower")):
        m.set(rate=rate)
        x = len(m.speak(HELLO)["pcm"])
        check(name, x < len(r["pcm"]) * .8 if rate > 0 else x > len(r["pcm"]) * 1.1, f"{x / r['rate']:.2f} s")
    m.set(rate=0)
    m.set(volume=0)
    check("quieter", 0 < loud(m.speak(HELLO)["pcm"]) < loud(r["pcm"]) * .8)
    m.set(volume=100)
    for pitch in (-100, 100):
        m.set(pitch=pitch)
        x = m.speak(HELLO)
        check(f"pitch {pitch}", loud(x["pcm"]) > 1000 and x["events"][-1] == "702 END")
    m.set(pitch=0)

    usual = m.speak(HELLO)["pcm"]
    if engine not in NO_RANGE:
        m.set(pitch_range=-100)
        flat = m.speak(HELLO)["pcm"]
        m.set(pitch_range=100)
        lively = m.speak(HELLO)["pcm"]
        m.set(pitch_range=0)
        check("pitch range", flat != usual != lively != flat and min(loud(flat), loud(lively)) > 1000)

    MARKS = "<speak>One, two; (three) #4 is it?</speak>"
    sizes = []
    for level in ("none", "some", "most", "all"):
        m.set(punctuation_mode=level)
        sizes.append(len(m.speak(MARKS)["pcm"]) / r["rate"])
    m.set(punctuation_mode="none")
    check("punctuation levels", sizes[0] < sizes[1] < sizes[2] < sizes[3], " ".join(f"{x:.2f} s" for x in sizes))
    sizes = []
    for caps in ("none", "spell"):
        m.set(cap_let_recogn=caps)
        sizes.append(len(m.speak("B", "CHAR")["pcm"]) / r["rate"])
    m.set(cap_let_recogn="none")
    check("the word capital", sizes[1] > sizes[0] + .15, " ".join(f"{x:.2f} s" for x in sizes))
    sizes = [len(m.speak(f"<speak>One.{b} Two.</speak>")["pcm"]) / r["rate"] for b in ("", '<mark name="x"/>', '<break time="700ms"/>')]
    check("a mark makes no long pause", abs(sizes[1] - sizes[0]) < .25, " ".join(f"{x:.2f} s" for x in sizes))
    check("breaks", .6 < sizes[2] - sizes[1] < .8)

    # Without punctuation asked for, a sign may shape the speech but not be named.
    def seconds(text):
        return len(m.speak(f"<speak>{text}</speak>")["pcm"]) / r["rate"]
    limit = max(seconds("One two three.") + .3, seconds("One two, three.") + .1)
    named = {sign: seconds(f"One two {sign} three.") for sign in "()[]{}\"*_~^|\\`"}
    check("no sign is named that was not asked for", max(named.values()) < limit,
          f"{limit:.2f} s at most; " + " ".join(f"{a} {b:.2f}" for a, b in named.items() if b >= limit))

    x = m.speak('<speak>One two three.<mark name="a"/> Four five six. <mark name="b&amp;c"/>Seven eight.<mark name="end"/></speak>')
    check("marks, in order and in place", [n for n, _ in x["marks"]] == ["a", "b&amp;c", "end"]
          and 0 < x["marks"][0][1] < x["marks"][1][1] < x["marks"][2][1] <= len(x["pcm"]), str(x["marks"]))

    LONG = "<speak>" + "This is a long text, which goes on for some time. " * 30 + "</speak>"
    x = m.speak(LONG, stop_after=4000)
    check("stops at once", x["events"][-1] == "703 STOP" and x["stop"] < 5, f"{x['stop'] * 1000:.0f} ms")
    x = m.speak(LONG, stop_after=4000, how="PAUSE")
    check("pauses", x["events"][-1] == "704 PAUSE" and x["stop"] < 5)
    check("a stop with nothing to stop says nothing", (m.send("STOP"), m.ask("LIST VOICES"))[1].startswith("200-"))
    x = m.speak(HELLO)
    check("speaks after a stop", x["events"] == ["701 BEGIN", "702 END"] and len(x["pcm"]) > r["rate"])

    for kind, text in (("CHAR", "a"), ("CHAR", "B"), ("CHAR", "7"), ("CHAR", ","), ("CHAR", "space"),
                       ("KEY", "control_a"), ("KEY", "Escape"), ("SOUND_ICON", "message-new")):
        x = m.speak(text, kind)
        check(f"{kind} {text}", loud(x["pcm"]) > 1000 and x["events"][-1] == "702 END", f"{len(x['pcm']) / r['rate']:.2f} s")

    for name, text in (("entities, accents and signs", "<speak>Caf\u00e9 &amp; na\u00efve \u2014 \u201cquoted\u201d &lt;tag&gt; \u20ac5 &#233;</speak>"),
                       ("other alphabets and emoji", "<speak>\u041f\u0440\u0438\u0432\u0435\u0442 \u4f60\u597d \U0001f600 done</speak>"),
                       ("numbers", "<speak>In 1997, 3.14 of $1,234,567.89 at 10:45 PM on 12/31/2026.</speak>"),
                       ("engine commands in the text", "<speak>&lt;&lt;P7&gt;&gt; [150r] \\Mrk=1\\ {{pitch 5}} %d %s hello</speak>"),
                       ("a very long word", "<speak>" + "abcdefghij" * 60 + " end.</speak>"),
                       ("only signs", "<speak>... --- !!!</speak>"),
                       ("several lines", "<speak>One line.\nAnother line.\n..And a third.</speak>")):
        x = m.speak(text)
        check(name, x["events"][-1:] == ["702 END"])

    for v in voices:
        m.set(synthesis_voice=v[0])
        x = m.speak("<speak>One, two, three.</speak>")
        check(f"voice {v[0]}, {v[1]}", loud(x["pcm"]) > 1000 and x["events"][-1] == "702 END",
              f"{len(x['pcm']) / max(x['rate'], 1):.2f} s")
    m.set(synthesis_voice="NULL")
    if len({v[1] for v in voices}) > 1:
        language_tests(m, voices)
    if subprocess.run([sys.argv[1], "--options"], capture_output=True, stdin=subprocess.DEVNULL).returncode == 0:
        settings_tests(m, sys.argv[1])
        edge_tests(sys.argv[1])
    check("quits", "210 OK QUIT" in m.ask("QUIT") and m.p.wait(10) == 0)
    print(f"{len(failed)} failed" if failed else "all passed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
