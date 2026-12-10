# Board helper tools

Host-side helpers for the Lizard's serial console (CH343, `/dev/ttyACM0`
by default; set `PORT`). The board must be logged in at a root shell.

- `serial-sh.sh "cmd" [secs]` runs a command and prints the output.
- `serial-push.py local remote` copies a file to the board at 1.5 Mbaud
  (the board's `stty 1500000` + `head -c`); a 6 MB boot.img takes ~50 s
  instead of ~9 min. The md5 printed on the board is the check; the
  script's own "MISMATCH" can be a missed readback, so verify with
  `md5sum` on the board when in doubt.
- `serial-pull.py remote size local` copies a file back at 1.5 Mbaud.
- `install-kernel.sh boot.img` pushes, installs on the FAT partition
  and reboots.
- `csi-regs.sh` (run on the board) dumps the camera/ISP registers.

For risky driver tests, start the hardware watchdog on the board first:
`watchdog -T 10 -t 2 /dev/watchdog` turns a hard freeze into a reset.
Typing on the console during boot stops U-Boot at `=>`; continue with
`run boot_normal`.
