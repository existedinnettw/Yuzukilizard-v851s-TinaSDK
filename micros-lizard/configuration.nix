{pkgs, lib, config, ...}: let
  lvgl-demo = pkgs.callPackage ./lvgl-demo {};
in {
  # Shared by the debug and release profiles (profiles/*.nix).
  _module.args.lvgl-demo = lvgl-demo;

  # The vendor (Tina) 4.9 kernel + U-Boot on SPI NAND boot us; no initrd,
  # the kernel mounts the TF card directly and runs stage-2 as init.
  system.modulesTree = lib.mkForce [(pkgs.runCommand "no-kernel-modules" {} "mkdir -p $out/lib/modules")];

  # nixos-core's stdio-capture helper runs `/bin/sh -c "exec tee ..."` before
  # /run/booted-system exists. With no initrd, /bin/sh survives from the
  # previous boot, tee is not found, stdout becomes a broken pipe and the
  # Rust init panics (exit 101) on every boot after the first.
  boot.init.stage2Path = "/run/booted-system/sw/bin:${pkgs.busybox}/bin";

  # ISP tuning for the camera (allwinner/sun8i-v853-isp-gc2053.bin). There is
  # no initrd and no /lib on the root, so the firmware is linked to
  # /etc/firmware and the kernel is pointed there (firmware_class.path in
  # flake.nix).
  hardware.firmware = [(pkgs.callPackage ./camera/isp-firmware.nix {})];
  environment.etc."firmware".source = "${config.hardware.firmware}/lib/firmware";

  # Allwinner VE encoder blobs (cedarc/).
  nixpkgs.config.allowUnfreePredicate = pkg: lib.getName pkg == "cedarc-v853";

  # nixpkgs cross bug: skarnet configure runs a bare `pkg-config` that is not
  # in nativeBuildInputs. Provide the target-prefixed wrapper.
  nixpkgs.overlays = [
    (final: prev: {
      # The Tina 4.9 vendor kernel returns EINVAL (not ENOSYS) for syscall 397
      # (statx); glibc only falls back to fstatat64 on ENOSYS, so every dynamic
      # binary dies with "cannot stat shared object: Invalid argument".
      glibc =
        if prev.stdenv.hostPlatform.isAarch32
        then prev.glibc.overrideAttrs (old: {
          patches = (old.patches or []) ++ [./glibc-statx-einval-fallback.patch];
        })
        else prev.glibc;

      # The Tina 4.9 kernel is built without CONFIG_FILE_LOCKING: flock()
      # returns ENOSYS and every runsv dies on "unable to lock supervise/lock".
      # Treat ENOSYS as "lock acquired" (locks only guard double supervision).
      runit =
        if prev.stdenv.hostPlatform.isAarch32
        then prev.runit.overrideAttrs (old: {
          postPatch = (old.postPatch or "") + ''
            for f in src/lock_ex.c src/lock_exnb.c; do
              substituteInPlace $f --replace-fail '#include "lock.h"' '#include "lock.h"
            #include <errno.h>'
              sed -i -E 's/return (flock|lockf)\(([^;]*)\);/int r = \1(\2); if (r == -1 \&\& errno == ENOSYS) return 0; return r;/' $f
            done
            cat src/lock_exnb.c
          '';
        })
        else prev.runit;

      mdevd = prev.mdevd.overrideAttrs (old: {
        nativeBuildInputs = (old.nativeBuildInputs or []) ++ [final.buildPackages.pkg-config];
        configureFlags =
          map (f:
            if f == "--with-pkgconfig=pkg-config"
            then "--with-pkgconfig=${final.stdenv.cc.targetPrefix}pkg-config"
            else f)
          (old.configureFlags or []);
      });
    })
  ];

  networking.firewall.enable = false;
  networking.nftables.enable = false;

  micros.services.lvgl-demo = {
    startOnBoot = true;
    startScript = ''
      #!${pkgs.busybox}/bin/ash
      exec ${lib.getExe lvgl-demo} widgets
    '';
  };
}
