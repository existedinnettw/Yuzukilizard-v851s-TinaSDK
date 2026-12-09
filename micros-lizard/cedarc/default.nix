# Allwinner V853 hardware video encoder userspace for the mainline kernel.
#
# Open parts of the eyesee-mpp libcedarc (base, memory adapter, vencoder
# glue) are built from source; libVE and libvenc_codec are the vendor's
# prebuilt glibc armhf blobs (debug info, not stripped). The ION allocator
# is replaced by dmaheapAlloc.c (dma-buf CMA heap + /dev/cedar_dev import),
# so this needs the cedar_ve kernel driver (linux/0008) and
# CONFIG_DMABUF_HEAPS_CMA.
{
  lib,
  stdenv,
  fetchgit,
  autoPatchelfHook,
}:
stdenv.mkDerivation {
  pname = "cedarc-v853";
  version = "0-unstable-2024";

  src = fetchgit {
    url = "https://github.com/YuzukiHD/TinyVision";
    rev = "356b94946a4887b721423f41711c7bc94fe74a18";
    sparseCheckout = ["tina/openwrt/package/allwinner/multimedia/tina_multimedia/mpp_libcedarc"];
    hash = "sha256-CHmgefmZ9z5HRp7aggDAv3tgeXlHce/A8fQeY7BmY/U=";
  };

  nativeBuildInputs = [autoPatchelfHook];
  buildInputs = [stdenv.cc.cc.lib];

  dontConfigure = true;

  buildPhase = ''
    runHook preBuild
    cd tina/openwrt/package/allwinner/multimedia/tina_multimedia/mpp_libcedarc
    cp ${./dmaheapAlloc.c} memory/dmaheapAlloc.c
    cp ${./cedar-venc.c} cedar-venc.c
    blobs=library/toolchain-sunxi-arm-glibc

    CF="-O2 -fPIC -Wno-error -Wno-implicit-function-declaration -Wno-int-conversion \
        -Wno-incompatible-pointer-types -std=gnu99 \
        -DCONF_KERNEL_VERSION_4_9 -DCONF_KERNEL_IOMMU=1 -DPLATFORM_SURPPORT_SECURE_OS=0 \
        -Iinclude -Ibase/include -Imemory -Ivencoder/base/include"
    LF="-L. -Wl,-rpath,$out/lib"
    cp $blobs/libVE.so $blobs/libvenc_codec.so .

    $CC $CF -shared -o libcdc_base.so base/*.c -lpthread -lrt -ldl
    $CC $CF -shared -o libMemAdapter.so memory/memoryAdapter.c memory/dmaheapAlloc.c \
        $LF -lcdc_base -lpthread
    $CC $CF -shared -o libvenc_base.so vencoder/base/*.c \
        $LF -lcdc_base -lMemAdapter -lVE -lm
    $CC $CF -shared -o libvencoder.so vencoder/vencoder.c \
        $LF -lcdc_base -lMemAdapter -lvenc_base -lVE -lvenc_codec -lm -lpthread
    $CC $CF -o cedar-venc cedar-venc.c \
        $LF -lvencoder -lMemAdapter -lcdc_base -lvenc_base -lVE -lvenc_codec -lpthread -lm
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out/lib $out/bin $out/include/cedarc
    cp libcdc_base.so libMemAdapter.so libvenc_base.so libvencoder.so \
       libVE.so libvenc_codec.so $out/lib/
    cp cedar-venc $out/bin/
    cp include/*.h base/include/*.h vencoder/base/include/*.h $out/include/cedarc/
    runHook postInstall
  '';

  # libvenc_codec.so needs libvenc_base.so from $out/lib
  appendRunpaths = ["${placeholder "out"}/lib"];

  meta = {
    description = "Allwinner V853 VE H.264/JPEG encoder libraries (vendor blobs + open glue)";
    platforms = ["armv7l-linux"];
    license = lib.licenses.unfree;
  };
}
