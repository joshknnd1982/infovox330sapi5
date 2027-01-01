#!/bin/sh
# SPDX-License-Identifier: MIT
# test_setup.sh PACKAGE INSTALLER FILES: puts the engine and the voices in place
# in every way there is, and removes them. INSTALLER is the Windows installer,
# FILES a folder with infovox_host.dll, Ivx330 and "Voices Ivx330". It changes
# /var/lib and /root and needs sudo, so run it only on a computer made for tests.
set -u
pkg=$(readlink -f "$1") installer=$(readlink -f "$2") files=$(readlink -f "$3")
setup=$pkg/bin/infovox330-voice-setup
work=$(mktemp -d)
bad=0
ok() { echo "ok    $1"; }
fail() { echo "FAIL  $1"; bad=$((bad + 1)); }
has() { if echo "$2" | grep -qF -- "$3"; then ok "$1"; else fail "$1: $2"; fi; }
person() { export HOME=$work/$1; unset XDG_CONFIG_HOME XDG_DATA_HOME; mkdir -p "$HOME/Downloads"; data=$HOME/.local/share/infovox330; }
speaks() {                               # all voices are listed, and one is heard
  n=$("$pkg/bin/sd_infovox330" --voices | wc -l)
  "$pkg/bin/sd_infovox330" --wav "$work/x.wav" -v "Swedish Ingmar" "God morgon." && [ "$(stat -c %s "$work/x.wav")" -gt 10000 ] && [ "$n" = 16 ] \
    && ok "$1: $n voices" || fail "$1: $n voices"
}
registered() { test -f "$HOME/.config/speech-dispatcher/modules/infovox330.conf" && test -x "$HOME/.local/libexec/speech-dispatcher-modules/sd_infovox330"; }

# what the menu entry says aloud, and what is played, is written down instead
mkdir "$work/fake"
printf '#!/bin/sh\nfor last; do :; done\necho "$last" >> "%s/said"\n' "$work" > "$work/fake/spd-say"
printf '#!/bin/sh\ncp "$1" "%s/played.wav"\n' "$work" > "$work/fake/pw-play"
chmod +x "$work/fake/spd-say" "$work/fake/pw-play"
export PATH="$work/fake:$PATH"
menu() {                                 # starts the menu entry
  rm -f "$work/said"
  PATH=$pkg/bin:$PATH sh -c "$(sed -n 's/^Exec=//p' "$pkg/share/applications/infovox330-voice-setup.desktop")" > /dev/null 2>&1
  code=$?
  sed 's/^/      said aloud: /' "$work/said"
}

grep -n 'run/current-system\|/nix/var\|/etc/nixos' "$setup" && fail "a folder of NixOS is written into the command" || ok "no folder of NixOS is written into the command"

person anna
menu
[ $code != 0 ] && grep -q "Then start this again" "$work/said" && ok "the menu entry says aloud what is missing" || fail "the menu entry says aloud what is missing"
out=$("$setup" 2>&1) && fail "without the files it fails"
has "without the files it says what to do" "$out" "Put the Windows installer, Infovox330SAPI5_Setup with its version, in your downloads folder"
registered && fail "and adds nothing" || ok "and adds nothing"

echo "This is no installer." > "$HOME/Downloads/Infovox330SAPI5_Setup_0.exe"
out=$("$setup" 2>&1) && fail "a broken installer fails"
has "a broken installer" "$out" "could not be opened"
rm "$HOME/Downloads/Infovox330SAPI5_Setup_0.exe"

cp "$installer" "$HOME/Downloads/"
start=$(date +%s)
out=$("$setup" 2>&1) || fail "the installer among the downloads"
echo "$out"
has "the installer among the downloads, in $(($(date +%s) - start)) seconds" "$out" "Infovox 330 is ready"
speaks "from the installer"
registered && ok "the voice is added" || fail "the voice is added"
ls "$HOME/.local/share" | grep -v '^infovox330$' && fail "something is left over"
ls "$data" | sort | tr '\n' ' '; echo
[ "$(ls "$data" | wc -l)" = 3 ] && ok "only the engine and the voices are kept" || fail "only the engine and the voices are kept"
out=$("$setup" 2>&1) && has "a second time" "$out" "is ready"
"$pkg/bin/infovox330-voices" add "Slow Larry" Larry
"$pkg/bin/infovox330-voices" set "Slow Larry" Rate 100
"$pkg/bin/infovox330-voices" say "Slow Larry" && [ "$(stat -c %s "$work/played.wav")" -gt 120000 ] \
  && ok "a voice of one's own is heard" || fail "a voice of one's own is heard: $(ls -l "$work")"
