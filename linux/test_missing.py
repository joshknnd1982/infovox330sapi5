#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""test_missing.py FOLDER: what a person hears and reads while the engine and
the voices are not on the computer. FOLDER has sd_infovox330 and
infovox330-voices in it."""
import os, subprocess, sys, tempfile

home = tempfile.mkdtemp(prefix="voice-test-")
os.environ.update(HOME=home, XDG_CONFIG_HOME=home + "/.config", XDG_DATA_HOME=home + "/data", SDM_DATADIR=home)
folder, failed = os.path.abspath(sys.argv[1]), 0
SAID = "The engine and the voices of Infovox 330 are not on this computer yet. The command infovox330-voice-setup puts them in place"


def check(what, ok, detail=""):
    global failed
    failed += not ok
    print(("ok    " if ok else "FAIL  ") + what + (f"  ({detail})" if detail else ""), flush=True)


def run(*words, text=""):
    r = subprocess.run([f"{folder}/{words[0]}", *words[1:]], input=text, capture_output=True, text=True, timeout=30)
    return r.returncode, r.stdout, r.stderr


code, out, err = run("sd_infovox330", text="INIT\n")
check("Speech Dispatcher is told that the voice can't start, and why", code == 1 and out.startswith("399-" + SAID) and out.endswith("399 ERR CANT INIT MODULE\n"), out.strip())
code, out, err = run("sd_infovox330", "--wav", f"{home}/x.wav", "Hello.")
check("so is a person who asks for a sound file", code == 1 and SAID in err and not os.path.exists(f"{home}/x.wav"), err.strip())
code, out, err = run("sd_infovox330", "--voices")
check("no voice is listed", out == "" and SAID in err)
code, out, err = run("infovox330-voices")
check("infovox330-voices says it", code == 1 and SAID in err and not out)
code, out, err = run("infovox330-voices", "add", "Slow Larry", "Larry")
check("and makes no voice from nothing", code == 1 and SAID in err and not os.path.exists(home + "/.config"))
code, out, err = run("infovox330-voices", "--help")
check("its help is there all the same", code == 0 and "infovox330-voices add NAME VOICE" in out)
code, out, err = run("sd_infovox330", "--settings")
check("so are the settings", code == 0 and "ControlTags is yes" in out)
# files that are something else than the engine
os.makedirs(home + "/Ivx330")
os.makedirs(home + "/Voices Ivx330")
for name in ("infovox_host.dll", "Ivx330/Ivx330nt.dll", "Voices Ivx330/VoiceDescriptions.txt"):
    with open(f"{home}/{name}", "w") as f:
        f.write("This is a text and no engine.\n" * 50)
code, out, err = run("sd_infovox330", text="INIT\n")
check("wrong files are refused, without a crash", code == 1 and out.endswith("399 ERR CANT INIT MODULE\n"), out.split("\n")[0])
print(f"{failed} failed" if failed else "all passed")
sys.exit(1 if failed else 0)
