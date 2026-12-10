#!/usr/bin/env python3
"""Push a file at 1.5 Mbaud: the board's shell switches ttyS0 to 1500000 for
`head -c`, then back to 115200; md5 is checked at 115200."""
import hashlib, os, select, sys, termios, time, tty
S = os.environ.get('PORT', '/dev/ttyACM0')
FAST = termios.B1500000
src, dst = sys.argv[1], sys.argv[2]
data = open(src, 'rb').read(); md5 = hashlib.md5(data).hexdigest()
fd = os.open(S, os.O_RDWR | os.O_NOCTTY); tty.setraw(fd)
def speed(b):
    a = termios.tcgetattr(fd); a[4] = a[5] = b; termios.tcsetattr(fd, termios.TCSADRAIN, a)
def drain(t):
    out = b''; end = time.time() + t
    while time.time() < end:
        if select.select([fd], [], [], 0.05)[0]: out += os.read(fd, 65536)
    return out
speed(termios.B115200); drain(0.3)
os.write(fd, f"stty 1500000 raw -echo; head -c {len(data)} > {dst}; stty 115200 sane; md5sum {dst}\r".encode())
termios.tcdrain(fd); time.sleep(0.8); drain(0.2)
speed(FAST); time.sleep(0.2); drain(0.2)
t0 = time.time()
for i in range(0, len(data), 4096):
    os.write(fd, data[i:i+4096]); termios.tcdrain(fd)
dt = time.time() - t0
time.sleep(max(0, len(data) * 10 / 1500000 - dt) + 1.0); speed(termios.B115200)
out = drain(15).decode(errors='replace')
ok = md5 in out
print(f"sent {len(data)} in {dt:.1f}s; md5 {'OK' if ok else 'MISMATCH'} {md5}\n{out[-200:]}")
sys.exit(0 if ok else 1)
