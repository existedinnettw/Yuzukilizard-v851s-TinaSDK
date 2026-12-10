# Production image: the board runs the application plus a busybox root
# shell on the serial console. No PAM,
# no setuid wrappers, no syslog/chrony/networking, and a minimal PATH
# (busybox + runit). The root filesystem is a read-only xz squashfs with a
# tmpfs overlay on top (see flake.nix), so power loss cannot corrupt it and
# changes made there are lost on reboot. Data to keep goes to /data (ext4,
# checked at boot), written with atomic-write. See docs/power-loss.md.
{config, lib, pkgs, lvgl-demo, ...}: let
  serviceOff = {
    enable = lib.mkForce false;
    startOnBoot = lib.mkForce false;
  };
in {
  fileSystems."/" = {
    device = "/dev/mmcblk0p2";
    fsType = "squashfs";
    options = ["ro"];
  };

  # MicrOS's getty uses shadow's login and forces PAM (linux-pam,
  # systemd-libs, db). Use busybox getty + login instead: same root shell
  # on ttyS0, no PAM.
  services.getty.enable = false;
  micros.services.console = {
    startOnBoot = true;
    startScript = ''
      #!${pkgs.busybox}/bin/ash
      exec ${pkgs.busybox}/bin/busybox getty -l ${pkgs.busybox}/bin/login 115200 ttyS0 vt100
    '';
  };
  # Empty root password, as in debug. For a locked-down build set a hash
  # busybox login understands, e.g. `mkpasswd -m sha-512`.
  users.root.password = lib.mkForce "";
  # chrony pulls in gnutls, p11-kit, unbound, nettle, gmp, libevent.
  services.chronyd.enable = false;
  # Kernel messages stay on the serial console / dmesg.
  system.logging.enable = false;
  # No network interfaces are configured on this board. MicrOS's runit
  # service builder ignores `enable` when generating /etc/service, so also
  # drop the files and keep the boot manager from starting it.
  # The same applies to the setuid-wrapper service: release has no wrappers,
  # and its script needs GNU `ln --symbolic`, which busybox lacks.
  micros.services.networking = serviceOff;
  micros.services.suid-sgid-wrappers = serviceOff;
  environment.etc = lib.genAttrs [
    "service/networking/run"
    "service/networking/down"
    "service/networking/log/run"
    "service/suid-sgid-wrappers/run"
    "service/suid-sgid-wrappers/down"
    "service/suid-sgid-wrappers/log/run"
    # CA bundle and /etc/services: nothing talks to the network.
    "ssl/certs/ca-certificates.crt"
    "ssl/certs/ca-bundle.crt"
    "services"
  ] (_: {enable = lib.mkForce false;});

  # Only built-in drivers (no kernel modules), so no modprobe/kmod
  # (+ xz, zstd, openssl) for the kernel's usermode helper.
  system.activationScripts.modprobe = lib.mkForce "";

  # The activation scripts use shadow's useradd/groupadd; without login
  # there is nothing to authenticate, so build it without PAM (drops
  # linux-pam, audit, systemd-libs, db; tcb links PAM too).
  nixpkgs.overlays = [
    (final: prev: {shadow = prev.shadow.override {pam = null; withTcb = false;};})
  ];

  # Only root runs anything; setuid mount/umount would drag in the full
  # util-linux (+ sqlite, libcap-ng, ...) on top of util-linux-minimal.
  security.wrappers.mount.enable = false;
  security.wrappers.umount.enable = false;

  # Replace the default package set (coreutils, procps, iputils, kmod,
  # dhcpcd, ifupdown, fuse, dosfstools, ...) with what services need.
  # runit-compat/runit come from the init backend.
  environment.systemPackages = lib.mkForce (
    [pkgs.busybox lvgl-demo (pkgs.callPackage ../atomic-write {})] ++ config.boot.init.currentBackend.requiredPackages
  );
}