rm "$HOME/.config/speech-voices/infovox330-voices.ini"
"$setup" --remove > /dev/null
menu
[ $code = 0 ] && tail -n 1 "$work/said" | grep -q "^Infovox 330 is ready" && ok "the menu entry finds the installer and says so" || fail "the menu entry finds the installer and says so"
grep -q "Sona Manager" "$work/said" && fail "where Sona is not, it speaks of Sona Manager" || ok "where Sona is not, it doesn't speak of Sona Manager"
# Sona's command, wherever it is, and an update of the package
mkdir "$work/sona" "$work/place"
printf '#!/bin/sh\necho "$*" > "%s/sona-did"\n' "$work" > "$work/sona/sona"
printf '#!/bin/sh\necho "the installed one: $*"\n' > "$work/place/sd_infovox330"
chmod +x "$work/sona/sona" "$work/place/sd_infovox330"
PATH=$work/sona:$work/place:$PATH "$setup" > /dev/null 2>&1
grep -qs speech-refresh "$work/sona-did" && ok "Sona is told, wherever its command is" || fail "Sona is told, wherever its command is"
[ "$("$HOME/.local/libexec/speech-dispatcher-modules/sd_infovox330" --try)" = "the installed one: --try" ] && ok "the voice follows its updates" || fail "the voice follows its updates"
"$setup" > /dev/null 2>&1
echo "# mine" >> "$HOME/.config/speech-dispatcher/modules/infovox330.conf"
"$setup" --remove > /dev/null
grep -q "# mine" "$HOME/.config/speech-dispatcher/modules/infovox330.conf" && ok "settings that the person changed stay" || fail "settings that the person changed stay"
rm -f "$HOME/.config/speech-dispatcher/modules/infovox330.conf"
echo "no folder" > "$HOME/.local.file"; mv "$HOME/.local" "$HOME/.local.was"; mv "$HOME/.local.file" "$HOME/.local"
menu
[ $code != 0 ] && grep -q "could not be added" "$work/said" && ok "the menu entry says aloud when it can't write" || fail "the menu entry says aloud when it can't write"
rm "$HOME/.local"; mv "$HOME/.local.was" "$HOME/.local"
"$setup" > /dev/null 2>&1

mkdir -p "$work/part" && cp -r "$files/." "$work/part/" && rm "$work/part/Ivx330/Ivx330nt.dll"
out=$("$setup" "$work/part" 2>&1) && fail "a folder that lacks a file fails"
has "a folder that lacks a file" "$out" "Infovox 330 is not in"
mkdir -p "$work/worse" && cp -r "$files/." "$work/worse/" && head -c 100000 "$files/Voices Ivx330/sw00.ddb" > "$work/worse/Voices Ivx330/sw00.ddb"
out=$("$setup" "$work/worse" 2>&1) && echo "note  a voice with a file cut short still made a sound" || has "a folder with a broken voice" "$out" "nothing was changed"
speaks "what was there before is still there"

out=$("$setup" --remove 2>&1); has "removed" "$out" "Infovox 330 is removed"
if registered || [ -e "$data" ]; then fail "nothing is left"; else ok "nothing is left"; fi

# a Windows disk, on which names have other capitals, and which can't be written to
person bert
disk="/media/test/Windows"
sudo mkdir -p "$disk/Program Files (x86)/Infovox330SAPI5"
sudo cp -r "$files/Ivx330" "$disk/Program Files (x86)/Infovox330SAPI5/IVX330"
sudo cp -r "$files/Voices Ivx330" "$disk/Program Files (x86)/Infovox330SAPI5/voices ivx330"
sudo cp "$files/infovox_host.dll" "$disk/Program Files (x86)/Infovox330SAPI5/INFOVOX_HOST.DLL"
out=$("$setup" 2>&1) || fail "a Windows disk"
has "a Windows disk is found" "$out" "Infovox 330 is ready"
speaks "from a Windows disk"
"$setup" --remove > /dev/null
out=$("$setup" "$disk/Program Files (x86)/Infovox330SAPI5" 2>&1); has "its folder named" "$out" "Infovox 330 is ready"

# for everybody and for the text consoles
out=$("$setup" --system 2>&1); echo "$out"
has "for everybody, from the person's own files" "$out" "Infovox 330 is ready for everybody"
[ "$(sudo stat -c %U /var/lib/infovox330/infovox_host.dll)" = root ] && ok "they belong to root" || fail "they belong to root"
sudo test -x /root/.local/libexec/speech-dispatcher-modules/sd_infovox330 && ok "root has the voice, for Fenrir" || fail "root has the voice, for Fenrir"
n=$(sudo env -i HOME=/root PATH=/usr/bin:/bin sh -c 'printf "INIT\nLIST VOICES\nQUIT\n" | /root/.local/libexec/speech-dispatcher-modules/sd_infovox330' | grep -c '^200-')
[ "$n" = 16 ] && ok "and it starts" || fail "and it starts: $n voices"
person cleo
sudo rm -r "$disk"
out=$("$setup" 2>&1); has "another person needs no files" "$out" "Infovox 330 is ready"
speaks "with everybody's files"
"$setup" --remove > /dev/null
[ -e /var/lib/infovox330/infovox_host.dll ] && ok "and takes away only what is their own" || fail "and takes away only what is their own"
person bert
out=$("$setup" --system --remove 2>&1); has "removed for everybody" "$out" "is removed for everybody"
if [ -e /var/lib/infovox330 ] || sudo test -e /root/.local/libexec/speech-dispatcher-modules/sd_infovox330; then fail "nothing is left there"; else ok "nothing is left there"; fi
speaks "the person's own files stay"
rm -rf "$work"
if [ $bad = 0 ]; then echo "all passed"; else echo "$bad failed"; exit 1; fi
