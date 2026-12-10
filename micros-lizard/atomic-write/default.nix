# atomic-write FILE: power-safe replace of a file with stdin (see the .c).
{stdenv}:
stdenv.mkDerivation {
  pname = "atomic-write";
  version = "0.1";
  src = ./atomic-write.c;
  dontUnpack = true;
  buildPhase = "$CC -O2 -Wall -Wextra -Werror -o atomic-write $src";
  installPhase = "install -Dm755 atomic-write $out/bin/atomic-write";
  meta.mainProgram = "atomic-write";
}
