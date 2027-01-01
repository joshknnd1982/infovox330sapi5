#!@shell@
# SPDX-License-Identifier: MIT
# Puts the engine and the voices of Infovox 330 in place, from a copy that the
# person has, and adds the voice to Speech Dispatcher; or removes both.
set -eu
PATH=@coreutils@/bin:@findutils@/bin:@gnugrep@/bin:$PATH
me=@out@/bin/infovox330-voice-setup
module=@out@/bin/sd_infovox330
everybody=/var/lib/infovox330
own=${XDG_DATA_HOME:-$HOME/.local/share}/infovox330
built_in=@out@/share/infovox330         # only in a package that was built with the files

usage() {
  cat <<END
usage: infovox330-voice-setup [SOURCE]           add the Infovox 330 voices for yourself
       infovox330-voice-setup --system [SOURCE]  for everybody on this computer, and for the text
                                                 consoles, where Fenrir reads; it asks for your password
       infovox330-voice-setup --remove           remove them; --system --remove does it for everybody
       infovox330-voice-setup --spoken           add them, and say aloud what happens (the menu entry)
SOURCE is where the engine and the voices are: the Windows installer
Infovox330SAPI5_Setup with its version, a file that ends in .exe, or the folder of a
Windows computer in which Infovox 330 is installed. Without it, your downloads and the
disks that are open are searched.
END
}

spoken= system= remove= source= told= new=
while [ $# -gt 0 ]; do
  case $1 in
  --spoken) spoken=1 ;;
  --system|--console) system=1 ;;        # the other voices of this kind say --console
  --remove) remove=1 ;;
  --help|-h) usage; exit 0 ;;
  -*) usage >&2; exit 2 ;;
  *) [ -z "$source" ] || { usage >&2; exit 2; }
     source=$1 ;;
  esac
  shift
done

# The menu entry has no terminal to read, so what happens is said aloud.
aloud() { [ -z "$spoken" ] || spd-say -w "$1" > /dev/null 2>&1 || true; }
say() { echo "$1"; aloud "$1"; }
trouble() { echo "$1" >&2; told=1; aloud "$1"; exit 1; }
ended() {                                # whatever it was that went wrong
  [ -z "$new" ] || rm -rf "$new"
  [ "$1" = 0 ] || [ -n "$told" ] \
    || aloud "The Infovox 330 voices could not be added. Start infovox330-voice-setup in a terminal to read why."
}
trap 'ended $?' EXIT

root=
if [ "$(id -u)" = 0 ]; then root=1; fi
if [ -n "$system" ] && [ -z "$root" ]; then
  [ -z "$source" ] || source=$(readlink -f -- "$source")
  set -- --system
  [ -z "$remove" ] || set -- "$@" --remove
  # where the person's own files are, should there be no other source
  if [ -z "$source" ] && [ -z "$remove" ] && [ -e "$own/infovox_host.dll" ]; then source=$own; fi
  [ -z "$source" ] || set -- "$@" "$source"
  sudo "$me" "$@"
  # and for the person too
  if [ -n "$remove" ]; then exit 0; fi
  system= source=
fi
if [ -n "$system" ]; then                # root's own settings are what Fenrir's Speech Dispatcher reads
  HOME=$(echo ~root)
  export HOME
  unset XDG_CONFIG_HOME XDG_DATA_HOME
  files=$everybody
else
  files=$own
fi
conf=${XDG_CONFIG_HOME:-$HOME/.config}/speech-dispatcher/modules/infovox330.conf
bin=$HOME/.local/libexec/speech-dispatcher-modules/sd_infovox330
kept=$HOME/.local/state/infovox330-voice-setup    # for root: keeps Nix from deleting the voice

again() {                                # Fenrir reads its voices as it starts; one that is closed stays closed
  [ -z "$system" ] || systemctl try-restart fenrir.service 2> /dev/null || true
}

# Sona names the engines in your own folder to Speech Dispatcher by itself.
if command -v sona > /dev/null; then sona=1; else sona=; fi
refresh() {
  [ -n "$sona" ] || return 1
  sona speech-refresh || true
}

