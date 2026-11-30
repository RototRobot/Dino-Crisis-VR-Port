"""Disassembles a VA range of the GOG English DINO.exe.

    python tools/dcdis.py <start_hex> <end_hex> [exe]
"""
import sys

import capstone
import pefile

exe = sys.argv[3] if len(sys.argv) > 3 else r'C:\GOG Games\Dino Crisis\DINO.exe'
pe = pefile.PE(exe)
base = pe.OPTIONAL_HEADER.ImageBase
a, b = int(sys.argv[1], 16), int(sys.argv[2], 16)
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
for i in md.disasm(pe.get_data(a - base, b - a), a):
    print('%08x  %-22s %s %s' % (i.address, i.bytes.hex(), i.mnemonic, i.op_str))
