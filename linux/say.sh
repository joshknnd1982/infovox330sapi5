#!@shell@
# SPDX-License-Identifier: MIT
# Says a text with the @title@ voice, without Speech Dispatcher.
#   @command@-say [-v VOICE] [-r RATE] [-p PITCH] TEXT     rate, pitch: -100 to 100
#   @command@-say --voices
[ "${1-}" = --voices ] && exec "@out@/bin/sd_@module@" --voices
if [ $# = 0 ] || [ "$1" = --help ]; then
  echo "usage: @command@-say [-v VOICE] [-r RATE] [-p PITCH] TEXT"
  echo "       @command@-say --voices"
  exit 2
fi
f=$(@coreutils@/bin/mktemp --suffix=.wav) || exit 1
trap '@coreutils@/bin/rm -f "$f"' EXIT
"@out@/bin/sd_@module@" --wav "$f" "$@" || exit 1
for player in pw-play paplay aplay; do
  command -v $player > /dev/null && { $player "$f"; exit; }
done
echo "No sound player was found: pw-play (PipeWire), paplay or aplay is needed." >&2
exit 1
