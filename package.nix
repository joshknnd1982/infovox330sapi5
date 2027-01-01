# Infovox 330 for Speech Dispatcher, on NixOS and Sona Linux.
#
#   nix-build -E 'with import <nixpkgs> { config.allowUnfree = true; }; callPackage ./package.nix { }'
#
# What it installs:
#   bin/sd_infovox330             the Speech Dispatcher module (linux/)
#   bin/infovox330-voice-setup    adds the voice for a person who uses plain Nix,
#                                 or for the text consoles, or removes it
#   bin/infovox330-voices         voices of one's own
#   bin/infovox330-settings       the engine's own settings
#   bin/infovox330-say            says a text without Speech Dispatcher
#   share/infovox330              the engine and its voices
# nixos-module.nix adds the voice for everybody on a computer.
#
# The engine and its voices are freeware, and have no free software license:
# linux/README.md, "The license", says more. They come from bin/ here. Without them, the
# package takes them from a copy that the person has:
#
#   callPackage ./package.nix { engineFiles = null; }
#
# The engine is a 32-bit Windows library. The module is a small 32-bit Linux
# program that loads it itself; there is no Wine in it.
{ lib, stdenv, pkgsi686Linux, removeReferencesTo, python3, coreutils, findutils, gnugrep, xz
, engineFiles ? lib.fileset.toSource {
    root = ./bin;
    fileset = lib.fileset.unions [ ./bin/infovox_host.dll ./bin/Ivx330 (./bin + "/Voices Ivx330") ];
  }
}:

let
  cc32 = pkgsi686Linux.stdenv.cc;
  libc32 = pkgsi686Linux.stdenv.cc.libc.static;
in
stdenv.mkDerivation {
  pname = "infovox330-speechd";
  version = "1.0.2-1";
  # the Linux part only: the repository also holds the engine and its voices
  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [ ./linux ./CHANGELOG.md ];
  };

  nativeBuildInputs = [ python3 removeReferencesTo ];
  buildInputs = [ xz ];
  dontConfigure = true;

  buildPhase = ''
    runHook preBuild
    build() {
      # a 32-bit program can't read a folder on a disk with big file numbers without the first two
      ${cc32}/bin/cc -D_FILE_OFFSET_BITS=64 -D_TIME_BITS=64 -std=gnu11 -O2 -fno-strict-aliasing -mstackrealign -msse2 -mfpmath=sse -Wall -Wextra \
        -Ilinux ${lib.optionalString (engineFiles != null) ''-DSDM_DATADIR="\"$out/share/infovox330\""''} \
        -static -L${libc32}/lib -o "$@" -lpthread -lm
    }
    build sd_infovox330 linux/sd_engine.c linux/adapter.c linux/ivx330.c linux/winload.c linux/voices.c
    build infovox330-voices linux/voices_main.c linux/voices.c
    $CC -std=gnu11 -O2 -Wall -Wextra -o unpack linux/unpack.c -llzma
    runHook postBuild
  '';

  # Without the engine there is no speech to test: then the tests are that
  # every command says plainly what is missing.
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    python3 linux/test_missing.py .
    ${lib.optionalString (engineFiles != null) ''
      export SDM_DATADIR=${engineFiles}
      python3 linux/test_module.py ./sd_infovox330
      python3 linux/test_voices.py .
    ''}
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    install -Dm755 -t $out/bin sd_infovox330 infovox330-voices
    # they hold all they need of the 32-bit C library, which would come along for a name in it
    remove-references-to -t ${pkgsi686Linux.stdenv.cc.libc} $out/bin/*
    mkdir -p $out/libexec/speech-dispatcher-modules
    ln -s $out/bin/sd_infovox330 $out/libexec/speech-dispatcher-modules/sd_infovox330
    install -Dm755 unpack $out/libexec/infovox330/unpack
    install -Dm644 linux/infovox330.conf $out/etc/speech-dispatcher/modules/infovox330.conf
    install -Dm644 linux/README.md $out/share/doc/infovox330/README.md
    ${lib.optionalString (engineFiles != null) ''
      mkdir -p $out/share/infovox330
      cp -r --no-preserve=mode ${engineFiles}/infovox_host.dll ${engineFiles}/Ivx330 "${engineFiles}/Voices Ivx330" $out/share/infovox330/
    ''}
    for f in say settings voice-setup; do
      substitute linux/$f.sh $out/bin/infovox330-$f \
        --subst-var-by shell ${stdenv.shell} --subst-var out \
        --subst-var-by coreutils ${coreutils} --subst-var-by findutils ${findutils} \
        --subst-var-by gnugrep ${gnugrep} \
        --subst-var-by module infovox330 --subst-var-by command infovox330 \
        --subst-var-by title "Infovox 330"
      chmod 755 $out/bin/infovox330-$f
    done
    mkdir -p $out/share/applications
    substitute linux/voice-setup.desktop $out/share/applications/infovox330-voice-setup.desktop \
      --subst-var-by command infovox330 --subst-var-by title "Infovox 330"
    runHook postInstall
  '';

  disallowedReferences = [ pkgsi686Linux.stdenv.cc.libc ];

  passthru.speechdModules = [ "infovox330" ];

  meta = {
    description = "Speaks with the sixteen voices of Infovox 330, in twelve languages, through Speech Dispatcher";
    longDescription = ''
      A Speech Dispatcher module for the sixteen Infovox 330 voices in twelve
      languages: American and British English, Danish, Dutch, Finnish, French,
      German, Icelandic, Italian, Norwegian, Spanish and Swedish. Linda, Orca,
      Fenrir and every program that speaks through Speech Dispatcher can use
      them.

      The engine and its voices are the original ones for Windows, by
      Babel-Infovox AB. They are freeware, not free software. The small program
      that loads them on Linux is free software.
    '';
    homepage = "https://github.com/joshknnd1982/infovox330sapi5";
    # linux/ is under the MIT license; the engine and its voices are freeware
    license = [ lib.licenses.mit ] ++ lib.optional (engineFiles != null) lib.licenses.unfree;
    sourceProvenance = [ lib.sourceTypes.fromSource ] ++ lib.optional (engineFiles != null) lib.sourceTypes.binaryNativeCode;
    platforms = [ "x86_64-linux" ];
    mainProgram = "infovox330-voices";
  };
}