ours() { [ ! -e "$bin" ] || grep -q 'infovox330-voice-setup' "$bin"; }

release() {                              # what an earlier setup for root had kept
  rm -f "$kept"
  [ -e "$bin" ] && command -v nix-store > /dev/null || return 0
  line=$(tail -n 1 "$bin")
  line=${line#exec \"}
  nix-store --query --roots "${line%/bin/sd_*}" 2> /dev/null | while read -r link _; do
    case $link in */gcroots/infovox330-voice) rm -f "$link" ;; esac
  done || true
}

if [ -n "$remove" ]; then
  ours || trouble "$bin was not made by this command, so it stays."
  [ -z "$system" ] || release
  rm -f "$bin"
  # settings that somebody changed are theirs, and stay
  if [ -e "$conf" ] && [ "$(cat "$conf")" = "$(cat "@out@/etc/speech-dispatcher/modules/infovox330.conf")" ]; then
    rm -f "$conf"
  fi
  if [ -d "$files" ]; then
    rm -rf "$files/Ivx330" "$files/Voices Ivx330" "$files/infovox_host.dll"
    rmdir "$files" 2> /dev/null || true
  fi
  refresh || true
  say "Infovox 330 is removed${system:+ for everybody and from the text consoles}. The voices you made yourself and your settings stay in the folder speech-voices of your configuration, should you want it back."
  again
  exit 0
fi

# ------------------------------------------------- the engine and the voices

