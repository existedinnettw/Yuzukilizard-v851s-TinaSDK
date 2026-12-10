# ISP tuning for the GC2053 on the V853: the vendor's "day" register image
# for 1920x1080 (from Allwinner's V853 RTOS ISP server, GPL-2.0), converted
# to the binary load image the sun8i-v853-csi driver requests as
# allwinner/sun8i-v853-isp-gc2053.bin.
{
  runCommand,
  fetchurl,
  python3,
}: let
  rev = "1c28d7544004d37858df5906cfdeb5489199d6ca";
  gc2053 = fetchurl {
    url = "https://raw.githubusercontent.com/aloncpp/r128_sdk/${rev}/lichee/rtos-hal/hal/source/vin/vin_isp/isp_server/isp_cfg/SENSOR_REG_H/gc2053_mipi_1080p_day_reg.h";
    hash = "sha256-+DLBPstzBFbZ3sP4Oz1HG4IkT39iDglYYRU/276Y5lU=";
  };
in
  runCommand "v853-isp-firmware" {nativeBuildInputs = [python3];} ''
    mkdir -p $out/lib/firmware/allwinner
    python3 ${./isp-fw.py} ${gc2053} \
      $out/lib/firmware/allwinner/sun8i-v853-isp-gc2053.bin
  ''
