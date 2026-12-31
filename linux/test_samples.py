#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""test_samples.py MODULE SAMPLES: compares the sound of every voice with the
recordings in samples/, which tools/ivx_render.cpp made on Windows with the
same engine. They should be the same, sample for sample."""
import array, os, subprocess, sys, tempfile, wave

TEXT = {
    "da": "Goddag. Jeg hedder %s, og jeg er en dansk stemme fra Infovox 330. En, to, tre, fire, fem.",
    "nl": "Goedendag. Ik heet %s en ik ben een Nederlandse stem van Infovox 330. Een, twee, drie, vier, vijf.",
    "en-US": "Hello. My name is %s, and I am an American English voice from Infovox 330. One, two, three, four, five.",
    "en-GB": "Good afternoon. My name is %s, and I am a British English voice from Infovox 330. One, two, three, four, five.",
    "fi": "Hyvää päivää. Nimeni on %s, ja olen suomenkielinen ääni Infovox 330:ssä. Yksi, kaksi, kolme, neljä, viisi.",
    "fr": "Bonjour. Je m'appelle %s, et je suis une voix française d'Infovox 330. Un, deux, trois, quatre, cinq.",
    "de": "Guten Tag. Ich heiße %s, und ich bin eine deutsche Stimme von Infovox 330. Eins, zwei, drei, vier, fünf.",
    "is": "Góðan daginn. Ég heiti %s og ég er íslensk rödd frá Infovox 330. Einn, tveir, þrir, fjórir, fimm.",
    "it": "Buongiorno. Mi chiamo %s e sono una voce italiana di Infovox 330. Uno, due, tre, quattro, cinque.",
    "no": "God dag. Jeg heter %s, og jeg er en norsk stemme fra Infovox 330. En, to, tre, fire, fem.",
    "es": "Buenos días. Me llamo %s y soy una voz española de Infovox 330. Uno, dos, tres, cuatro, cinco.",
    "sv": "God dag. Jag heter %s och jag är en svensk röst från Infovox 330. Ett, två, tre, fyra, fem."}


def read(path):
    with wave.open(path, "rb") as w:
        a = array.array("h")
        a.frombytes(w.readframes(w.getnframes()))
        return a, w.getframerate()


home = tempfile.mkdtemp(prefix="voice-test-")
os.environ.update(HOME=home, XDG_CONFIG_HOME=home + "/.config", SDM_WHOLE="1")
module, samples = sys.argv[1:3]
names = {line.split(",")[0].split()[-1]: line.split(",")[0] for line in
         subprocess.run([module, "--voices"], capture_output=True, text=True).stdout.splitlines()}
failed = 0
for file in sorted(os.listdir(samples)):
    if file.startswith("00") or not file.endswith(".wav"):
        continue
    language, speaker = file[3:-4].split("_")
    theirs, rate = read(f"{samples}/{file}")
    for room in ("64000", ""):           # as large pieces as on Windows, and as this module takes them
        os.environ["INFOVOX330_ROOM"] = room
        subprocess.run([module, "--wav", f"{home}/x.wav", "-v", names[speaker], TEXT[language] % speaker], check=True)
        ours, own = read(f"{home}/x.wav")
        apart = [abs(a - b) for a, b in zip(ours, theirs)]
        most, many = max(apart, default=0), sum(x > 0 for x in apart)
        same = own == rate and len(ours) == len(theirs) and most <= (0 if room else 2)
        failed += not same
        print(("ok    " if same else "FAIL  ") + f"{speaker}, {language}, {'large' if room else 'small'} pieces: {len(ours)} samples here, "
              f"{len(theirs)} on Windows; {many} differ, by {most} of 32768 at most", flush=True)
print(f"{failed} failed" if failed else "every voice sounds as it does on Windows")
sys.exit(1 if failed else 0)
