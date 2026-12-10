# Development image: writable ext4 root, root shell on the serial console,
# the full MicrOS userland (coreutils, util-linux, procps, ...), syslog,
# chrony and the register-dump helper.
{pkgs, lib, lvgl-demo, ...}: {
  fileSystems."/" = {
    device = "/dev/mmcblk0p2";
    fsType = "ext4";
  };

  services.getty.enable = true;

  # Passwordless root on the serial console, for register dumps (/dev/mem)
  # and reboots during bring-up. Never ship this.
  users.root.password = lib.mkForce "";

  users.micros = {
    uid = 1000;
    gid = 1000;
    password = "";
  };

  environment.systemPackages = [
    lvgl-demo
    (pkgs.callPackage ../atomic-write {})
    # dump display/DSI/I2C registers for comparison with the vendor kernel
    (pkgs.writeShellScriptBin "lizard-regdump" (builtins.readFile ../lizard-regdump.sh))
    # camera (raw capture + debayer) and the VE hardware encoder
    (pkgs.callPackage ../camera {})
    (pkgs.callPackage ../cedarc {})
    (pkgs.v4l-utils.override { withGUI = false; })
  ];
}
