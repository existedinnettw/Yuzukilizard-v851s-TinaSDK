#!/usr/bin/env python3
"""Turn an Allwinner V853 ISP "SENSOR_REG_H" tuning header into the binary
ISP load image (0x7700 bytes) that the sun8i-v853-csi driver loads.

The header holds five u32 arrays, in load-image order: registers (0x1000),
FE table (0x1800), bayer table (0x2600), RGB table (0x1200), YUV table
(0x1700).
"""
import re
import struct
import sys

src = open(sys.argv[1]).read()
sizes = [0x1000, 0x1800, 0x2600, 0x1200, 0x1700]
arrays = re.findall(r'unsigned int \w+\[[^\]]*\] = \{(.*?)\};', src, re.S)
if len(arrays) != len(sizes):
    sys.exit(f"expected {len(sizes)} arrays, found {len(arrays)}")
words = []
for body, size in zip(arrays, sizes):
    w = [int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', body)]
    if len(w) * 4 != size:
        sys.exit(f"array of {len(w) * 4:#x} bytes, expected {size:#x}")
    words += w
open(sys.argv[2], 'wb').write(struct.pack(f'<{len(words)}I', *words))
