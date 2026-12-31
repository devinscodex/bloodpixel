"""python3 drop.py > drop.pam"""
import ctypes as c
import pathlib
import sys

name = "bpx.dll" if sys.platform == "win32" else "libbpx.so"
lib = c.CDLL(str(pathlib.Path(__file__).resolve().parents[2] / "dist" / name))
f = c.c_float
lib.bpx_clear.argtypes = lib.bpx_straighten.argtypes = [c.c_void_p, c.c_size_t]
lib.bpx_line.argtypes = [c.c_void_p, c.c_size_t, c.c_uint32, f, f, f, f, f, c.c_uint32]

W = 128
px = (c.c_uint8 * (W * W * 4))()
n = len(px)
lib.bpx_clear(px, n)
lib.bpx_line(px, n, W, 64, 64, 64, 64, 120, 0x6E0A14FF)
lib.bpx_line(px, n, W, 64, 64, 36, 44, 8, 0xE8DCC8FF)
lib.bpx_line(px, n, W, 64, 64, 104, 40, 5, 0xE8DCC8FF)
lib.bpx_straighten(px, n)
head = b"P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n" % (W, W)
sys.stdout.buffer.write(head + bytes(px))
