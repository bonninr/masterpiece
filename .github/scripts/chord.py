# chord.py <file>: a long chord on three keyboards
import struct, sys
ev = b''
for ch, keys in ((0, (48, 55, 60, 64, 67, 72)), (1, (60, 64, 67, 72)), (2, (36, 43))):
    for k in keys: ev += b'\x00' + bytes((0x90 | ch, k, 90))
first = True
for ch, keys in ((0, (48, 55, 60, 64, 67, 72)), (1, (60, 64, 67, 72)), (2, (36, 43))):
    for k in keys: ev += (b'\x83\xee\x00' if first else b'\x00') + bytes((0x80 | ch, k, 0)); first = False  # 0x0F700 ticks = 132 s at 120 a minute, 240 a beat
ev += b'\x00\xff\x2f\x00'
open(sys.argv[1], 'wb').write(b'MThd' + struct.pack('>IHHH', 6, 0, 1, 240) + b'MTrk' + struct.pack('>I', len(ev)) + ev)
