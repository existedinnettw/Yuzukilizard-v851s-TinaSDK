# MicrOS on the Yuzukilizard (Allwinner V851s)

Mainline Linux 7.2.8 + [MicrOS](https://github.com/existedinnettw/micros)
(runit) for the Lizard board. The vendor U-Boot on SPI NAND boots `boot.img`
from the TF card's FAT partition; NAND is left untouched.

## Profiles

| | debug | release |
|---|---|---|
| root fs | ext4, read-write | xz squashfs, read-only, tmpfs overlay; ext4 `/data` |
| login | MicrOS getty (shadow login + PAM) | busybox getty + login |
| userland | coreutils, util-linux, procps, ... | busybox, runit, the app |
| services | getty, syslog, chrony, networking, setuid wrappers, lvgl-demo | console, mdevd, lvgl-demo |
| closure | 140 MiB | 70 MiB (38 MB in the image after pruning) |
| root image | 143 MB | 10 MB |
| SD image | 367 MB | 61 MB |
| RAM after boot | 18 MB | 14 MB |

Both use the same kernel. Root logs in with an empty password on ttyS0
(115200) in both; for a locked-down release set `users.root.password` in
`profiles/release.nix` to a hash (`mkpasswd -m sha-512`).

```sh
nix build .#sdImage-release -o sd-image-release   # or .#sdImage-debug
dd if=sd-image-release of=/dev/sdX bs=1M conv=fsync
```

U-Boot: `sunxi_card0_probe; fatload mmc 0:1 0x42000000 boot.img; bootm 0x42000000`.

### Booting from the card automatically

The vendor U-Boot's environment (saved in SPI NAND) is changed once, over
serial at the `=>` prompt, so it tries the card first and falls back to Tina
on NAND:

```
setenv sd_probe sunxi_card0_probe
setenv sd_load 'mw.l 0x42000000 0 0x200; fatload mmc 0:1 0x42000000 boot.img'
setenv sd_boot 'bootm 0x42000000'
setenv boot_normal 'run sd_probe sd_load sd_boot; sunxi_flash read 44800000 ${boot_partition};bootm 44800000'
saveenv
```

`bootcmd` (`run setargs_nand_ubi boot_normal`) is left alone; the vendor
"update bootcmd" step at boot rewrites `bootcmd`, not `boot_normal`.
`run a b c` stops at the first failing command, so no card or no `boot.img`
falls through to the NAND boot. The probe must come first: `fatload` on an
unprobed MMC data-aborts and hangs. The `mw.l` clears the boot.img header
area so a stale image in RAM is never booted. Note `panic=5`: a MicrOS
kernel that panics reboots into the card again; remove the card to get Tina.

To undo: `setenv boot_normal 'sunxi_flash read 44800000 ${boot_partition};bootm 44800000'; saveenv`.

Other outputs: `bootFiles-*`, `rootfs-*`, `toplevel-*`, `linux-lizard`.
Unsuffixed `sdImage`/`rootfs`/`bootFiles`/`toplevel` are the debug ones.

### Release details

- **Read-only root.** `/sbin/init` is a small busybox script: it mounts a
  tmpfs on `/.rw` (4 MiB cap, ~200 KB used), overlays it on the squashfs,
  mounts size-capped tmpfs on `/tmp` (8 MiB) and `/var/log` (1 MiB), checks
  and mounts `/data`, moves `/dev`, `pivot_root`s (old root on `/.ro`) and
  execs MicrOS stage 2. Runtime changes outside `/data` are lost on reboot.
  Needs `CONFIG_OVERLAY_FS=y`.
- **`/data`** is p3, ext4 with a journal (64 MiB in the image), the only
  place written on the card. `e2fsck -p` runs before every mount. Replace
  files with `atomic-write FILE < data` (write, fsync, rename, fsync dir).
  Why and how: [docs/power-loss.md](docs/power-loss.md).
- **Pruning.** The store is copied into the image and docs, headers, static
  libraries, glibc locale sources/translations/gconv modules and the gcc
  sanitizer runtimes are deleted (glibc alone goes from 30 MB to ~1 MB).
  The build fails if any `DT_NEEDED` library is missing afterwards.
- **Dropped:** PAM (getty, shadow built `pam = null; withTcb = false`),
  chrony (gnutls, p11-kit, unbound), syslog, networking, setuid
  mount/umount wrappers (full util-linux, sqlite, kernel headers), kmod
  (no modules), CA bundle, `/etc/services`.

## Kernel command line

With `CONFIG_ARM_APPENDED_DTB` the kernel ignores the vendor U-Boot's
`bootargs` and uses `/chosen/bootargs` from the appended DTB. `flake.nix`
writes each profile's command line into the DTB with `fdtput`; setting
`bootargs` in U-Boot has no effect.

## Display and touch

- The LVGL demo (`lvgl-demo [widgets|benchmark|music|stress|gestures]`)
  runs landscape (800x480): `LV_ROTATION=0|90|180|270`, default 90. The
  fbdev driver rotates in software; LVGL rotates touch input to match.
- `vt.global_cursor_default=0` hides the fbcon cursor (it showed as a black
  dot in the top-left corner under the app).
- **Touch I2C must run at 400 kHz** (as in Tina). At 100 kHz the ~1.7 ms
  read of the FT6236 touch registers overlaps the controller's own update:
  Y (read after X) came back torn (true 380 read as 504, 761, 256, ...) and
  the second finger's data, read last, was almost always lost, so only one
  finger worked and dragging jittered.
- LVGL 9.6 with `LV_USE_GESTURE_RECOGNITION` gives pinch / rotate /
  two-finger swipe. **LVGL 9.6 bug:** the rotate recognizer allocates its
  config zeroed and never applies `LV_INDEV_DEF_GESTURE_ROTATION_THRESHOLD`,
  so its threshold is 0 rad, every two-finger touch is recognized as a
  rotation at once and pinch/swipe never fire. `main.c` sets the thresholds
  with `lv_indev_set_rotation_rad_threshold()` / `..._pinch_*_threshold()`.
  `LV_GESTURE_DEBUG=1` prints the recognizer states.
- LVGL uses libc malloc: software rotation needs a second draw-buffer-sized
  allocation that does not fit LVGL's built-in 256 KB pool (segfault).

## Camera and video encoder

Mainline has neither a V853 camera driver nor a VE encoder, so both are
added here (`linux/0008`–`0011`). They are written from the V853 BSP 4.9
sources (lindenis-v853-lichee-linux-4.9) and the V853 RTOS vin/ISP sources.

**Camera with the hardware ISP (NV12).** `linux/0011` adds the ISP600 and
VIPP scaler path: MIPI → parser 0 → ISP 0 → VIPP 0 → DMA 0, output NV12 at
any size up to 1920x1080 (the scaler crops to the output aspect). The ISP
does black level, defect pixel, denoise, demosaic, white balance, CCM,
gamma, sharpening and the YUV conversion in hardware, at the sensor's
~28 fps (1080p ~26 fps), with no CPU work. Its settings are Allwinner's
GC2053 tuning, a 30 KB register/table image that the driver loads with
`request_firmware("allwinner/sun8i-v853-isp-gc2053.bin")` at the first
NV12 stream (`camera/isp-firmware.nix` builds it from the vendor header
with `camera/isp-fw.py`; `firmware_class.path=/etc/firmware`). White
balance gains are V4L2 controls (`red_balance`, `blue_balance`, 256 =
1.0, defaults from the tuning). There is no ISP 3A in the kernel; the
vendor's AE/AWB algorithms are a closed library. `lizard-cam -y WxH` uses
this path, `-a` runs AE on the Y mean, `-w` grey-world AWB on the gains.

- The tuning's statistics windows (histograms, AE grid) are for a
  1920x1088 input. A window past the last input line stalls the ISP in its
  first frame (START, then FRAME_LOST every frame), so the driver fits them
  to the real input size.
- The DMA's plane 1 (CbCr) address register is 0x228, as in the vendor
  header; the vendor code computes 0x224 (`F0_BUFA + buf * 4`). A wrong
  plane address made the DMA write to physical address 0 and froze the
  board.

```sh
lizard-cam -y 480x270 -n 60 -a -p /tmp/snap.ppm -s 1
# not yet tested with the ISP:
lizard-cam -y 1280x720 -n 300 -a -o - | cedar-venc -i - -W 1280 -H 720 -n 300 -o /tmp/isp.h264
```

**Camera, raw.** `linux/0010` adds a small V4L2 capture driver
(`sun8i-v853-csi`). The path is MIPI CSI-2 D-PHY A (2 lanes) → parser 0 →
DMA 0 → `/dev/video0`. As in the vendor driver for raw formats, the ISP and
scaler stay off. `linux/0009` adds a GC2053 sensor driver (1920x1080@30,
SRGGB10, with exposure, analogue gain, vblank and flip controls). Frames
are `SRGGB10`, one sample per 16-bit word, 3840 bytes per line. There is
no hardware 3A or demosaic. `lizard-cam` (`camera/`) subtracts the black
level (`-k`, default 64), does grey-world white balance, a simple
auto-exposure loop and a 2x2-binning debayer. It asks for cached capture
buffers (`V4L2_MEMORY_FLAG_NON_COHERENT`; the default coherent ones are
uncached on ARMv7 and CPU reads were 7x slower): stats only ~18 fps,
960x540 NV12 output ~9 fps on the 912 MHz Cortex-A7 (`-u` forces the
uncached buffers, ~2 fps). The sensor itself runs at 30 fps. The camera FPC (FPC1, 24 pin) only works one way round: if the GC2053
does not answer on I2C (`-ENXIO` at probe), flip the cable.

```sh
lizard-cam -n 60 -a -p /tmp/snap.ppm        # stats per frame, 480x270 PPM
v4l2-ctl -d /dev/video0 -c exposure=800,analogue_gain=256
```

**Encoder.** `linux/0008` adds `/dev/cedar_dev`, the V853 BSP cedar_ve ioctl
ABI. The vendor's encoder libraries (`libVE.so`, `libvenc_codec.so`,
prebuilt for glibc armhf, from TinyVision's eyesee-mpp libcedarc) run
unmodified on top of it. Their open glue is rebuilt in `cedarc/`, with the
ION allocator replaced by a dma-buf CMA heap allocator
(`cedarc/dmaheapAlloc.c`). The cedar driver and cedrus (the mainline V4L2
decoder) both want the VE, so cedrus is disabled. CMA is 32 MB.

```sh
cedar-venc -W 1280 -H 720 -n 90 -o /tmp/test.h264            # test pattern
cedar-venc -c jpeg -W 1280 -H 720 -n 1 -o /tmp/test.jpg
lizard-cam -n 300 -a -o - | cedar-venc -i - -W 960 -H 540 -n 300 -o /tmp/cam.h264
```

## Known MicrOS issues

Found while building the release profile; worked around here unless noted.

1. **Disabled services still get `/etc/service` files.** The runit
   `serviceBuilder` (`init-systems/runit/backend.nix`) puts
   `inherit (value) enable;` beside `name`/`value` in `mapAttrs'`, where it
   is ignored, so `micros.services.<n>.enable = false` still installs the
   service. The boot manager also starts every `startOnBoot` service
   without checking `enable`. Workaround (`profiles/release.nix`): set
   `startOnBoot = false` and disable the
   `environment.etc."service/<n>/{run,down,log/run}"` entries.
2. **The setuid-wrapper service needs GNU coreutils.** Its start script
   (`security/wrappers.nix`) uses `ln --symbolic --force --no-dereference`,
   which busybox `ln` rejects; with busybox-only PATH it fails with
   `ln: unrecognized option '--symbolic'`. Workaround: the service is
   disabled in release (there are no wrappers).
3. **`hostname: not found` during activation** (both profiles; the prompt
   showed `(none) login:`). `activation.nix` called a bare `hostname`, which
   is not on the activation PATH. Fixed in MicrOS: use busybox's.
4. Activation scripts hardcode coreutils, findutils, gnugrep (+ bash,
   pcre2), shadow and util-linux-minimal on their PATH (~15 MB), so they
   cannot be dropped from the closure by configuration.
5. Harmless warnings on every boot without an initrd:
   `no --early-mount-script` and `stdio capture unavailable` (no `/bin/sh`
   before activation).
6. **The runit shutdown script (stage 3) does not work with busybox.** Not
   fixed. On every `reboot`/`poweroff` the console shows:

   ```
   Sending TERM signal to processes...
   pkill: invalid number '0,1'
   Sending KILL signal to processes...
   pkill: invalid number '0,1'
   Unmounting filesystems, disabling swap...
   umount: can't remount overlay read-only
   umount: devtmpfs busy - remounted read-only
   Remounting rootfs read-only...
   mount: can't read '/proc/mounts': No such file or directory
   ```

   The script is the `shutdown` default in
   `init-systems/runit/backend.nix`:
   - `pkill -TERM -v -s 0,1` is procps syntax (a list of session IDs);
     busybox `pkill -s` takes one number, so it fails and **no process gets
     TERM or KILL**. Only processes stopped by `sv force-stop` (the runit
     services) end; anything started from a shell keeps running.
   - `umount -r -a -t nosysfs,noproc,nodevtmpfs,notmpfs` is meant to skip
     those types, but `/proc` is gone afterwards (the following `mount`
     cannot read `/proc/mounts`), so the type filter does not work as
     intended with busybox. The overlay root cannot be unmounted or
     remounted read-only (expected; it is in RAM anyway).
   - As a result, `/data` is unmounted only if nothing still has a file open
     on it. A process killed by the reset can leave `/data` mounted.

   Effect on the release image: nothing is lost. `/data` is ext4 with a
   journal and `e2fsck -p` runs at every boot, so an unclean `/data` is
   handled like a power cut (tested: `data: recovering journal`, then
   `clean`). Still, data an application has not `fsync()`ed can be lost
   on a plain `reboot`. Fix in MicrOS: kill with
   `kill -TERM -1` / `kill -KILL -1` (all processes except PID 1 and the
   caller), unmount real filesystems explicitly in reverse mount order
   (read from `/proc/mounts` before anything is unmounted), then `sync`.
