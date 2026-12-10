# Mainline kernel for the Yuzukilizard: linux_latest + rebased V853 series
# (from szemzoa/awboot linux-6.13-rc1-wip.patch) + D310T9362V1 panel + board DTS
# + cedar VE char device (vendor encoder libs), GC2053 sensor, V853 CSI raw capture.
{
  lib,
  linux_latest,
  linuxManualConfig,
}:
linuxManualConfig {
  inherit (linux_latest) version src;
  modDirVersion = linux_latest.modDirVersion;
  configfile = ./config;
  allowImportFromDerivation = true;
  kernelPatches = map (p: {
    name = baseNameOf p;
    patch = p;
  }) [
    ./0001-v853-v851s-soc-support-awboot-wip-rebased-7.2.patch
    ./0002-drm-panel-d310t9362v1.patch
    ./0003-dts-yuzukilizard.patch
    ./0004-drm-sun6i-dsi-get-mod-clk-at-bind.patch
    ./0005-drm-sun8i-mixer-v853-channel-layout.patch
    ./0006-drm-sun6i-dsi-vblank-irq.patch
    ./0007-drm-sun4i-v853-dsi-bsp-trigger-timing.patch
    ./0008-staging-media-sunxi-cedar-ve.patch
    ./0009-media-i2c-gc2053.patch
    ./0010-media-sunxi-v853-csi-raw-capture.patch
    ./0011-media-sunxi-v853-csi-isp.patch
  ];
}
