# Power loss and the TF card

## The question

> If power is suddenly cut, can the SD card or eMMC be damaged? If so, how
> do we prevent it, given that the SoC's RAM (64 MB in the V851s package)
> seems too small for an overlayfs?

## Answer: yes, at two levels

| Layer | What happens | SD | eMMC |
|---|---|---|---|
| Filesystem | The write in progress, or the metadata, is left half done. FAT and ext4 without a journal take the worst damage. | yes | yes |
| Flash controller (FTL) | The card is remapping or erasing a block when power drops. On MLC/TLC flash, data written *earlier* to a neighbouring page can also be lost. Cheap cards sometimes become unreadable or read-only. | high risk | lower: many parts have power-loss protection and support "reliable write" |

A careful filesystem setup can't fully protect you from a cheap SD card, so
hardware matters as much as software (see the end of this page).

### overlayfs costs almost no RAM

An overlayfs uses RAM only when its writable upper layer is a tmpfs, and then
only for what is actually written. Measured on the release image after boot:
the upper layer holds **~200 KB** (`/etc`, `passwd`, `shadow`, ...). Nothing
is reserved in advance; a tmpfs `size=` is only an upper limit.

## What the release image does

```
mmcblk0p1  16 MiB  FAT       boot.img; read by U-Boot, never mounted by Linux
mmcblk0p2  ~10 MiB squashfs  /     read-only, xz, needs no fsck
mmcblk0p3  64 MiB  ext4      /data the only place written on the card
tmpfs  overlay upper  4 MiB cap   /etc, /root, /var ... (lost at reboot)
tmpfs  /tmp           8 MiB cap
tmpfs  /var/log       1 MiB cap
```

1. **Read-only root.** The system is on squashfs, which the kernel never
   writes to, so power loss cannot corrupt it. `/sbin/init` (`overlayInit` in
   `flake.nix`) puts a tmpfs overlay on top so MicrOS can write `/etc` etc.
   in RAM.
2. **One small writable partition, `/data`.** ext4 with a journal, 4 KiB
   blocks, mounted `noatime,errors=remount-ro`. At every boot, before
   mounting, init runs `e2fsck -p`; if that cannot fix the filesystem it
   runs `e2fsck -fy`. If the partition still cannot be mounted, init prints
   a message on the console and `/data` stays in RAM for that boot. It is
   never reformatted automatically.
   The board has no RTC battery, so the clock restarts at 1970; e2fsck runs
   with `broken_system_clock = 1` so a "last mount time in the future" does
   not force a full check every boot.
3. **Atomic replace for files that must survive.** Write a new copy, then
   rename it over the old one:
   `write tmp` → `fsync(tmp)` → `rename(tmp, file)` → `fsync(dir)`.
   After a power cut the file is either the old or the new version, never
   empty or half written. Shell scripts use the `atomic-write` tool:

   ```sh
   echo "brightness=80" | atomic-write /data/app.conf
   ```

   In C, do the same four steps (see `atomic-write/atomic-write.c`).
   Files that are only appended to, such as recordings, need no rename; call
   `fsync()` at points you want to be able to recover to. After a power cut
   you lose at most the data written since the last `fsync()` (ext4 commits
   on its own every 5 s).
4. **Logs and scratch files in RAM.** `/tmp` and `/var/log` are separate
   size-capped tmpfs mounts, so a runaway log cannot fill the overlay or use
   up the RAM. Kernel messages go to the serial console and `dmesg`.

RAM: the three tmpfs mounts are capped at 13 MiB together, but use only what
is stored in them; after boot that is ~200 KB.

With this layout, a power cut can at worst lose the last write on `/data`.
The system always boots.

### Growing /data

The image makes `/data` 64 MiB. To use the rest of the card, on a PC after
`dd` (replace `sdX`):

```sh
echo ",+" | sfdisk -N 3 /dev/sdX   # extend p3 to the end of the card
e2fsck -f /dev/sdX3 && resize2fs /dev/sdX3
```

### Debug image

The debug image is unchanged: one read-write ext4 root, no `/data`. Do not
cut its power while it writes.

## Not done here

- **A/B root for field updates** (two root partitions, update the inactive
  one and switch `/chosen/bootargs`), e.g. with SWUpdate or RAUC.
- **Clean shutdown.** MicrOS's runit shutdown script fails under busybox
  (README, Known MicrOS issues 6), so `/data` may be left mounted on
  `reboot`; the boot-time e2fsck handles it like a power cut.
- **Redundant U-Boot environment.** The vendor U-Boot stores its
  environment on SPI NAND, and we only change it once (README). Avoid
  `saveenv` in the field.

## Hardware (the biggest gain for SD)

- Use an **industrial SD card** (pSLC flash with power-loss protection) or
  **eMMC**. On eMMC, `mmc write_reliability set` (mmc-utils, one-time
  setting) makes partition writes safer.
- **Hold-up capacitor and a power-fail GPIO:** when the input voltage drops,
  the GPIO triggers `sync` and stops writes to `/data`. A few hundred µF to
  a few mF on the 3.3 V rail usually gives the 10–50 ms needed.