# The folder with the engine, in or below a folder; upper and lower case alike.
engine_in() {
  find "$1" -maxdepth "${2:-4}" -iname infovox_host.dll -type f 2> /dev/null | while IFS= read -r f; do
    d=${f%/*}
    if [ -n "$(find "$d" -maxdepth 2 -ipath '*/ivx330/ivx330nt.dll')" ] \
       && [ -n "$(find "$d" -maxdepth 2 -ipath '*/voices ivx330/voicedescriptions.txt')" ]; then
      printf '%s\n' "$d"
      break
    fi
  done
}

search() {                               # an installer among the downloads, or an open Windows disk
  downloads=$(xdg-user-dir DOWNLOAD 2> /dev/null || true)
  for d in "$downloads" "$HOME/Downloads" "$HOME"; do
    [ -d "$d" ] || continue
    f=$(find "$d" -maxdepth 1 -type f -iname 'infovox330sapi5_setup*.exe' 2> /dev/null | sort -V | tail -n 1)
    [ -z "$f" ] || { printf '%s\n' "$f"; return; }
  done
  for d in /run/media/*/* /media/* /media/*/* /mnt /mnt/*; do
    for p in "$d/Program Files (x86)" "$d/Program Files"; do
      [ -d "$p/Infovox330SAPI5" ] || continue
      f=$(engine_in "$p/Infovox330SAPI5" 1)
      [ -z "$f" ] || { printf '%s\n' "$f"; return; }
    done
  done
}

have=
for d in "$files" "$everybody" "$built_in"; do
  if [ -z "$have" ] && [ -n "$(engine_in "$d" 1)" ]; then have=$d; fi
done
if [ -z "$source" ] && [ -z "$have" ]; then
  source=$(search)
  [ -n "$source" ] || trouble "The engine and the voices of Infovox 330 are not on this computer, and this package doesn't bring them. Put the Windows installer, Infovox330SAPI5_Setup with its version, in your downloads folder, or open the disk of a Windows computer in which Infovox 330 is installed. Then start this again."
fi

if [ -n "$source" ]; then
  [ -e "$source" ] || trouble "There is no $source."
  parent=${files%/*}
  mkdir -p "$parent"
  new=$(mktemp -d "$parent/infovox330.new.XXXXXX")
  trap 'exit 1' INT TERM HUP
  say "Infovox 330 is being copied from $source. This takes a minute or less."
  if [ -f "$source" ]; then
    @out@/libexec/infovox330/unpack "$source" "$new/files" \
      || trouble "$source could not be opened. It should be the Windows installer of Infovox 330, complete."
  else
    from=$(engine_in "$source")
    [ -n "$from" ] || trouble "Infovox 330 is not in $source. What is needed is infovox_host.dll, with the folders Ivx330 and Voices Ivx330 beside it, as the Windows version installs them."
    # only what the voice needs, under its usual names; the rest of the Windows program stays behind
    for name in infovox_host.dll Ivx330 'Voices Ivx330'; do
      f=$(find "$from" -mindepth 1 -maxdepth 1 -iname "$name" | head -n 1)
      mkdir -p "$new/files"
      cp -r --no-preserve=mode,ownership -- "$f" "$new/files/$name" || trouble "Not every file could be copied. Is the disk full?"
    done
  fi
  # every voice says a word before anything is put in place
  SDM_DATADIR=$new/files "$module" --voices > "$new/voices" || true
  [ -s "$new/voices" ] || trouble "The files in $source are not complete: no voice was found."
  good=0
  while IFS= read -r voice; do
    if SDM_DATADIR=$new/files "$module" --wav "$new/try.wav" -v "${voice%, *}" "One, two." < /dev/null 2> "$new/why"; then
      good=$((good + 1))
    else
      echo "${voice%, *} does not speak: $(cat "$new/why")" >&2
      echo "$voice" >> "$new/bad"
    fi
  done < "$new/voices"
  [ ! -e "$new/bad" ] || trouble "$(grep -c . "$new/bad") of the voices in $source don't speak here, so nothing was changed."
  chmod -R u=rwX,go=rX "$new/files"
  rm -rf "$files.old"
  if [ -e "$files" ]; then mv "$files" "$files.old"; fi
  mv "$new/files" "$files"
  rm -rf "$files.old" "$new"
  new=
  trap - INT TERM HUP
  echo "$good voices are in $files now."
fi

# --------------------------------------------------------- Speech Dispatcher

ours || trouble "$bin is there already, and was not made by this command. Nothing was changed there."
# Where the installed program is, so that the voice follows its updates.
here=$(command -v sd_infovox330 || echo "$module")
mkdir -p "${conf%/*}" "${bin%/*}"
[ -e "$conf" ] || install -m644 "@out@/etc/speech-dispatcher/modules/infovox330.conf" "$conf"
if [ -n "$system" ]; then
  # root runs the installed copy itself, never one that a person could change
  release
  if command -v nix-store > /dev/null; then
    mkdir -p "${kept%/*}"
    nix-store --realise "@out@" --add-root "$kept" > /dev/null || true
  fi
  printf '#!/bin/sh\n# made by infovox330-voice-setup\nexec "%s" "$@"\n' "$module" > "$bin"
else cat > "$bin" <<END
#!/bin/sh
# made by infovox330-voice-setup
for d in "${here%/*}" "\$HOME/.local/state/nix/profile/bin" "\$HOME/.nix-profile/bin"; do
  [ -x "\$d/sd_infovox330" ] && exec "\$d/sd_infovox330" "\$@"
done
exec "$module" "\$@"
END
fi
chmod 755 "$bin"
line="AddModule \"infovox330\" \"$bin\" \"infovox330.conf\""
if [ -n "$system" ]; then
  if refresh; then echo "Infovox 330 is ready for everybody and on the text consoles. Fenrir starts anew now if it is running, and its speech module can be set to infovox330."
  else echo "Infovox 330 is ready for everybody and for programs that root runs. If root's speechd.conf has AddModule lines, add this one:"; echo "$line"; fi
  again
  exit 0
fi
if refresh; then echo "Infovox 330 is ready. Choose it in Sona Manager, Speech, or try: spd-say -o infovox330 hello"
else echo "Infovox 330 is ready. If your speechd.conf has AddModule lines, add this one:"; echo "$line"; fi
if [ -n "$spoken" ]; then
  if [ -n "$sona" ]; then where="Sona Manager, Speech"; else where="your screen reader's speech settings"; fi
  # in the new voice itself: hearing it is the proof that it works
  spd-say -o infovox330 "Infovox 330 is ready. Choose it in $where." || aloud "Infovox 330 is ready. Choose it in $where."
fi
