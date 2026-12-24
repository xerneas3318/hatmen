"""Read-only peek into the running game's memory (HITMAN3.exe is mapped at 0x140000000)."""
import struct, subprocess
pid = int(subprocess.check_output(['pgrep', '-x', 'hitman3.exe']).split()[0])
_f = open(f'/proc/{pid}/mem', 'rb', 0)
def rd(a, n):
    try: _f.seek(a); return _f.read(n)
    except (OSError, ValueError, OverflowError): return None
def q(a):
    b = rd(a, 8); return struct.unpack('<Q', b)[0] if b and len(b) == 8 else None
def u32(a):
    b = rd(a, 4); return struct.unpack('<I', b)[0] if b and len(b) == 4 else None
def floats(a, n):
    b = rd(a, 4 * n); return struct.unpack(f'<{n}f', b) if b else None
def in_exe(p): return p is not None and 0x140000000 <= p < 0x145000000
