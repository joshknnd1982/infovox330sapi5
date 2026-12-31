# Infovox 330 on Linux

The sixteen Infovox 330 voices, in twelve languages, for Linda, Orca, Fenrir and every program that speaks through Speech Dispatcher. Made for Sona Linux and NixOS, on 64-bit Intel and AMD computers.

## Install it

Download the two files of the release for Sona Linux: one ends in `.nix-closure.xz`, the other in `.store-path.txt`. Then, in the folder with these files:

    xz -dc infovox330-speechd-*.nix-closure.xz | sudo nix-store --import
    nix profile add "$(cat infovox330-speechd-*.store-path.txt)"

Or build it from this repository:

    nix-build -E 'with import <nixpkgs> { config.allowUnfree = true; }; callPackage ./package.nix { }'

The engine and all sixteen voices are in it, about 200 megabytes. Nothing else is needed.

## Add the voice

Start "Set up the Infovox 330 voice" from the menu. In the end you hear "Infovox 330 is ready", in the new voice.

In a terminal it is this command:

    infovox330-voice-setup

Then choose Infovox 330 in Sona Manager, under Speech, or in your screen reader. Or try it:

    spd-say -o infovox330 "Hello"

## For everybody, and for the text consoles

Fenrir, the screen reader of the text consoles, runs as root. This command gives the voices to Fenrir. It asks for your password:

    infovox330-voice-setup --system

On NixOS, `nixos-module.nix` in this repository adds the voice for everybody on the computer, and for Fenrir.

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

If you set it up for the text consoles, use `infovox330-voice-setup --system --remove` too. Your own voices stay in `~/.config/speech-voices`.

## What is different from Windows

- There is no window for the settings. The command `infovox330-voices` and the text file do the same.
- Speech Dispatcher has no events for words and sentences. It has index marks, and those work.
- The volume is always applied to the sound, because the engine ignores its own. So there is no setting `SoftwareVolume`.
- There are no log files of its own. Messages go to the log of Speech Dispatcher.
- Some letters and signs silence a whole sentence on Windows. An American voice, for example, says nothing when there is an "ä" in the sentence. Here such a letter is replaced by a plain one, and the sentence is spoken. `infovox330-settings PlainLetters no` makes it as on Windows.
- Speech Dispatcher names punctuation at the level your screen reader asks for. So signs like `*` and `_` are only named when you want them.
- The programs for testing on Windows are not here. The tests in this folder take their place.

## What was not tested

It was tested on computers without a sound card: a program listened to what the sound server played. No person has heard it yet on Sona Linux, and it was not tested on a real computer.

## A package without the engine

Who builds the package can leave the engine and its voices out:

    nix-build -E 'with import <nixpkgs> { }; callPackage ./package.nix { engineFiles = null; }'

Then `infovox330-voice-setup` takes them from the Windows installer of this project in your downloads folder, or from the disk of a Windows computer on which that program is installed. You can also name the place:

    infovox330-voice-setup ~/Downloads/Infovox330SAPI5_Setup_1.0.2.exe

It copies the files, and lets every voice say two words before it puts anything in place. The installer is only opened, never run. With `--system` it puts them in a place for everybody.

## The files here

- `winload.c` loads the engine's Windows libraries into a small 32-bit Linux program. There is no Wine in it.
- `ivx330.c` speaks with the engine. `voices.c` reads the voices. `adapter.c` prepares the text and the sound.
- `unpack.c` takes the engine and the voices out of the Windows installer, for the package without them.
- `sd_engine.c` is the Speech Dispatcher module, the same in every engine's repository.
- `voices_main.c` is the command `infovox330-voices`.
- The files whose names start with `test_` are the tests.

## The license

The files in this folder are under the MIT license. That does not cover the engine and its voices, which are freeware. The engine's own files name Babel-Infovox AB as their owner. Josh Kennedy, who makes this project, asked Acapela Group about the Infovox engines and was told that they are now freeware, which means free of charge. Josh Kennedy also says that the owner gave permission to include them here. They have no free software license, so Nix treats the package as unfree.

Infovox 330 used to look for its license before it spoke. `infovox_host.dll` switches that off, on Windows and on Linux, and `cryput.dll` stands in for the publisher's license library. So the voices need no license file and no dongle.
