# Infovox 330 for everybody on a NixOS computer: a voice for every program that
# speaks through Speech Dispatcher. That is Orca and Linda, and also Fenrir on
# the text consoles, which has a Speech Dispatcher of its own, run by root.
#
# In the computer's configuration:
#
#   imports = [ /path/to/this/repository/nixos-module.nix ];
#
# The engine and its voices are not in the package. After this, one command puts
# them in place for everybody, from the Windows installer or a Windows disk:
#
#   infovox330-voice-setup --system
#
# Until then Speech Dispatcher says in its log what is missing, and goes on with
# its other voices.
#
# Sona Linux names its other voices to Speech Dispatcher already. A plain NixOS
# lets Speech Dispatcher look for them, which it stops doing once a voice is
# named, so name eSpeak NG there too:
#
#   services.speechd.config = lib.mkBefore ''
#     AddModule "espeak-ng" "sd_espeak-ng" "espeak-ng.conf"
#     DefaultModule espeak-ng
#   '';
{ config, lib, pkgs, ... }:

let
  voice = pkgs.callPackage ./package.nix { };
in
{
  environment.systemPackages = [ voice ];
  services.speechd.enable = lib.mkDefault true;
  services.speechd.config = lib.mkAfter ''
    AddModule "infovox330" "${voice}/libexec/speech-dispatcher-modules/sd_infovox330" "infovox330.conf"
  '';
  environment.etc."speech-dispatcher/modules/infovox330.conf".source =
    "${voice}/etc/speech-dispatcher/modules/infovox330.conf";
}
