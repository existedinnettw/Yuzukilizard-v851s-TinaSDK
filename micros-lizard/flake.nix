{
  description = "MicrOS on Yuzukilizard (Allwinner V851s), vendor 4.9 kernel";

  inputs = {
    micros.url = "path:/home/morgana/uc/micros";
    nixpkgs.follows = "micros/nixpkgs";
  };

  outputs = {micros, ...} @ inputs: let
    system = micros.lib.microsSystem {
      specialArgs = {inherit inputs;};
      modules = [
        ./configuration.nix
        {
          nixpkgs.buildPlatform = "x86_64-linux";
          nixpkgs.hostPlatform = "armv7l-linux";
        }
      ];
    };
    inherit (system) pkgs;
    toplevel = system.config.system.build.toplevel;

    linux-lizard = pkgs.callPackage ./linux {};

    rootfs = pkgs.callPackage (pkgs.path + "/nixos/lib/make-ext4-fs.nix") {
      storePaths = [toplevel];
      volumeLabel = "micros";
      # Stable init path for the kernel cmdline: init=/sbin/init
      populateImageCommands = ''
        mkdir -p ./files/sbin ./files/etc ./files/dev ./files/proc ./files/sys ./files/run ./files/tmp
        ln -s ${toplevel}/init ./files/sbin/init
        echo ${toplevel} > ./files/etc/micros-toplevel
      '';
    };

    mainlineCmdline = "console=ttyS0,115200 earlycon=uart8250,mmio32,0x02500000 loglevel=8 root=/dev/mmcblk0p2 rootwait rootfstype=ext4 rw init=/sbin/init";

    # Kernel artefacts the *vendor* U-Boot 2018 can boot (it has fatload +
    # bootm, but no ext4load/bootz): zImage with the board DTB appended
    # (CONFIG_ARM_APPENDED_DTB), wrapped as legacy uImage and Android boot.img.
    bootFiles = pkgs.buildPackages.runCommand "lizard-boot-files" {
      nativeBuildInputs = with pkgs.buildPackages; [ubootTools android-tools];
    } ''
      mkdir $out
      dtb=${linux-lizard}/dtbs/sun8i-v851s-yuzukilizard.dtb
      cp $dtb $out/
      cat ${linux-lizard}/zImage $dtb > zImage-dtb
      cp zImage-dtb $out/zImage-dtb
      mkimage -A arm -O linux -T kernel -C none -a 0x41000000 -e 0x41000000 \
        -n "linux-${linux-lizard.version}-lizard" -d zImage-dtb $out/uImage
      mkbootimg --kernel zImage-dtb --base 0x40000000 --kernel_offset 0x8000 \
        --pagesize 2048 --cmdline "${mainlineCmdline}" -o $out/boot.img
      cat > $out/README.txt <<EOT
      Vendor U-Boot (Tina 2018.05) boot commands:
        setenv bootargs ${mainlineCmdline}
        fatload mmc 0:1 0x42000000 boot.img; bootm 0x42000000
      or
        fatload mmc 0:1 0x42000000 uImage;   bootm 0x42000000
      EOT
    '';

    # MBR: p1 FAT (64 MiB, kernel) at 32 MiB, p2 ext4 MicrOS root.
    # The 32 MiB gap leaves room for Allwinner boot0/U-Boot should the card
    # ever be made bootable on its own.
    sdImage = pkgs.buildPackages.runCommand "micros-lizard-sd.img" {
      nativeBuildInputs = with pkgs.buildPackages; [util-linux dosfstools mtools];
    } ''
      fsSize=$(stat -c %s ${rootfs})
      bootMiB=64
      truncate -s $(( (32 + bootMiB) * 1024 * 1024 + fsSize )) $out
      echo "label: dos
      start=65536, size=$((bootMiB * 2048)), type=c
      start=$((65536 + bootMiB * 2048)), type=83" | sfdisk $out

      truncate -s $((bootMiB * 1024 * 1024)) boot.vfat
      mkfs.vfat -n LIZBOOT boot.vfat
      mcopy -i boot.vfat ${bootFiles}/* ::/
      dd if=boot.vfat of=$out bs=1M seek=32 conv=notrunc
      dd if=${rootfs} of=$out bs=1M seek=$((32 + bootMiB)) conv=notrunc,sparse
    '';
  in {
    inherit system;
    packages.x86_64-linux = {
      default = system.config.system.build.toplevel;
      inherit toplevel rootfs sdImage linux-lizard bootFiles;
    };
  };
}
