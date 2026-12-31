# Infovox 330 on Linux

The sixteen Infovox 330 voices, in twelve languages, for Linda, Orca, Fenrir and every program that speaks through Speech Dispatcher. Made for Sona Linux and NixOS, on 64-bit Intel and AMD computers.

## What you need

The engine and its voices are commercial software of their publisher. They are not in this package, and this project gives no license for them. You need a copy that you may use. One of these is enough:

- The Windows installer of this project, a file whose name starts with `Infovox330SAPI5_Setup`.
- The disk of a Windows computer on which that program is installed.

An old Infovox 330 CD alone is not enough. The engine is started by the file `infovox_host.dll`, as it is on Windows, and that file comes with the Windows version of this project.

## Install it

Download the two files of the release for Sona Linux: one ends in `.nix-closure.xz`, the other in `.store-path.txt`. Then, in the folder with these files:

    xz -dc infovox330-speechd-*.nix-closure.xz | sudo nix-store --import
    nix profile add "$(cat infovox330-speechd-*.store-path.txt)"

Or build it from this repository:

    nix-build -E 'with import <nixpkgs> { }; callPackage ./package.nix { }'

## Set up the voices

Put the Windows installer in your downloads folder. Then start "Set up the Infovox 330 voice" from the menu. It tells you aloud what it does. In the end you hear "Infovox 330 is ready", in the new voice.

In a terminal it is this command:

    infovox330-voice-setup

It looks for the installer in your downloads, and for Infovox 330 on the Windows disks that are open. You can also name the place yourself:

    infovox330-voice-setup ~/Downloads/Infovox330SAPI5_Setup_1.0.2.exe
    infovox330-voice-setup "/run/media/me/Windows/Program Files (x86)/Infovox330SAPI5"

It copies the engine and the voices, about 200 megabytes, and lets every voice say two words. Only when all of them speak is anything put in place. The installer is only opened, never run.

Then choose Infovox 330 in Sona Manager, under Speech, or in your screen reader. Or try it:

    spd-say -o infovox330 "Hello"

## For everybody, and for the text consoles

Fenrir, the screen reader of the text consoles, runs as root. This command puts the voices in a place for everybody on the computer, and gives them to Fenrir. It asks for your password:

    infovox330-voice-setup --system

Other people on the computer then need only `infovox330-voice-setup`, without any file.

On NixOS, `nixos-module.nix` in this repository adds the voice for everybody. The engine still has to be put in place with the command above.

## The voices

American English: Larry and Lucy. British English: Roger. Danish: Poul. Dutch: Rik. Finnish: Matti. French: Pierre. German: Gerhard and Helga. Icelandic: Snorri. Italian: Roberto. Norwegian: Trygve and Vegard. Spanish: Juan. Swedish: AnnMarie and Ingmar.

In the voice list each has its language before its name, for example "American English Larry".

The rate goes from 45 to 499 words a minute. The pitch goes from 30 to 250 hertz. The middle of each slider is the voice's own rate or pitch.

## Voices of your own

On Windows a program with a window makes them. Here it is a command. This makes a slow Larry who says GNOME your way:

    infovox330-voices add "Slow Larry" Larry
    infovox330-voices set "Slow Larry" Rate 110
    infovox330-voices word "Slow Larry" GNOME "guh nome"
    infovox330-voices say "Slow Larry"

Your screen reader lists the new voice among the others when it asks for the list again. These are the settings of a voice:

- `Rate`: words a minute. `Pitch`: hertz. They are the middle of the slider.
- `Volume`: percent, from 0 to 200.
- `RateReach` and `PitchReach`: how many times its own rate or pitch the voice reaches at the end of the slider. 0 means as far as the engine goes.
- `Prefix`: engine tags that go before every text.
- `Language`, `Gender` and `Age`: what the voice says about itself. Screen readers use them to choose a voice.
- `Base`: the voice of the engine it speaks through. `DisplayName`: the name in the list.

The value `default` puts a setting back. The rate, the pitch, the volume, the reaches, the tags and the pronunciations can be set for the engine's own voices too:

    infovox330-voices set Lucy Pitch 180

More commands:

    infovox330-voices                      lists your voices
    infovox330-voices show "Slow Larry"
    infovox330-voices rename "Slow Larry" "Old Larry"
    infovox330-voices remove "Slow Larry"
    infovox330-voices only-mine yes        offers only your own voices
    infovox330-voices import config.ini    takes over your voices from Windows

On Windows, `config.ini` is in the folder `%LOCALAPPDATA%\Infovox330 SAPI5`.

For everybody on the computer, and for Fenrir on the text consoles, write `--system` first:

    sudo infovox330-voices --system add "Slow Larry" Larry

All of this stands in the text file `~/.config/speech-voices/infovox330-voices.ini`. You can edit it by hand. A change is heard in the next message.

## The engine's own tags

A text may hold the engine's own control tags, as on Windows. `\Pit=60\` gives a deep voice, `\Spd=300\` a fast one, `\Pau=500\` half a second of silence, `\Vol=30000\` a softer voice, and `\Vce=Speaker="Lucy"\` another voice. `\Rst\` puts rate and pitch back. A tag lasts to the end of the message. A path such as `C:\Windows\System32` is no tag and is read out.

This turns the tags off:

    infovox330-settings ControlTags no

`infovox330-settings` alone lists all settings. `EndPause` is the silence after a message, for example. Two of them, `SetEngineVolume` and `RealTime`, are there because Windows has them. The engine takes both and changes nothing.

## Remove it

    infovox330-voice-setup --remove
    nix profile remove infovox330-speechd

The first command also deletes the engine and the voices from your folder. If you set it up for everybody, use `infovox330-voice-setup --system --remove` too. Your own voices stay in `~/.config/speech-voices`.

## What is different from Windows

- There is no window for the settings. The command `infovox330-voices` and the text file do the same.
- Speech Dispatcher has no events for words and sentences. It has index marks, and those work.
- The volume is always applied to the sound, because the engine ignores its own. So there is no setting `SoftwareVolume`.
- There are no log files of its own. Messages go to the log of Speech Dispatcher.
- Some letters and signs silence a whole sentence on Windows. An American voice, for example, says nothing when there is an "ä" in the sentence. Here such a letter is replaced by a plain one, and the sentence is spoken. `infovox330-settings PlainLetters no` makes it as on Windows.
- Speech Dispatcher names punctuation at the level your screen reader asks for. So signs like `*` and `_` are only named when you want them.
- The programs for testing on Windows are not here. The tests in this folder take their place.

## What was not tested

It was tested on computers without a sound card: a program listened to what the sound server played. No person has heard it yet on Sona Linux, and it was not tested with a Windows disk in a real computer.

## The files here

- `winload.c` loads the engine's Windows libraries into a small 32-bit Linux program. There is no Wine in it.
- `ivx330.c` speaks with the engine. `voices.c` reads the voices. `adapter.c` prepares the text and the sound.
- `unpack.c` takes the engine and the voices out of the Windows installer.
- `sd_engine.c` is the Speech Dispatcher module, the same in every engine's repository.
- `voices_main.c` is the command `infovox330-voices`.
- The files whose names start with `test_` are the tests.

The files in this folder are under the MIT license. That does not cover the engine and its voices.
