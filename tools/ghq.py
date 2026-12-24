"""Query the analyzed HITMAN3.exe Ghidra project (read-only) with PyGhidra.
Usage: ghq.py <command> [args]
  pattern "48 89 ?? 24"        find byte pattern, print address + containing function
  callers <addr>               list functions that call/ref the function at addr
  decomp <addr>                decompile function containing addr
  batch "decomp A" "refs B"    run several commands from one project load (much faster)
  strings <substring>          find defined strings containing substring, with xref functions
"""
import sys, os
import pyghidra
pyghidra.start(install_dir="/opt/ghidra")
from ghidra.base.project import GhidraProject
from ghidra.app.decompiler import DecompInterface
from ghidra.util.task import ConsoleTaskMonitor
import jpype

proj = GhidraProject.openProject(os.path.expanduser("~/projects/decomp/ghidra-full"), "hitman", True)
prog = proj.openProgram("/", "HITMAN3.exe", True)
fm = prog.getFunctionManager(); mem = prog.getMemory(); af = prog.getAddressFactory()
mon = ConsoleTaskMonitor()

def A(s): return af.getAddress(s)
def fn_name(addr):
    f = fm.getFunctionContaining(addr)
    return f"{f.getName()}@{f.getEntryPoint()}" if f else "<no function>"

def pattern(*p):
    p = " ".join(p)
    toks = p.split()
    b = bytes(0 if t == "??" else int(t, 16) for t in toks)
    m = bytes(0 if t == "??" else 0xFF for t in toks)
    jb = jpype.JArray(jpype.JByte)(list(x if x < 128 else x - 256 for x in b))
    jm = jpype.JArray(jpype.JByte)(list(x if x < 128 else x - 256 for x in m))
    addr = mem.getMinAddress(); n = 0
    while addr is not None and n < 60:
        addr = mem.findBytes(addr, jb, jm, True, mon)
        if addr is None: break
        print(addr, fn_name(addr)); n += 1
        addr = addr.add(1)

def callers(a):
    f = fm.getFunctionContaining(A(a))
    seen = set()
    for r in prog.getReferenceManager().getReferencesTo(f.getEntryPoint()):
        c = fn_name(r.getFromAddress())
        if c not in seen:
            seen.add(c); print(r.getReferenceType(), r.getFromAddress(), c)

def decomp(a):
    di = DecompInterface(); di.openProgram(prog)
    f = fm.getFunctionContaining(A(a))
    res = di.decompileFunction(f, 120, mon)
    print(res.getDecompiledFunction().getC() if res.decompileCompleted() else res.getErrorMessage())

def strings(sub):
    from ghidra.program.util import DefinedStringIterator
    for d in DefinedStringIterator.forProgram(prog):
        v = str(d.getValue())
        if sub.lower() in v.lower():
            refs = [fn_name(r.getFromAddress()) for r in prog.getReferenceManager().getReferencesTo(d.getAddress())]
            print(d.getAddress(), repr(v[:80]), refs[:5])

def refs(a):
    st = prog.getSymbolTable()
    for r in prog.getReferenceManager().getReferencesTo(A(a)):
        frm = r.getFromAddress()
        sym = st.getPrimarySymbol(frm)
        # walk back to the nearest labelled address (vtable start)
        lab = None; x = frm
        for _ in range(512):
            s2 = st.getPrimarySymbol(x)
            if s2 is not None: lab = (s2.getName(True), x); break
            x = x.subtract(8)
        print(r.getReferenceType(), frm, fn_name(frm), "nearest label:", lab, "slot:", (frm.subtract(lab[1]))//8 if lab else None)

def vtable(a, n=60):
    st = prog.getSymbolTable(); x = A(a)
    for i in range(int(n)):
        ptr = mem.getLong(x.add(i*8)) & 0xFFFFFFFFFFFFFFFF
        tgt = af.getDefaultAddressSpace().getAddress(ptr)
        sym = st.getPrimarySymbol(x.add(i*8))
        f = fm.getFunctionAt(tgt)
        print(i, x.add(i*8), (sym.getName(True) if sym else ""), hex(ptr), f.getName(True) if f else "")

def hexdump(a, n=48):
    x = A(a); out = []
    for i in range(int(n)):
        out.append("%02X" % (mem.getByte(x.add(i)) & 0xFF))
    print(" ".join(out))
    from ghidra.program.model.listing import CodeUnit
    lst = prog.getListing(); ins = lst.getInstructionAt(x)
    for _ in range(14):
        if ins is None: break
        print(ins.getAddress(), " ".join("%02X" % (b & 0xFF) for b in ins.getBytes()), ins)
        ins = ins.getNext()

def syms(sub):
    st = prog.getSymbolTable(); n=0
    for s3 in st.getAllSymbols(True):
        nm = s3.getName(True)
        if sub in nm:
            print(s3.getAddress(), nm); n+=1
            if n>40: break

def insns(lo, hi, *text):
    """instructions between lo and hi whose text contains every given piece"""
    from ghidra.program.model.address import AddressSet
    for i in prog.getListing().getInstructions(AddressSet(A(lo), A(hi)), True):
        t = str(i)
        if all(x in t for x in text):
            print(i.getAddress(), t, fn_name(i.getAddress()))

def disasm(a, before=12, after=6):
    lst = prog.getListing(); ins = lst.getInstructionAt(A(a)) or lst.getInstructionContaining(A(a))
    for _ in range(int(before)):
        if ins.getPrevious() is None: break
        ins = ins.getPrevious()
    for _ in range(int(before) + int(after) + 1):
        if ins is None: break
        print(ins.getAddress(), ins); ins = ins.getNext()

CMDS = {"insns": insns, "disasm": disasm, "pattern": pattern, "callers": callers, "decomp": decomp, "strings": strings,
        "refs": refs, "vtable": vtable, "syms": syms, "hexdump": hexdump}

def run(cmd, args):
    try:
        CMDS[cmd](*args)
    except Exception as e:
        print(f"!! {cmd} {args}: {e}")

# batch: each argument is one quoted command, all answered from a single project load
if sys.argv[1] == "batch":
    import shlex
    for q in sys.argv[2:]:
        t = shlex.split(q)
        print(f"##### {q}", flush=True)
        run(t[0], t[1:])
else:
    run(sys.argv[1], sys.argv[2:])
sys.stdout.flush()
os._exit(0)  # read-only session: skip slow JVM/project teardown
