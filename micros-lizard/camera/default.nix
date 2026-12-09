# Raw Bayer capture + software debayer for the V853 CSI (see lizard-cam.c).
{stdenv}:
stdenv.mkDerivation {
  pname = "lizard-cam";
  version = "0.1";
  src = ./lizard-cam.c;
  dontUnpack = true;
  buildPhase = ''
    $CC -O3 -mtune=cortex-a7 -Wall -o lizard-cam $src -lm
  '';
  installPhase = ''
    install -Dm755 lizard-cam $out/bin/lizard-cam
  '';
  meta.mainProgram = "lizard-cam";
}
