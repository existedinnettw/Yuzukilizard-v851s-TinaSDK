{
  description = "MicrOS on Yuzukilizard (Allwinner V851s), mainline kernel";

  inputs = {
    micros.url = "github:existedinnettw/micros";
    nixpkgs.follows = "micros/nixpkgs";
  };

  # Two profiles share the kernel and the common configuration:
  #   debug   - ext4 rw root, root shell on ttyS0, full userland (bring-up)
  #   release - xz squashfs ro root + tmpfs overlay, runs the app only
  # Outputs: sdImage-{debug,release}, bootFiles-{debug,release},
  #          rootfs-{debug,release}, toplevel-{debug,release}.
  # sdImage/rootfs/bootFiles/toplevel without suffix are the debug ones.
  outputs = {micros, ...} @ inputs: let
    mkSystem = profile:
      micros.lib.microsSystem {
        specialArgs = {inherit inputs;};
        modules = [
          ./configuration.nix
          ./profiles/${profile}.nix
          {
            nixpkgs.buildPlatform = "x86_64-linux";
            nixpkgs.hostPlatform = "armv7l-linux";
          }
        ];
      };

    debug = mkSystem "debug";
    release = mkSystem "release";
    inherit (debug) pkgs;

    linux-lizard = pkgs.callPackage ./linux {};
    cedarc = pkgs.callPackage ./cedarc {};
    lizard-cam = pkgs.callPackage ./camera {};

    # Kernel artefacts the *vendor* U-Boot 2018 can boot (it has fatload +
    # bootm, but no ext4load/bootz): zImage with the board DTB appended
    # (CONFIG_ARM_APPENDED_DTB), wrapped as legacy uImage and Android boot.img.
    # With the appended DTB the kernel ignores U-Boot's bootargs and uses
    # /chosen/bootargs, so the profile's cmdline is written into the DTB.
    mkBootFiles = name: cmdline:
      pkgs.buildPackages.runCommand "lizard-boot-files-${name}" {
        nativeBuildInputs = with pkgs.buildPackages; [ubootTools android-tools dtc];
      } ''
        mkdir $out
        dtb=$out/sun8i-v851s-yuzukilizard.dtb
        cp ${linux-lizard}/dtbs/sun8i-v851s-yuzukilizard.dtb $dtb
        chmod u+w $dtb
        fdtput -t s $dtb /chosen bootargs "${cmdline}"
        [ "$(fdtget $dtb /chosen bootargs)" = "${cmdline}" ]
        cat ${linux-lizard}/zImage $dtb > zImage-dtb
        cp zImage-dtb $out/zImage-dtb
        mkimage -A arm -O linux -T kernel -C none -a 0x41000000 -e 0x41000000 \
          -n "linux-${linux-lizard.version}-lizard" -d zImage-dtb $out/uImage
        mkbootimg --kernel zImage-dtb --base 0x40000000 --kernel_offset 0x8000 \
          --pagesize 2048 --cmdline "${cmdline}" -o $out/boot.img
        cat > $out/README.txt <<EOT
        Vendor U-Boot (Tina 2018.05) boot commands:
          setenv bootargs ${cmdline}
          fatload mmc 0:1 0x42000000 boot.img; bootm 0x42000000
        or
          fatload mmc 0:1 0x42000000 uImage;   bootm 0x42000000
        EOT
      '';

    # ---- debug: ext4, writable ------------------------------------------
    debugToplevel = debug.config.system.build.toplevel;
    debugCmdline = "console=ttyS0,115200 earlycon=uart8250,mmio32,0x02500000 loglevel=8 root=/dev/mmcblk0p2 rootwait rootfstype=ext4 rw init=/sbin/init panic=5 vt.global_cursor_default=0 firmware_class.path=/etc/firmware";
    debugRootfs = pkgs.callPackage (pkgs.path + "/nixos/lib/make-ext4-fs.nix") {
      storePaths = [debugToplevel];
      volumeLabel = "micros";
      # Stable init path for the kernel cmdline: init=/sbin/init
      populateImageCommands = ''
        mkdir -p ./files/sbin ./files/etc ./files/dev ./files/proc ./files/sys ./files/run ./files/tmp
        ln -s ${debugToplevel}/init ./files/sbin/init
        echo ${debugToplevel} > ./files/etc/micros-toplevel
      '';
    };

    # ---- release: squashfs + tmpfs overlay ------------------------------
    releaseToplevel = release.config.system.build.toplevel;
    releaseCmdline = "console=ttyS0,115200 loglevel=4 root=/dev/mmcblk0p2 rootwait rootfstype=squashfs ro init=/sbin/init panic=5 vt.global_cursor_default=0 firmware_class.path=/etc/firmware";
    rbusybox = release.pkgs.busybox;

    # PID 1 on the squashfs: put a tmpfs-backed overlay over the read-only
    # root, pivot into it and hand off to MicrOS stage 2 (which expects a
    # writable /etc, /var, /root, ...). /dev (devtmpfs, mounted by the
    # kernel) is moved across. The old root stays mounted on /.ro.
    overlayInit = pkgs.writeTextFile {
      name = "lizard-overlay-init";
      executable = true;
      text = ''
        #!${rbusybox}/bin/ash
        PATH=${rbusybox}/bin
        mount -t tmpfs -o mode=0755,size=25% tmpfs /.rw
        mkdir -p /.rw/upper /.rw/work /.rw/root
        mount -t overlay overlay \
          -o lowerdir=/,upperdir=/.rw/upper,workdir=/.rw/work /.rw/root
        mount --move /dev /.rw/root/dev
        cd /.rw/root
        pivot_root . .ro
        exec chroot . ${releaseToplevel}/init
      '';
    };

    # Files nothing on the device reads: docs, headers, static libs, locale
    # sources/translations, iconv modules and sanitizer runtimes. The store
    # is copied into the image, so pruning does not touch the real paths;
    # the image is never managed by nix on the device.
    pruneStore = ''
      chmod -R u+w nix/store
      for d in nix/store/*/; do
        rm -rf "$d"share/{man,doc,info,locale,i18n,bash-completion,zsh,fish,gtk-doc,devhelp,gdb} \
               "$d"include "$d"lib/pkgconfig "$d"lib/cmake "$d"lib/gconv
      done
      rm -f nix/store/*-gcc-*-lib/*/lib/lib{asan,ubsan,gomp,itm,ssp}.so*
      find nix/store \( -name '*.a' -o -name '*.la' -o -name '*-gdb.py' \) -delete

      # Every DT_NEEDED must still resolve to a library in the image.
      readelf=${pkgs.pkgsBuildBuild.binutils-unwrapped}/bin/readelf
      find nix/store -type f -perm -u+x -o -type f -name '*.so*' | while read -r f; do
        $readelf -d "$f" 2>/dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' || true
      done | sort -u > needed
      find nix/store -name '*.so*' -printf '%f\n' | sort -u > have
      missing=$(comm -23 needed have)
      if [ -n "$missing" ]; then
        echo "pruned image misses libraries: $missing" >&2
        exit 1
      fi
    '';

    releaseRootfs = pkgs.buildPackages.runCommand "micros-lizard-release.squashfs" {
      nativeBuildInputs = [pkgs.buildPackages.squashfsTools];
      closure = pkgs.buildPackages.closureInfo {rootPaths = [releaseToplevel overlayInit];};
    } ''
      mkdir -p root/nix/store
      cd root
      xargs -I{} cp -a {} nix/store/ < $closure/store-paths
      ${pruneStore}
      rm needed have
      mkdir -p sbin etc dev proc sys run tmp .rw .ro
      ln -s ${overlayInit} sbin/init
      echo ${releaseToplevel} > etc/micros-toplevel
      cd ..
      mksquashfs root $out -comp xz -Xbcj arm -b 256K \
        -all-root -no-xattrs -noappend -no-progress
    '';

    # MBR: p1 FAT (kernel) at 32 MiB, p2 MicrOS root.
    # The 32 MiB gap leaves room for Allwinner boot0/U-Boot should the card
    # ever be made bootable on its own.
    mkSdImage = name: bootFiles: bootFileNames: rootfs: bootMiB:
      pkgs.buildPackages.runCommand "micros-lizard-${name}-sd.img" {
        nativeBuildInputs = with pkgs.buildPackages; [util-linux dosfstools mtools];
      } ''
        fsSize=$(stat -c %s ${rootfs})
        truncate -s $(( (32 + ${toString bootMiB}) * 1024 * 1024 + fsSize )) $out
        echo "label: dos
        start=65536, size=$((${toString bootMiB} * 2048)), type=c
        start=$((65536 + ${toString bootMiB} * 2048)), type=83" | sfdisk $out

        truncate -s $((${toString bootMiB} * 1024 * 1024)) boot.vfat
        mkfs.vfat -n LIZBOOT boot.vfat
        mcopy -i boot.vfat ${bootFileNames} ::/
        dd if=boot.vfat of=$out bs=1M seek=32 conv=notrunc
        dd if=${rootfs} of=$out bs=1M seek=$((32 + ${toString bootMiB})) conv=notrunc,sparse
      '';

    bootFiles-debug = mkBootFiles "debug" debugCmdline;
    bootFiles-release = mkBootFiles "release" releaseCmdline;
    sdImage-debug = mkSdImage "debug" bootFiles-debug "${bootFiles-debug}/*" debugRootfs 64;
    # Only boot.img (~6 MiB) + README; 16 MiB is a comfortable FAT16.
    sdImage-release = mkSdImage "release" bootFiles-release
      "${bootFiles-release}/boot.img ${bootFiles-release}/README.txt" releaseRootfs 16;
  in {
    system = debug;
    inherit release;
    packages.x86_64-linux = {
      default = debugToplevel;
      toplevel = debugToplevel;
      toplevel-debug = debugToplevel;
      toplevel-release = releaseToplevel;
      rootfs = debugRootfs;
      rootfs-debug = debugRootfs;
      rootfs-release = releaseRootfs;
      bootFiles = bootFiles-debug;
      sdImage = sdImage-debug;
      inherit linux-lizard cedarc lizard-cam bootFiles-debug bootFiles-release sdImage-debug sdImage-release;
    };
  };
}
