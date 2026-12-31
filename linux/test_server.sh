#!/bin/sh
# SPDX-License-Identifier: MIT
# test_server.sh PACKAGE MODULE COMMAND: the package's voice through a real
# Speech Dispatcher and sound server. What is played is recorded and measured.
# With HEARD=FILE.wav the recording is kept.
# Needs speech-dispatcher, spd-say, pulseaudio, parec, pactl and python3.
set -eu
pkg=$(readlink -f "$1") name=$2 command=$3
work=$(mktemp -d)
export HOME=$work/home XDG_RUNTIME_DIR=$work/run XDG_CONFIG_HOME=$work/home/.config
mkdir -p "$HOME" "$XDG_RUNTIME_DIR" "$work/log"
chmod 700 "$XDG_RUNTIME_DIR"
trouble() {
  echo "PROBLEM: $1"
  grep -i 'audio\|pulse\|plugin\|error\|fail' "$work/log/speech-dispatcher.log" | head -60 | cut -c1-300
  for f in "$work"/log/*; do echo "--- ${f##*/}"; tail -60 "$f" | cut -c1-300; done
  echo "--- sound server"; timeout 5 pactl list short 2>&1 | head -20; tail -20 "$work/pulse.log" 2>/dev/null
  ps -o pid,stat,wchan:20,args | head -30
  exit 1
}
done_() {
  for p in ${rec:-} ${sd:-} ${pulse:-}; do kill "$p" 2>/dev/null || true; done
  wait 2>/dev/null || true               # they still write here while they close
  rm -rf "$work" || true
}
trap done_ EXIT

# the setup command puts the engine in the person's own folder, and removes it
"$pkg/bin/$command-voice-setup"
conf=$HOME/.config/speech-dispatcher/modules/$name.conf
bin=$HOME/.local/libexec/speech-dispatcher-modules/sd_$name
test -f "$conf" && test -x "$bin"

pulseaudio --daemonize=no --exit-idle-time=-1 --log-target=stderr -n -L "module-null-sink sink_name=test" \
  -L module-native-protocol-unix > "$work/pulse.log" 2>&1 &
pulse=$!
i=0; until timeout 5 pactl set-default-sink test 2>/dev/null; do i=$((i + 1)); [ $i -lt 25 ] || trouble "no sound server"; sleep 0.2; done
# Sona Linux, like nixpkgs, sends the sound through libao
echo "default_driver=pulse" > "$HOME/.libao"
cat > "$HOME/.config/speech-dispatcher/speechd.conf" <<END
LogLevel 5
AudioOutputMethod "libao"
AddModule "$name" "$bin" "$conf"
AddModule "espeak-ng" "sd_espeak-ng" "espeak-ng.conf"
DefaultModule $name
END
speech-dispatcher -s -t 0 -L "$work/log" -c unix_socket -S "$work/sock" &
sd=$!
export SPEECHD_ADDRESS="unix_socket:$work/sock"
i=0; while [ ! -S "$work/sock" ]; do i=$((i + 1)); [ $i -lt 50 ] || trouble "Speech Dispatcher did not start"; sleep 0.2; done
# when a module does not load, Speech Dispatcher quietly speaks with another
timeout 20 spd-say -O > "$work/modules" || trouble "no list of modules"
grep -qx "$name" "$work/modules" || { cat "$work/modules"; trouble "$name did not load"; }
echo "voices: $(timeout 20 spd-say -o "$name" -L | tail -n +2 | wc -l)"
parec -d test.monitor --format=s16le --rate=22050 --channels=1 > "$work/heard" &
rec=$!
sleep 0.5
timeout 40 spd-say -o "$name" -w "Good morning. The quick brown fox jumps over the lazy dog. One, two, three, four, five." || trouble "speaking did not end"
sleep 0.5
kill $rec
python3 - "$work/heard" <<'END' || trouble "nothing was heard"
import array, sys
d = open(sys.argv[1], "rb").read()
a = array.array("h", d[:len(d) // 2 * 2])
loud = sum(1 for x in a if abs(x) > 500)
print(f"heard {len(a) / 22050:.1f} s, peak {max(map(abs, a), default=0)}, {loud} loud samples")
sys.exit(0 if loud > 5000 else 1)
END
if [ -n "${HEARD:-}" ]; then
  python3 - "$work/heard" "$HEARD" <<'END'
import sys, wave
with wave.open(sys.argv[2], "wb") as w:
    w.setparams((1, 2, 22050, 0, "NONE", ""))
    d = open(sys.argv[1], "rb").read()
    w.writeframes(d[:len(d) // 2 * 2])
END
fi
# how quickly it answers through all this, compared with eSpeak NG
if grep -qx espeak-ng "$work/modules"; then with=espeak-ng; else with=; fi
python3 "$(dirname "$0")/test_service.py" "$work/sock" "$name" $with || trouble "too slow"

# the menu entry: sets the voice up and says so, in that voice
entry=$pkg/share/applications/$command-voice-setup.desktop
sh -c "PATH=$pkg/bin:\$PATH; $(sed -n 's/^Exec=//p' "$entry")" > /dev/null
i=0; until grep -q 'is ready. Choose it in Sona Manager' "$work/log/speech-dispatcher.log"; do
  i=$((i + 1)); [ $i -lt 25 ] || trouble "the menu entry said nothing"; sleep 0.2; done
"$pkg/bin/$command-voice-setup" --remove
test ! -e "$conf" && test ! -e "$bin"
echo "ok: heard through Speech Dispatcher, set up and removed"
