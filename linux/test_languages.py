#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""test_languages.py MODULE [VOICE...]: a speech recogniser writes down what
every voice says, a sentence in its language, for a person to compare. Where eSpeak NG is
installed it says the same sentence, because the recogniser itself understands
some languages less well than others. Needs faster-whisper."""
import difflib, re, shutil, subprocess, sys, unicodedata, wave
import numpy as np
from faster_whisper import WhisperModel
from test_module import SENTENCES, Module

NAMES = {"nb": "no", "an": "es"}         # the recogniser's own names, or the nearest language it has
ESPEAK = {"zh": "cmn", "en-GB": "en-gb", "en-US": "en-us", "es-MX": "es-419", "pt-BR": "pt-br", "fr-FR": "fr-fr"}
# One sentence can go wrong in the recogniser itself: it then writes a caption it knows from films. So where the
# first is not understood, these decide.
MORE = {
    "el": ["Τα παιδιά παίζουν στον κήπο με μια κόκκινη μπάλα.", "Ο αδερφός μου μένει στην Αθήνα και δουλεύει σε ένα μεγάλο κατάστημα.",
           "Πόσο κάνει αυτό το βιβλίο; Κάνει εννέα ευρώ."],
    "nl": ["De kinderen spelen buiten in de tuin met een rode bal.", "Mijn broer woont in Amsterdam en werkt in een grote winkel.",
           "Wat kost dit boek? Het kost negen euro."],
    "ca": ["Els nens juguen al jardí amb una pilota vermella.", "El meu germà viu a Barcelona i treballa en una botiga gran.",
           "Quant costa aquest llibre? Costa nou euros."],
    "an": ["Os ninos chugan en o chardín con una pilota roya.", "O mío chirmán vive en Zaragoza y treballa en una botiga gran."],
    "da": ["Børnene leger i haven med en rød bold.", "Min bror bor i København og arbejder i en stor butik."],
}
model = WhisperModel("large-v3-turbo", device="cpu", compute_type="int8", cpu_threads=4)


def plain(s):
    s = unicodedata.normalize("NFKD", s.lower())
    return re.sub(r"[^\w ]", "", "".join(c for c in s if not unicodedata.combining(c)))


def heard(pcm, rate, code, said):
    """what the recogniser wrote down, and how much of the sentence that is, in percent"""
    # a moment of silence around it: the recogniser misses a word that starts at once
    x = np.pad(np.array(pcm, dtype=np.float32) / 32768, int(rate * .4))
    x = np.interp(np.arange(0, len(x), rate / 16000), np.arange(len(x)), x).astype(np.float32)
    text = " ".join(s.text.strip() for s in model.transcribe(x, language=NAMES.get(code, code), beam_size=1)[0])
    return text, 100 * difflib.SequenceMatcher(None, plain(said), plain(text), autojunk=False).ratio()


m = Module(sys.argv[1])
m.ask("INIT")
m.send("AUDIO"); m.reply(); m.send("audio_output_method=server", "."); m.reply()
voices = [v[4:].split("\t") for v in m.ask("LIST VOICES").splitlines() if v.startswith("200-")]


def ours(voice, code, said):
    m.set(rate=0, pitch=0, volume=100, synthesis_voice=voice)
    r = m.speak(f"<speak>{said}</speak>")
    text, share = heard(r["pcm"], r["rate"], code, said)
    print(f"  said:  {said}\n  heard: {text}  ({share:.0f} percent; {len(r['pcm']) / r['rate']:.1f} seconds, "
          f"the loudest sample {max(map(abs, r['pcm']), default=0)})", flush=True)
    return share


def theirs(tag, code, said):
    done = subprocess.run(["espeak-ng", "-v", ESPEAK.get(tag, ESPEAK.get(code, code)), "-w", "/tmp/espeak.wav", said])
    if done.returncode:
        return None
    with wave.open("/tmp/espeak.wav") as w:
        text, share = heard(np.frombuffer(w.readframes(w.getnframes()), np.int16), w.getframerate(), code, said)
    print(f"  eSpeak NG: {text}  ({share:.0f} percent)", flush=True)
    return share


def worse(own, other):
    return own < 75 and own < other - 20 if other is not None else own < 60


poor = []
espeak = shutil.which("espeak-ng")
known = {}                               # what eSpeak NG got, once for each language
for name, tag, _ in voices:
    if len(sys.argv) > 2 and name.split()[-1] not in sys.argv[2:]:
        continue
    code = tag.split("-")[0].lower()
    print(f"{name}, {tag}", flush=True)
    own = ours(name, code, SENTENCES[code])
    if espeak and tag not in known:
        known[tag] = theirs(tag, code, SENTENCES[code])
    other = known.get(tag)
    if worse(own, other) and code in MORE:
        print("  not well understood, so more sentences:", flush=True)
        owns = [ours(name, code, s) for s in MORE[code]]
        others = [theirs(tag, code, s) for s in MORE[code]] if espeak else [None]
        own = sum(owns) / len(owns)
        other = None if None in others else sum(others) / len(others)
    print(f"{name}: {own:.0f} percent" + ("" if other is None else f", eSpeak NG {other:.0f}"), flush=True)
    if worse(own, other):
        poor.append(name)
m.ask("QUIT")
print("much less clear than eSpeak NG: " + ", ".join(poor) if poor else "every voice was understood about as well as eSpeak NG's, or better")
sys.exit(1 if poor else 0)
