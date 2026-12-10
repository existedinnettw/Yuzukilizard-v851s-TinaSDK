#!/usr/bin/env python3
"""Pull a file at 1.5 Mbaud: usage fast_pull.py remote size local"""
import os, select, sys, termios, time, tty
S = os.environ.get('PORT', '/dev/ttyACM0')
src, n, dst = sys.argv[1], int(sys.argv[2]), sys.argv[3]
fd = os.open(S, os.O_RDWR | os.O_NOCTTY); tty.setraw(fd)
def speed(b):
    a = termios.tcgetattr(fd); a[4] = a[5] = b; termios.tcsetattr(fd, termios.TCSADRAIN, a)
def drain(t):
    out = b''; end = time.time() + t
    while time.time() < end:
        if select.select([fd], [], [], 0.05)[0]: out += os.read(fd, 65536)
    return out
speed(termios.B115200); drain(0.3)
os.write(fd, f"stty 1500000 raw -echo; sleep 1; cat {src}; sleep 1; stty 115200 sane\r".encode())
termios.tcdrain(fd); time.sleep(0.3); drain(0.2)
speed(termios.B1500000)
data = b''; end = time.time() + 1.5 + n * 10 / 1500000 * 3 + 5
while len(data) < n and time.time() < end:
    if select.select([fd], [], [], 0.1)[0]: data += os.read(fd, 65536)
time.sleep(1.5); speed(termios.B115200); drain(0.5)
open(dst, 'wb').write(data[:n]); print(f"got {len(data)} of {n}")
